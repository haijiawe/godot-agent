#include "scene/scene_validate.h"

#include "agent_host.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/string/ustring.h"
#include "core/templates/hash_map.h"
#include "core/templates/hash_set.h"
#include "core/templates/vector.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"
#include "core/os/os.h"

namespace agent {

namespace {

constexpr int VALIDATE_MAX_SCENES = 400;
constexpr int VALIDATE_MAX_SCRIPTS = 2000;
constexpr int VALIDATE_MAX_VIOLATIONS = 200;
constexpr int64_t VALIDATE_MAX_FILE_BYTES = 1 << 20;

struct ConnectionRef {
	String signal;
	String from;
	String to;
	String method;
	int line = 0;
};

struct ScriptAttach {
	String node_path;
	String script_path;
};

struct SceneTree {
	String path;
	HashSet<String> nodes; // full node path; the root is the empty string
	HashSet<String> instances; // node paths that are instanced sub-scenes
	HashSet<String> unique_names;
	Vector<ScriptAttach> scripts;
	Vector<ConnectionRef> connections;
	bool has_instances = false;
};

struct PathUse {
	String token;
	String kind; // "$", "get_node", "has_node", "%"
	int line = 0;
};

// Reads a project file through the session overlay first: a staged write is the
// content the project will have after `changes.keep`, so validating the on-disk
// copy would report on state the agent already replaced.
bool read_project_text(AgentHost *p_host, const String &p_session_id, const String &p_path, String &r_text, bool &r_exists) {
	r_text = String();
	r_exists = false;
	if (p_host != nullptr && !p_session_id.is_empty()) {
		bool exists = false;
		String text;
		if (p_host->get_staged_text(p_session_id, p_path, text, exists)) {
			r_exists = exists;
			r_text = exists ? text : String();
			return true;
		}
	}
	r_exists = FileAccess::exists(p_path);
	if (!r_exists) {
		return true;
	}
	Ref<FileAccess> file = FileAccess::open(p_path, FileAccess::READ);
	if (file.is_null()) {
		return false;
	}
	if (file->get_length() > VALIDATE_MAX_FILE_BYTES) {
		r_text = String();
		return false;
	}
	r_text = file->get_as_utf8_string();
	return true;
}

void collect_files(const String &p_dir, const String &p_extension, Vector<String> &r_out, int p_limit) {
	if (int(r_out.size()) >= p_limit) {
		return;
	}
	Ref<DirAccess> dir = DirAccess::open(p_dir);
	if (dir.is_null()) {
		return;
	}
	dir->list_dir_begin();
	String entry = dir->get_next();
	while (!entry.is_empty() && int(r_out.size()) < p_limit) {
		if (entry.begins_with(".")) {
			entry = dir->get_next();
			continue;
		}
		const String full = p_dir.path_join(entry);
		if (dir->current_is_dir()) {
			collect_files(full, p_extension, r_out, p_limit);
		} else if (entry.get_extension().to_lower() == p_extension) {
			r_out.push_back(full);
		}
		entry = dir->get_next();
	}
	dir->list_dir_end();
}

bool attribute(const String &p_header, const String &p_key, String &r_value) {
	const String needle = " " + p_key + "=\"";
	const int at = p_header.find(needle);
	if (at < 0) {
		return false;
	}
	const int start = at + needle.length();
	const int end = p_header.find("\"", start);
	if (end < 0) {
		return false;
	}
	r_value = p_header.substr(start, end - start);
	return true;
}

// `.tscn` is a small declarative format: `[node ...]` headers, `key = value`
// property lines that belong to the last node, and `[connection ...]` headers.
// Parsing it textually keeps validation static: loading the PackedScene would
// run constructors and `_init` on every script in the project.
SceneTree parse_scene(const String &p_path, const String &p_text) {
	SceneTree scene;
	scene.path = p_path;
	scene.nodes.insert(String());
	HashMap<String, String> script_ids;
	String current_node;
	bool have_node = false;

	const PackedStringArray lines = p_text.split("\n");
	for (int i = 0; i < lines.size(); i++) {
		const String line = lines[i].strip_edges();
		if (line.is_empty()) {
			continue;
		}
		if (line.begins_with("[ext_resource")) {
			String type;
			String path;
			String id;
			attribute(line, "type", type);
			attribute(line, "path", path);
			attribute(line, "id", id);
			if (type == "Script" && !id.is_empty() && !path.is_empty()) {
				script_ids.insert(id, path);
			}
			continue;
		}
		if (line.begins_with("[connection")) {
			ConnectionRef conn;
			attribute(line, "signal", conn.signal);
			attribute(line, "from", conn.from);
			attribute(line, "to", conn.to);
			attribute(line, "method", conn.method);
			conn.line = i + 1;
			scene.connections.push_back(conn);
			continue;
		}
		if (line.begins_with("[node")) {
			String name;
			String parent;
			attribute(line, "name", name);
			const bool has_parent = attribute(line, "parent", parent);
			String node_path;
			if (!has_parent) {
				node_path = String(); // the scene root
			} else if (parent == "." || parent.is_empty()) {
				node_path = name;
			} else {
				node_path = parent + "/" + name;
			}
			scene.nodes.insert(node_path);
			if (line.find(" instance=") >= 0) {
				scene.instances.insert(node_path);
				scene.has_instances = true;
			}
			current_node = node_path;
			have_node = true;
			continue;
		}
		if (!have_node) {
			continue;
		}
		if (line.begins_with("unique_name_in_owner = true")) {
			const int slash = current_node.rfind("/");
			const String own_name = slash >= 0 ? current_node.substr(slash + 1) : current_node;
			if (!own_name.is_empty()) {
				scene.unique_names.insert(own_name);
			}
			continue;
		}
		if (line.begins_with("script = ExtResource(")) {
			const int open = line.find("(");
			const int quote = line.find("\"", open + 1);
			const int close = quote >= 0 ? line.find("\"", quote + 1) : -1;
			if (quote > 0 && close > quote) {
				const String id = line.substr(quote + 1, close - quote - 1);
				if (script_ids.has(id)) {
					ScriptAttach attach;
					attach.node_path = current_node;
					attach.script_path = script_ids[id];
					scene.scripts.push_back(attach);
				}
			}
		}
	}
	return scene;
}

String normalize_path(const String &p_base, const String &p_relative) {
	String joined = p_relative;
	if (p_base.is_empty()) {
		joined = p_relative;
	} else if (p_relative.begins_with("..")) {
		joined = p_base + "/" + p_relative;
	} else {
		joined = p_base + "/" + p_relative;
	}
	Vector<String> parts;
	const PackedStringArray segments = joined.split("/");
	for (int i = 0; i < segments.size(); i++) {
		const String segment = segments[i];
		if (segment.is_empty() || segment == ".") {
			continue;
		}
		if (segment == "..") {
			if (!parts.is_empty()) {
				parts.remove_at(parts.size() - 1);
			}
			continue;
		}
		parts.push_back(segment);
	}
	String out;
	for (int i = 0; i < parts.size(); i++) {
		if (i > 0) {
			out += "/";
		}
		out += parts[i];
	}
	return out;
}

enum ResolveState {
	RESOLVE_FOUND,
	RESOLVE_MISSING,
	RESOLVE_VIA_INSTANCE,
	RESOLVE_SKIPPED,
};

ResolveState resolve_target(const SceneTree &p_scene, const String &p_base, const String &p_relative) {
	String relative = p_relative;
	if (relative.is_empty()) {
		return RESOLVE_SKIPPED;
	}
	if (relative.begins_with("/root") || relative.begins_with("/")) {
		return RESOLVE_SKIPPED; // points above the scene root; not ours to judge
	}
	if (relative.begins_with("%")) {
		const String unique = relative.substr(1);
		if (p_scene.unique_names.has(unique)) {
			return RESOLVE_FOUND;
		}
		return p_scene.has_instances ? RESOLVE_VIA_INSTANCE : RESOLVE_MISSING;
	}
	const String target = normalize_path(p_base, relative);
	if (p_scene.nodes.has(target)) {
		return RESOLVE_FOUND;
	}
	const PackedStringArray segments = target.split("/");
	String prefix;
	for (int i = 0; i < segments.size(); i++) {
		if (segments[i].is_empty()) {
			continue;
		}
		prefix = prefix.is_empty() ? segments[i] : prefix + "/" + segments[i];
		if (p_scene.instances.has(prefix)) {
			return RESOLVE_VIA_INSTANCE;
		}
	}
	return RESOLVE_MISSING;
}

bool is_ident_char(char32_t p_char) {
	return (p_char >= 'a' && p_char <= 'z') || (p_char >= 'A' && p_char <= 'Z') ||
			(p_char >= '0' && p_char <= '9') || p_char == '_' || p_char == '/' || p_char == '-';
}

// One pass over one script. The scanner keeps string and comment state so a `$`
// inside a string literal or a comment is not mistaken for a node path, and it
// only accepts literal arguments for `get_node`/`has_node` — a variable means
// the path cannot be judged statically.
Vector<PathUse> scan_script(const String &p_text) {
	Vector<PathUse> uses;
	const PackedStringArray lines = p_text.split("\n");
	for (int i = 0; i < lines.size(); i++) {
		const String &line = lines[i];
		const int length = line.length();
		int j = 0;
		while (j < length) {
			const char32_t ch = line[j];
			if (ch == '#') {
				break;
			}
			if (ch == '"' || ch == '\'') {
				const char32_t quote = ch;
				j++;
				while (j < length && line[j] != quote) {
					if (line[j] == '\\') {
						j++;
					}
					j++;
				}
				j++;
				continue;
			}
			if (ch == '$') {
				PathUse use;
				use.line = i + 1;
				use.kind = "$";
				int k = j + 1;
				if (k < length && (line[k] == '"' || line[k] == '\'')) {
					const char32_t quote = line[k];
					k++;
					const int start = k;
					while (k < length && line[k] != quote) {
						k++;
					}
					use.token = line.substr(start, k - start);
					j = k + 1;
				} else {
					const int start = k;
					while (k < length && (is_ident_char(line[k]) || line[k] == '%')) {
						k++;
					}
					use.token = line.substr(start, k - start);
					j = k;
				}
				if (!use.token.is_empty()) {
					uses.push_back(use);
				}
				continue;
			}
			if (ch == '%' && j + 1 < length && is_ident_char(line[j + 1]) && line[j + 1] != '/') {
				PathUse use;
				use.line = i + 1;
				use.kind = "%";
				int k = j + 1;
				const int start = k;
				while (k < length && is_ident_char(line[k])) {
					k++;
				}
				use.token = "%" + line.substr(start, k - start);
				if (use.token.length() > 1) {
					uses.push_back(use);
				}
				j = k;
				continue;
			}
			if (ch == 'g' && line.substr(j, 9) == "get_node(") {
				int k = j + 9;
				while (k < length && line[k] == ' ') {
					k++;
				}
				if (k < length && (line[k] == '"' || line[k] == '\'')) {
					const char32_t quote = line[k];
					k++;
					const int start = k;
					while (k < length && line[k] != quote) {
						k++;
					}
					PathUse use;
					use.line = i + 1;
					use.kind = "get_node";
					use.token = line.substr(start, k - start);
					if (!use.token.is_empty()) {
						uses.push_back(use);
					}
				}
				j = k;
				continue;
			}
			if (ch == 'h' && line.substr(j, 9) == "has_node(") {
				int k = j + 9;
				while (k < length && line[k] == ' ') {
					k++;
				}
				if (k < length && (line[k] == '"' || line[k] == '\'')) {
					const char32_t quote = line[k];
					k++;
					const int start = k;
					while (k < length && line[k] != quote) {
						k++;
					}
					PathUse use;
					use.line = i + 1;
					use.kind = "has_node";
					use.token = line.substr(start, k - start);
					if (!use.token.is_empty()) {
						uses.push_back(use);
					}
				}
				j = k;
				continue;
			}
			j++;
		}
	}
	return uses;
}

void add_violation(Array &r_out, HashSet<String> &r_seen, const String &p_scene, const String &p_node,
		const String &p_script, int p_line, const String &p_kind, const String &p_token, const String &p_reason) {
	if (r_out.size() >= VALIDATE_MAX_VIOLATIONS) {
		return;
	}
	const String key = p_script + "|" + itos(p_line) + "|" + p_token + "|" + p_scene;
	if (r_seen.has(key)) {
		return;
	}
	r_seen.insert(key);
	Dictionary item;
	if (!p_scene.is_empty()) {
		item["scene"] = p_scene;
	}
	if (!p_node.is_empty()) {
		item["node"] = p_node;
	}
	if (!p_script.is_empty()) {
		item["script"] = p_script;
	}
	item["line"] = p_line;
	item["kind"] = p_kind;
	item["path"] = p_token;
	item["reason"] = p_reason;
	r_out.push_back(item);
}

} // namespace

ToolResult tool_scene_validate(ToolContext &p_ctx) {
	const uint64_t started = OS::get_singleton()->get_ticks_msec();
	int limit_violations = VALIDATE_MAX_VIOLATIONS;
	if (p_ctx.args.has("limit")) {
		limit_violations = CLAMP(int(p_ctx.args["limit"]), 1, VALIDATE_MAX_VIOLATIONS);
	}
	const bool include_addons = p_ctx.args.has("include_addons") && bool(p_ctx.args["include_addons"]);
	String only_path;
	if (p_ctx.args.has("path")) {
		only_path = String(p_ctx.args["path"]).strip_edges();
	}

	Vector<String> scene_files;
	if (!only_path.is_empty()) {
		if (!FileAccess::exists(only_path)) {
			Dictionary data;
			data["path"] = only_path;
			return ToolResult::failure("not_found", "scene file was not found", data);
		}
		scene_files.push_back(only_path);
	} else {
		collect_files("res://", "tscn", scene_files, VALIDATE_MAX_SCENES);
	}

	HashMap<String, Vector<PathUse>> script_cache;
	HashSet<String> seen;
	Array violations;
	int scenes_scanned = 0;
	int scripts_checked = 0;
	int paths_checked = 0;
	int skipped_paths = 0;
	int via_instance = 0;
	int missing_scene_files = 0;
	int unreadable_scripts = 0;
	Array scanned_scenes;

	for (int i = 0; i < scene_files.size(); i++) {
		const String scene_path = scene_files[i];
		if (!include_addons && scene_path.begins_with("res://addons/")) {
			continue;
		}
		String scene_text;
		bool scene_exists = false;
		if (!read_project_text(p_ctx.host, p_ctx.session_id, scene_path, scene_text, scene_exists) || !scene_exists) {
			missing_scene_files++;
			continue;
		}
		if (scene_text.is_empty()) {
			missing_scene_files++;
			continue;
		}
		const SceneTree scene = parse_scene(scene_path, scene_text);
		scenes_scanned++;
		scanned_scenes.push_back(scene_path);

		for (int c = 0; c < scene.connections.size(); c++) {
			const ConnectionRef &conn = scene.connections[c];
			const ResolveState from_state = resolve_target(scene, String(), conn.from);
			const ResolveState to_state = resolve_target(scene, String(), conn.to);
			if (from_state == RESOLVE_MISSING) {
				add_violation(violations, seen, scene_path, conn.from, String(), conn.line, "connection.from", conn.from,
						"signal " + conn.signal + " is connected from a node that does not exist");
			}
			if (to_state == RESOLVE_MISSING) {
				add_violation(violations, seen, scene_path, conn.to, String(), conn.line, "connection.to", conn.to,
						"signal " + conn.signal + " is connected to a node that does not exist");
			}
			if (from_state == RESOLVE_VIA_INSTANCE || to_state == RESOLVE_VIA_INSTANCE) {
				via_instance++;
			}
		}

		for (int s = 0; s < scene.scripts.size(); s++) {
			const ScriptAttach &attach = scene.scripts[s];
			if (int(script_cache.size()) >= VALIDATE_MAX_SCRIPTS && !script_cache.has(attach.script_path)) {
				continue;
			}
			if (!script_cache.has(attach.script_path)) {
				String script_text;
				bool script_exists = false;
				if (!read_project_text(p_ctx.host, p_ctx.session_id, attach.script_path, script_text, script_exists) || !script_exists) {
					unreadable_scripts++;
					script_cache.insert(attach.script_path, Vector<PathUse>());
					continue;
				}
				script_cache.insert(attach.script_path, scan_script(script_text));
			}
			const Vector<PathUse> &uses = script_cache[attach.script_path];
			scripts_checked++;
			for (int u = 0; u < uses.size(); u++) {
				paths_checked++;
				const ResolveState state = resolve_target(scene, attach.node_path, uses[u].token);
				if (state == RESOLVE_SKIPPED) {
					skipped_paths++;
					continue;
				}
				if (state == RESOLVE_VIA_INSTANCE) {
					via_instance++;
					continue;
				}
				if (state == RESOLVE_MISSING) {
					add_violation(violations, seen, scene_path, attach.node_path, attach.script_path, uses[u].line,
							uses[u].kind, uses[u].token,
							uses[u].kind == "%" ? String("no node in this scene is marked unique with that name")
												: String("path does not resolve from this node"));
				}
			}
		}
	}

	Dictionary counts;
	counts["missing_node_path"] = violations.size();
	counts["scenes"] = scenes_scanned;
	counts["script_attachments"] = scripts_checked;

	Dictionary data;
	data["violations"] = violations;
	data["violation_count"] = violations.size();
	data["scenes_scanned"] = scenes_scanned;
	data["scripts_checked"] = scripts_checked;
	data["paths_checked"] = paths_checked;
	data["skipped_paths"] = skipped_paths;
	data["unresolved_via_instance"] = via_instance;
	data["unreadable_scripts"] = unreadable_scripts;
	data["missing_scene_files"] = missing_scene_files;
	data["scenes"] = scanned_scenes;
	data["counts"] = counts;
	data["truncated"] = violations.size() >= limit_violations || scene_files.size() >= VALIDATE_MAX_SCENES;
	data["elapsed_ms"] = int64_t(OS::get_singleton()->get_ticks_msec()) - int64_t(started);
	if (!violations.is_empty()) {
		data["hint"] = "Fix the path or the node name; a path that crosses an instanced sub-scene cannot be judged statically and is reported as unresolved_via_instance.";
		data["fix"] = "Rename in the scene and the script in the same turn, then run scene.validate again with path=<scene> to confirm zero violations.";
	}
	return ToolResult::success(data);
}

} // namespace agent