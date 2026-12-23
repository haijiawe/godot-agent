/**************************************************************************/
/*  acceptance.cpp                                                        */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#include "acceptance.h"

#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/json.h"
#include "core/string/regex.h"
#include "core/variant/array.h"

namespace agent {

namespace {

const char *CONTRACT_REL = ".agent/acceptance.json";

Dictionary _violation(const String &p_code, const String &p_severity, const String &p_message, const String &p_fix, const String &p_file = String()) {
	Dictionary item;
	item["code"] = p_code;
	item["severity"] = p_severity;
	item["message"] = p_message;
	item["fix"] = p_fix;
	if (!p_file.is_empty()) {
		item["file"] = p_file;
	}
	return item;
}

bool _skip_dir(const String &p_name) {
	return p_name.begins_with(".") || p_name == "addons" || p_name == "__pycache__";
}

// Node paths declared in a .tscn, as "Root/Child/Grandchild". Only [node] blocks
// carry structure; instanced sub-scenes keep their inner nodes in another file,
// so a required path that lives inside an instance is not resolved here.
Vector<String> _scene_node_paths(const String &p_text) {
	Vector<String> paths;
	Ref<RegEx> re;
	re.instantiate();
	if (re->compile("\\[node\\s+name=\"([^\"]*)\"([^\\]]*)\\]", false) != OK) {
		return paths;
	}
	const Array matches = re->search_all(p_text);
	String root_name;
	for (int m = 0; m < matches.size(); m++) {
		RegExMatch *match = Object::cast_to<RegExMatch>(matches[m]);
		if (match == nullptr) {
			continue;
		}
		const String name = match->get_string(1);
		const String attrs = match->get_string(2);
		Ref<RegEx> parent_re;
		parent_re.instantiate();
		String parent;
		if (parent_re->compile("parent=\"([^\"]*)\"", false) == OK) {
			Ref<RegExMatch> parent_match = parent_re->search(attrs);
			if (parent_match.is_valid()) {
				parent = parent_match->get_string(1);
			}
		}
		String path;
		if (parent.is_empty()) {
			path = name;
			if (root_name.is_empty()) {
				root_name = name;
			}
		} else if (parent == ".") {
			path = (root_name.is_empty() ? name : root_name + "/" + name);
		} else {
			path = parent + "/" + name;
		}
		paths.push_back(path);
	}
	return paths;
}

void _collect_files(const String &p_root, const String &p_rel, const String &p_suffix, Vector<String> &r_out, int p_depth = 0) {
	if (p_depth > 12 || r_out.size() > 2000) {
		return;
	}
	Ref<DirAccess> dir = DirAccess::open(p_root.path_join(p_rel));
	if (dir.is_null()) {
		return;
	}
	dir->list_dir_begin();
	String name = dir->get_next();
	while (!name.is_empty()) {
		if (name == "." || name == "..") {
			name = dir->get_next();
			continue;
		}
		const String rel = p_rel.is_empty() ? name : p_rel.path_join(name);
		if (dir->current_is_dir()) {
			if (!_skip_dir(name)) {
				_collect_files(p_root, rel, p_suffix, r_out, p_depth + 1);
			}
		} else if (name.get_extension().to_lower() == p_suffix) {
			r_out.push_back(rel);
		}
		name = dir->get_next();
	}
	dir->list_dir_end();
}

String _read_text(const String &p_abs) {
	Ref<FileAccess> file = FileAccess::open(p_abs, FileAccess::READ);
	if (file.is_null()) {
		return String();
	}
	return file->get_as_text();
}

// "breakout/*.gd" -> "^breakout/[^/]*\.gd$". "**" crosses directories, "*"
// stays inside one segment; everything else is escaped literally. A contract
// should never be able to smuggle a regex through the glob field.
bool _is_regex_special(char32_t p_c) {
	switch (p_c) {
		case U'\\':
		case U'^':
		case U'$':
		case U'.':
		case U'|':
		case U'+':
		case U'(':
		case U')':
		case U'[':
		case U']':
		case U'{':
		case U'}':
			return true;
		default:
			return false;
	}
}

String _glob_to_regex(const String &p_glob) {
	String out = "^";
	for (int i = 0; i < p_glob.length(); i++) {
		const char32_t c = p_glob[i];
		if (c == U'*') {
			if (i + 1 < p_glob.length() && p_glob[i + 1] == U'*') {
				out += ".*";
				i++;
			} else {
				out += "[^/]*";
			}
		} else if (c == U'?') {
			out += "[^/]";
		} else if (_is_regex_special(c)) {
			out += String("\\") + String::chr(c);
		} else {
			out += String::chr(c);
		}
	}
	return out + "$";
}

bool _regex_matches(const String &p_subject, const String &p_pattern, Vector<String> &r_groups) {
	Ref<RegEx> re;
	re.instantiate();
	if (re->compile(p_pattern, false) != OK) {
		return false;
	}
	const Array matches = re->search_all(p_subject);
	if (matches.is_empty()) {
		return false;
	}
	RegExMatch *match = Object::cast_to<RegExMatch>(matches[0]);
	if (match != nullptr && match->get_group_count() > 0) {
		r_groups.push_back(match->get_string(1));
	}
	return true;
}

String _join_names(const Array &p_names) {
	if (p_names.is_empty()) {
		return TTR("(none)");
	}
	String out;
	for (int i = 0; i < p_names.size() && i < 8; i++) {
		if (i > 0) {
			out += ", ";
		}
		out += String(p_names[i]);
	}
	return out;
}

} // namespace

Dictionary acceptance_load_contract(const String &p_project_root) {
	Dictionary out;
	const String abs = p_project_root.path_join(CONTRACT_REL);
	out["path"] = abs;
	out["present"] = false;
	out["contract"] = Dictionary();
	out["error"] = String();
	Ref<FileAccess> file = FileAccess::open(abs, FileAccess::READ);
	if (file.is_null()) {
		return out;
	}
	out["present"] = true;
	const String text = file->get_as_text();
	JSON json;
	const Error err = json.parse(text);
	if (err != OK || json.get_data().get_type() != Variant::DICTIONARY) {
		out["error"] = TTR("Acceptance contract is not a valid JSON object (line {v}: {v1})").format(Dictionary({ { "v", json.get_error_line() }, { "v1", json.get_error_message() } }));
		return out;
	}
	out["contract"] = json.get_data();
	return out;
}

Dictionary acceptance_check(const String &p_project_root) {
	Dictionary out;
	out["project_root"] = p_project_root;
	const Dictionary loaded = acceptance_load_contract(p_project_root);
	out["present"] = loaded.get("present", false);
	out["path"] = loaded.get("path", String());
	out["ok"] = true;
	out["violations"] = Array();
	out["errors"] = 0;
	out["warnings"] = 0;
	out["commands_required"] = Array();
	out["commands_found"] = Array();
	if (!bool(loaded.get("present", false))) {
		return out;
	}

	Array violations;
	int errors = 0;
	int warnings = 0;
	auto push = [&](const Dictionary &p_item) {
		if (violations.size() >= 32) {
			return;
		}
		violations.push_back(p_item);
		if (String(p_item.get("severity", "error")) == "error") {
			errors++;
		} else {
			warnings++;
		}
	};

	const String contract_error = loaded.get("error", String());
	if (!contract_error.is_empty()) {
		push(_violation("contract_invalid", "error", contract_error,
				TTR("Fix this file; if you do not want an acceptance gate, delete it (deleting removes contract checks)"),
				String(loaded.get("path", String()))));
		out["violations"] = violations;
		out["errors"] = errors;
		out["warnings"] = warnings;
		out["ok"] = errors == 0;
		return out;
	}

	const Dictionary contract = loaded.get("contract", Dictionary());
	const Array files = contract.get("files", Array());

	// Every .gd in the project, plus the register_command names found inside.
	Vector<String> scripts;
	_collect_files(p_project_root, String(), "gd", scripts);
	Array found_commands;
	String all_source;
	for (int i = 0; i < scripts.size(); i++) {
		const String text = _read_text(p_project_root.path_join(scripts[i]));
		all_source += text + "\n";
		Ref<RegEx> re;
		re.instantiate();
		if (re->compile("register_command\\s*\\(\\s*[\"']([^\"']+)[\"']", false) != OK) {
			continue;
		}
		const Array matches = re->search_all(text);
		for (int m = 0; m < matches.size(); m++) {
			RegExMatch *match = Object::cast_to<RegExMatch>(matches[m]);
			if (match == nullptr) {
				continue;
			}
			const String name = match->get_string(1);
			if (!name.is_empty() && !found_commands.has(name)) {
				found_commands.push_back(name);
			}
		}
	}
	out["commands_found"] = found_commands;

	for (int i = 0; i < files.size(); i++) {
		const String rel = String(files[i]).trim_prefix("res://");
		const String abs = p_project_root.path_join(rel);
		if (!FileAccess::exists(abs)) {
			push(_violation("file_missing", "error",
					TTR("The contract requires {rel} to exist, but it is missing").format(Dictionary({ { "rel", rel } })),
					TTR("Create this file with workspace.write / project.setting / scene.save first"), rel));
		}
	}

	const String want_scene = String(contract.get("main_scene", "")).strip_edges();
	if (!want_scene.is_empty()) {
		String current = acceptance_project_main_scene(p_project_root);
		if (current.is_empty()) {
			// Fall back to the editor's in-memory copy only when project.godot is
			// absent or has no value; the file is what the game process reads.
			current = String(ProjectSettings::get_singleton()->get_setting("application/run/main_scene", ""));
		}
		if (current != want_scene) {
			push(_violation("main_scene_mismatch", "error",
					TTR("The contract requires main scene {want_scene}, but project.godot has {v1}").format(Dictionary({ { "want_scene", want_scene }, { "v1", current.is_empty() ? TTR("(empty)") : current } })),
					TTR("Call project.setting to set application/run/main_scene=\"{want_scene}\"").format(Dictionary({ { "want_scene", want_scene } }))));
		}
	}

	// Runtime-built objects satisfy a playtest but leave the scene tree empty, so
	// the project opens with nothing to select or edit. A contract that names
	// required nodes checks the structure the user actually sees in the editor.
	const Array want_nodes = contract.get("nodes", Array());
	if (!want_nodes.is_empty()) {
		if (want_scene.is_empty()) {
			push(_violation("contract_invalid", "error",
					TTR("The contract lists required nodes but has no main_scene to resolve them against"),
					TTR("Add \"main_scene\" to .agent/acceptance.json, or drop the nodes list"), CONTRACT_REL));
		} else {
			const String scene_rel = want_scene.trim_prefix("res://");
			const String scene_abs = p_project_root.path_join(scene_rel);
			if (!FileAccess::exists(scene_abs)) {
				push(_violation("file_missing", "error",
						TTR("The main scene {scene_rel} does not exist").format(Dictionary({ { "scene_rel", scene_rel } })),
						TTR("Create the scene with scene.save before adding nodes to it"), scene_rel));
			} else {
				const Vector<String> actual = _scene_node_paths(_read_text(scene_abs));
				for (int i = 0; i < want_nodes.size(); i++) {
					const String want = String(want_nodes[i]).trim_prefix("res://");
					bool found = false;
					for (int j = 0; j < actual.size(); j++) {
						if (actual[j] == want) {
							found = true;
							break;
						}
					}
					if (!found) {
						push(_violation("node_missing", "error",
								TTR("The scene tree must contain {want}, but {scene_rel} has no such node").format(Dictionary({ { "want", want }, { "scene_rel", scene_rel } })),
								TTR("Create it with scene.mutate (operation=create) so it exists in the scene file, not only at runtime inside _ready()"), scene_rel));
					}
				}
			}
		}
	}

	const Array commands = contract.get("commands", Array());
	Array required;
	for (int i = 0; i < commands.size(); i++) {
		const String name = String(commands[i]).strip_edges();
		if (name.is_empty()) {
			continue;
		}
		required.push_back(name);
		if (found_commands.has(name)) {
			continue;
		}
		push(_violation("command_missing", "error",
				TTR("The contract requires acceptance command \"{name}\", but no .gd calls register_command(\"{v1}\", ...)").format(Dictionary({ { "name", name }, { "v1", name } })),
				TTR("Register this command in the game root script's _ready (when Engine.has_singleton(\"AgentHost\")). Currently registered: {v}").format(Dictionary({ { "v", _join_names(found_commands) } }))));
	}
	out["commands_required"] = required;

	const Array rules = contract.get("source_regex", Array());
	for (int i = 0; i < rules.size(); i++) {
		if (rules[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary rule = rules[i];
		const String pattern = String(rule.get("pattern", "")).strip_edges();
		if (pattern.is_empty()) {
			continue;
		}
		const String severity = String(rule.get("severity", "error")) == "warn" ? "warn" : "error";
		const String why = String(rule.get("why", pattern));
		const String glob = String(rule.get("file", "**/*.gd"));
		Vector<String> groups;
		Ref<RegEx> glob_re;
		glob_re.instantiate();
		if (glob_re->compile(_glob_to_regex(glob), false) != OK) {
			continue;
		}
		bool matched = false;
		bool any_file = false;
		for (int f = 0; f < scripts.size(); f++) {
			if (glob_re->search(scripts[f]).is_valid() == false) {
				continue;
			}
			any_file = true;
			const String text = _read_text(p_project_root.path_join(scripts[f]));
			if (_regex_matches(text, pattern, groups)) {
				matched = true;
				break;
			}
		}
		if (!any_file) {
			push(_violation("source_glob_empty", severity,
					TTR("The contract rule's file scope {glob} matched no scripts").format(Dictionary({ { "glob", glob } })),
					TTR("Put scripts under {glob}, or fix the contract's file scope").format(Dictionary({ { "glob", glob } }))));
			continue;
		}
		if (!matched) {
			push(_violation("source_rule_unmatched", severity,
					TTR("Contract rule is not satisfied: {why}").format(Dictionary({ { "why", why } })),
					TTR("Change the code according to the contract so {glob} contains content matching /{pattern}/").format(Dictionary({ { "glob", glob }, { "pattern", pattern } }))));
		}
	}

	out["violations"] = violations;
	out["errors"] = errors;
	out["warnings"] = warnings;
	out["ok"] = errors == 0;
	return out;
}

String acceptance_violation_line(const Dictionary &p_violation) {
	const String severity = String(p_violation.get("severity", "error"));
	const String message = String(p_violation.get("message", ""));
	const String fix = String(p_violation.get("fix", ""));
	return TTR("[{v}] {message} -> fix: {fix}").format(Dictionary({ { "v", severity == "warn" ? TTR("Warning") : TTR("Must fix") }, { "message", message }, { "fix", fix } }));
}

String acceptance_project_main_scene(const String &p_project_root) {
	const String path = p_project_root.path_join("project.godot");
	if (!FileAccess::exists(path)) {
		return String();
	}
	const String text = _read_text(path);
	Ref<RegEx> re;
	re.instantiate();
	if (re->compile("application/run/main_scene\\s*=\\s*\"([^\"]*)\"", false) != OK) {
		return String();
	}
	const Array matches = re->search_all(text);
	if (matches.is_empty()) {
		return String();
	}
	RegExMatch *match = Object::cast_to<RegExMatch>(matches[0]);
	return match == nullptr ? String() : match->get_string(1).strip_edges();
}

Array acceptance_scan_commands(const String &p_project_root) {
	Array out;
	Vector<String> scripts;
	_collect_files(p_project_root, String(), "gd", scripts);
	if (scripts.is_empty()) {
		return out;
	}
	Ref<RegEx> re;
	re.instantiate();
	if (re->compile("register_command\\s*\\(\\s*[\"']([^\"']+)[\"']", false) != OK) {
		return out;
	}
	for (int i = 0; i < scripts.size(); i++) {
		const String text = _read_text(p_project_root.path_join(scripts[i]));
		const Array matches = re->search_all(text);
		for (int m = 0; m < matches.size(); m++) {
			RegExMatch *match = Object::cast_to<RegExMatch>(matches[m]);
			if (match == nullptr) {
				continue;
			}
			const String name = match->get_string(1);
			if (!name.is_empty() && !out.has(name)) {
				out.push_back(name);
			}
		}
	}
	return out;
}

double acceptance_newest_source_mtime(const String &p_project_root) {
	double newest = 0.0;
	auto touch = [&](const String &p_abs) {
		if (!FileAccess::exists(p_abs)) {
			return;
		}
		const uint64_t modified = FileAccess::get_modified_time(p_abs);
		if (double(modified) > newest) {
			newest = double(modified);
		}
	};
	touch(p_project_root.path_join("project.godot"));
	Vector<String> gd;
	_collect_files(p_project_root, String(), "gd", gd);
	for (int i = 0; i < gd.size(); i++) {
		touch(p_project_root.path_join(gd[i]));
	}
	Vector<String> tscn;
	_collect_files(p_project_root, String(), "tscn", tscn);
	for (int i = 0; i < tscn.size(); i++) {
		touch(p_project_root.path_join(tscn[i]));
	}
	return newest;
}

} // namespace agent
