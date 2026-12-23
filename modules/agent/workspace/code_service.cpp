/**************************************************************************/
/*  code_service.cpp                                                      */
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

#include "workspace/code_service.h"

#include "agent_host.h"
#include "workspace/text.h"
#include "workspace/workspace_util.h"

#include "core/errors.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/object/class_db.h"
#include "core/path_sandbox.h"
#include "core/tool_args.h"

#include "modules/gdscript/gdscript_parser.h"

namespace agent {

namespace {

constexpr int64_t SYMBOL_MAX_FILE_BYTES = 1024 * 1024;
constexpr int SYMBOL_MAX_FILES = 2000;
constexpr int SYMBOL_MAX_PATHS = 256;
constexpr int SYMBOL_PREVIEW_CHARS = 240;

bool is_known_kind(const String &p_kind) {
	return p_kind == "script" || p_kind == "class" || p_kind == "function" ||
			p_kind == "variable" || p_kind == "signal" || p_kind == "constant" ||
			p_kind == "enum" || p_kind == "enum_value";
}

String relative_from_logical(const String &p_logical) {
	String relative = p_logical.begins_with("res://") ? p_logical.substr(6) : p_logical;
	while (relative.begins_with("/")) {
		relative = relative.substr(1);
	}
	return relative;
}

String line_preview(const PackedStringArray &p_lines, int p_line) {
	if (p_lines.is_empty()) {
		return String();
	}
	const int index = CLAMP(p_line - 1, 0, p_lines.size() - 1);
	const String line = p_lines[index].strip_edges();
	return line.length() > SYMBOL_PREVIEW_CHARS ? line.substr(0, SYMBOL_PREVIEW_CHARS) + "..." : line;
}

String first_preview(const PackedStringArray &p_lines) {
	for (int i = 0; i < p_lines.size(); i++) {
		const String line = p_lines[i].strip_edges();
		if (!line.is_empty()) {
			return line.length() > SYMBOL_PREVIEW_CHARS ? line.substr(0, SYMBOL_PREVIEW_CHARS) + "..." : line;
		}
	}
	return String();
}

CodeSymbol make_symbol(const String &p_path, const String &p_name, const String &p_kind,
		const String &p_container, const GDScriptParser::Node *p_node,
		const PackedStringArray &p_lines) {
	CodeSymbol symbol;
	symbol.path = p_path;
	symbol.name = p_name;
	symbol.kind = p_kind;
	symbol.container = p_container;
	symbol.line = MAX(1, p_node->start_line);
	symbol.column = MAX(1, p_node->start_column);
	symbol.end_line = MAX(symbol.line, p_node->end_line);
	symbol.preview = line_preview(p_lines, symbol.line);
	return symbol;
}

void collect_class(const GDScriptParser::ClassNode *p_class, const String &p_container,
		const String &p_path, const PackedStringArray &p_lines, Vector<CodeSymbol> &r_symbols) {
	for (int i = 0; i < int(p_class->members.size()); i++) {
		const GDScriptParser::ClassNode::Member &member = p_class->members[i];
		if (member.type == GDScriptParser::ClassNode::Member::UNDEFINED ||
				member.type == GDScriptParser::ClassNode::Member::GROUP) {
			continue;
		}
		const GDScriptParser::Node *source = member.get_source_node();
		if (source == nullptr) {
			continue;
		}
		if (member.type == GDScriptParser::ClassNode::Member::ENUM && member.m_enum->identifier == nullptr) {
			continue; // Unnamed enum values are added to the class directly.
		}
		const String name = member.get_name();
		if (name.is_empty()) {
			continue;
		}

		String kind;
		String container = p_container;
		switch (member.type) {
			case GDScriptParser::ClassNode::Member::CLASS:
				kind = "class";
				break;
			case GDScriptParser::ClassNode::Member::CONSTANT:
				kind = "constant";
				break;
			case GDScriptParser::ClassNode::Member::FUNCTION:
				kind = "function";
				break;
			case GDScriptParser::ClassNode::Member::SIGNAL:
				kind = "signal";
				break;
			case GDScriptParser::ClassNode::Member::VARIABLE:
				kind = "variable";
				break;
			case GDScriptParser::ClassNode::Member::ENUM:
				kind = "enum";
				break;
			case GDScriptParser::ClassNode::Member::ENUM_VALUE:
				kind = "enum_value";
				break;
			default:
				continue;
		}

		r_symbols.push_back(make_symbol(p_path, name, kind, container, source, p_lines));
		if (member.type == GDScriptParser::ClassNode::Member::CLASS) {
			collect_class(member.m_class, container + "." + name, p_path, p_lines, r_symbols);
		} else if (member.type == GDScriptParser::ClassNode::Member::ENUM) {
			const GDScriptParser::EnumNode *enum_node = member.m_enum;
			for (int j = 0; j < int(enum_node->values.size()); j++) {
				const GDScriptParser::EnumNode::Value &value = enum_node->values[j];
				if (value.identifier == nullptr) {
					continue;
				}
				r_symbols.push_back(make_symbol(p_path, String(value.identifier->name), "enum_value",
						container + "." + name, value.identifier, p_lines));
			}
		}
	}
}

bool parse_symbols(const TextFile &p_file, const String &p_path, Vector<CodeSymbol> &r_symbols) {
	GDScriptParser parser;
	const Error parse_error = parser.parse(p_file.text, p_path, false);
	const GDScriptParser::ClassNode *head = parser.get_tree();
	if (parse_error != OK || head == nullptr || !parser.get_errors().is_empty()) {
		return false;
	}

	const PackedStringArray lines = p_file.text.split("\n");
	const String file_base = p_path.get_file().get_basename();
	const String global_name = String(head->get_global_name());
	const String script_name = global_name.is_empty() ? file_base : global_name;

	CodeSymbol script;
	script.path = p_path;
	script.name = file_base;
	script.kind = "script";
	script.line = 1;
	script.column = 1;
	script.end_line = MAX(1, lines.size());
	script.preview = first_preview(lines);
	r_symbols.push_back(script);

	if (!global_name.is_empty() && head->identifier != nullptr) {
		CodeSymbol class_symbol = make_symbol(p_path, global_name, "class", String(), head->identifier, lines);
		class_symbol.end_line = MAX(class_symbol.line, head->end_line);
		r_symbols.push_back(class_symbol);
	}
	collect_class(head, script_name, p_path, lines, r_symbols);
	return true;
}

Dictionary base_result(int p_scanned_files, int p_parsed_files, int p_cached_files,
		int p_parse_errors, int p_skipped_large, int p_skipped_decode, int p_skipped_missing,
		bool p_scan_truncated) {
	Dictionary data;
	data["scanned_files"] = p_scanned_files;
	data["parsed_files"] = p_parsed_files;
	data["cached_files"] = p_cached_files;
	data["parse_error_count"] = p_parse_errors;
	data["skipped_large"] = p_skipped_large;
	data["skipped_decode"] = p_skipped_decode;
	data["skipped_missing"] = p_skipped_missing;
	data["scan_truncated"] = p_scan_truncated;
	return data;
}

struct IntelSymbol {
	String path;
	String name;
	String kind;
	String container;
	String preview;
	int line = 1;
	int column = 1;
	int end_line = 1;
};

struct IntelToken {
	String text;
	int start = 0;
	int end = 0;
};

bool is_ident_start(char32_t p_char) {
	return (p_char >= 'A' && p_char <= 'Z') || (p_char >= 'a' && p_char <= 'z') || p_char == '_';
}

bool is_ident_char(char32_t p_char) {
	return is_ident_start(p_char) || (p_char >= '0' && p_char <= '9');
}

// Replaces comments and string literals with spaces while keeping columns
// stable. Triple-quoted strings carry their state across lines.
Vector<String> mask_code_lines(const PackedStringArray &p_lines) {
	Vector<String> masked;
	masked.resize(p_lines.size());
	bool in_triple = false;
	char32_t triple_quote = 0;
	for (int line_index = 0; line_index < p_lines.size(); line_index++) {
		const String &line = p_lines[line_index];
		String out = line;
		int i = 0;
		while (i < line.length()) {
			const char32_t c = line[i];
			if (in_triple) {
				if (c == triple_quote && i + 2 < line.length() && line[i + 1] == triple_quote && line[i + 2] == triple_quote) {
					for (int k = 0; k < 3; k++) {
						out[i + k] = ' ';
					}
					i += 3;
					in_triple = false;
					continue;
				}
				out[i] = ' ';
				i++;
				continue;
			}
			if (c == '#') {
				for (; i < line.length(); i++) {
					out[i] = ' ';
				}
				break;
			}
			if (c == '"' || c == '\'') {
				const bool triple = i + 2 < line.length() && line[i + 1] == c && line[i + 2] == c;
				if (triple) {
					for (int k = 0; k < 3; k++) {
						out[i + k] = ' ';
					}
					i += 3;
					in_triple = true;
					triple_quote = c;
					continue;
				}
				out[i] = ' ';
				i++;
				while (i < line.length()) {
					const char32_t inner = line[i];
					if (inner == '\\' && i + 1 < line.length()) {
						out[i] = ' ';
						out[i + 1] = ' ';
						i += 2;
						continue;
					}
					out[i] = ' ';
					i++;
					if (inner == c) {
						break;
					}
				}
				continue;
			}
			i++;
		}
		masked.write[line_index] = out;
	}
	return masked;
}

IntelToken token_at(const Vector<String> &p_masked, const PackedStringArray &p_lines, int p_line, int p_column) {
	IntelToken token;
	if (p_line < 1 || p_line > p_masked.size()) {
		return token;
	}
	const String &code = p_masked[p_line - 1];
	const String &source = p_lines[p_line - 1];
	const int column = CLAMP(p_column, 1, MAX(1, source.length() + 1));
	int i = 0;
	while (i < code.length()) {
		if (!is_ident_start(code[i])) {
			i++;
			continue;
		}
		const int start = i;
		i++;
		while (i < code.length() && is_ident_char(code[i])) {
			i++;
		}
		const int token_end = i;
		const int token_start_column = start + 1;
		const int token_end_column = token_end;
		if (column >= token_start_column && column <= token_end_column) {
			token.text = source.substr(start, token_end - start);
			token.start = start;
			token.end = token_end;
			return token;
		}
	}
	return token;
}

String qualifier_before(const String &p_code, int p_token_start) {
	int i = p_token_start - 1;
	while (i >= 0 && (p_code[i] == ' ' || p_code[i] == '\t')) {
		i--;
	}
	if (i < 0 || p_code[i] != '.') {
		return String();
	}
	i--;
	while (i >= 0 && (p_code[i] == ' ' || p_code[i] == '\t')) {
		i--;
	}
	const int end = i + 1;
	while (i >= 0 && is_ident_char(p_code[i])) {
		i--;
	}
	return p_code.substr(i + 1, end - i - 1);
}

String line_preview_at(const PackedStringArray &p_lines, int p_line) {
	if (p_lines.is_empty()) {
		return String();
	}
	const String line = p_lines[CLAMP(p_line - 1, 0, p_lines.size() - 1)].strip_edges();
	return line.length() > SYMBOL_PREVIEW_CHARS ? line.substr(0, SYMBOL_PREVIEW_CHARS) + "..." : line;
}

bool collect_intel_symbols(const ToolContext &p_ctx, CodeService &p_service,
		const Vector<String> &p_paths, Vector<IntelSymbol> &r_symbols, String &r_code, String &r_message) {
	int cursor = 0;
	int guard = 0;
	while (guard++ < 20) {
		const ToolResult result = p_service.query(p_ctx, p_paths, Vector<String>(), Vector<String>(),
				String(), Vector<String>(), 1000, cursor);
		if (!result.ok) {
			r_code = result.code;
			r_message = result.message;
			return false;
		}
		const Array symbols = result.data.has("symbols") ? Array(result.data["symbols"]) : Array();
		for (int i = 0; i < symbols.size(); i++) {
			if (symbols[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary item = symbols[i];
			IntelSymbol symbol;
			symbol.path = item.get("path", "");
			symbol.name = item.get("name", "");
			symbol.kind = item.get("kind", "");
			symbol.container = item.get("container", "");
			symbol.preview = item.get("preview", "");
			symbol.line = int(item.get("line", 1));
			symbol.column = int(item.get("column", 1));
			symbol.end_line = int(item.get("end_line", symbol.line));
			r_symbols.push_back(symbol);
		}
		const int next = int(result.data.get("next_cursor", -1));
		if (next < 0) {
			break;
		}
		cursor = next;
	}
	return true;
}

String infer_symbol_type(const IntelSymbol &p_symbol) {
	const String preview = p_symbol.preview;
	const int colon = preview.find(":");
	if (colon >= 0) {
		String rest = preview.substr(colon + 1).strip_edges();
		int end = 0;
		while (end < rest.length() && is_ident_char(rest[end])) {
			end++;
		}
		if (end > 0) {
			return rest.substr(0, end);
		}
	}
	const int new_at = preview.find(".new(");
	if (new_at > 0) {
		int i = new_at - 1;
		while (i >= 0 && (preview[i] == ' ' || preview[i] == '\t')) {
			i--;
		}
		const int end = i + 1;
		while (i >= 0 && is_ident_char(preview[i])) {
			i--;
		}
		if (end > i + 1) {
			return preview.substr(i + 1, end - i - 1);
		}
	}
	return String();
}

Array symbols_to_array(const Vector<IntelSymbol> &p_symbols, int p_limit = -1) {
	Array result;
	const int limit = p_limit < 0 ? p_symbols.size() : MIN(p_limit, p_symbols.size());
	for (int i = 0; i < limit; i++) {
		Dictionary item;
		item["path"] = p_symbols[i].path;
		item["name"] = p_symbols[i].name;
		item["kind"] = p_symbols[i].kind;
		item["container"] = p_symbols[i].container;
		item["line"] = p_symbols[i].line;
		item["column"] = p_symbols[i].column;
		item["end_line"] = p_symbols[i].end_line;
		item["preview"] = p_symbols[i].preview;
		result.push_back(item);
	}
	return result;
}

String class_path_for(const String &p_name, const Vector<IntelSymbol> &p_all) {
	for (int i = 0; i < p_all.size(); i++) {
		if (p_all[i].kind == "class" && p_all[i].container.is_empty() && p_all[i].name == p_name) {
			return p_all[i].path;
		}
	}
	for (int i = 0; i < p_all.size(); i++) {
		if (p_all[i].kind == "script" && p_all[i].path.get_file().get_basename() == p_name) {
			return p_all[i].path;
		}
	}
	return String();
}

Vector<IntelSymbol> resolve_definitions(const String &p_name, const String &p_qualifier,
		const String &p_current_path, const Vector<IntelSymbol> &p_local,
		const Vector<IntelSymbol> &p_all, HashMap<String, String> &p_autoloads,
		bool &r_builtin) {
	Vector<IntelSymbol> result;
	r_builtin = false;

	Vector<IntelSymbol> local_matches;
	for (int i = 0; i < p_local.size(); i++) {
		if (p_local[i].name == p_name) {
			local_matches.push_back(p_local[i]);
		}
	}

	if (p_qualifier.is_empty() || p_qualifier == "self") {
		if (!local_matches.is_empty()) {
			return local_matches;
		}
	} else {
		IntelSymbol receiver;
		bool found_receiver = false;
		for (int i = 0; i < p_local.size(); i++) {
			if (p_local[i].name == p_qualifier &&
					(p_local[i].kind == "variable" || p_local[i].kind == "constant")) {
				receiver = p_local[i];
				found_receiver = true;
				break;
			}
		}
		String receiver_path;
		if (found_receiver) {
			const String type = infer_symbol_type(receiver);
			if (!type.is_empty()) {
				receiver_path = class_path_for(type, p_all);
			}
		}
		if (receiver_path.is_empty() && ClassDB::class_exists(p_qualifier)) {
			r_builtin = true;
			return result;
		}
		if (receiver_path.is_empty()) {
			receiver_path = class_path_for(p_qualifier, p_all);
		}
		if (!receiver_path.is_empty()) {
			for (int i = 0; i < p_all.size(); i++) {
				if (p_all[i].path == receiver_path && p_all[i].name == p_name &&
						p_all[i].kind != "script") {
					result.push_back(p_all[i]);
				}
			}
			if (!result.is_empty()) {
				return result;
			}
		}
	}

	for (int i = 0; i < p_all.size(); i++) {
		if (p_all[i].name == p_name && p_all[i].path != p_current_path) {
			result.push_back(p_all[i]);
		}
	}
	if (!result.is_empty()) {
		return result;
	}
	if (ClassDB::class_exists(p_name)) {
		r_builtin = true;
		return result;
	}
	if (p_autoloads.has(p_name)) {
		IntelSymbol autoload;
		autoload.name = p_name;
		autoload.kind = "autoload";
		autoload.path = p_autoloads[p_name];
		autoload.preview = "autoload " + autoload.path;
		result.push_back(autoload);
	}
	return result;
}

void collect_gd_files(const String &p_root, const String &p_relative, Vector<String> &r_files, int p_limit = 2000) {
	if (r_files.size() >= p_limit) {
		return;
	}
	const String absolute = p_relative.is_empty() ? p_root : p_root.path_join(p_relative);
	Ref<DirAccess> dir = DirAccess::open(absolute);
	if (dir.is_null()) {
		return;
	}
	PackedStringArray dirs = dir->get_directories();
	dirs.sort();
	for (int i = 0; i < dirs.size() && r_files.size() < p_limit; i++) {
		if (workspace_util::is_skipped_dir(dirs[i]) || dir->is_link(absolute.path_join(dirs[i]))) {
			continue;
		}
		const String child = p_relative.is_empty() ? dirs[i] : p_relative + "/" + dirs[i];
		collect_gd_files(p_root, child, r_files, p_limit);
	}
	PackedStringArray files = dir->get_files();
	files.sort();
	for (int i = 0; i < files.size() && r_files.size() < p_limit; i++) {
		if (dir->is_link(absolute.path_join(files[i]))) {
			continue;
		}
		if (files[i].get_extension().to_lower() != "gd") {
			continue;
		}
		r_files.push_back(p_relative.is_empty() ? files[i] : p_relative + "/" + files[i]);
	}
}

bool read_project_source(const ToolContext &p_ctx, const String &p_logical, TextFile &r_file,
		bool &r_staged, String &r_code, String &r_message) {
	r_staged = false;
	if (p_ctx.host != nullptr && !p_ctx.session_id.is_empty()) {
		String staged_text;
		bool staged_exists = false;
		bool staged_bom = false;
		if (p_ctx.host->get_staged_text(p_ctx.session_id, p_logical, staged_text, staged_exists, &staged_bom)) {
			if (!staged_exists) {
				r_code = err::NOT_FOUND;
				r_message = "file is staged for deletion";
				return false;
			}
			r_file.text = staged_text;
			r_file.bom = staged_bom;
			r_staged = true;
			return true;
		}
	}
	const PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(p_logical);
	if (!resolved.ok) {
		r_code = resolved.error_code;
		r_message = resolved.error_message;
		return false;
	}
	return read_text_file(resolved.absolute, 2 * 1024 * 1024, r_file, r_code, r_message);
}

HashMap<String, String> load_autoloads(const ToolContext &p_ctx) {
	HashMap<String, String> autoloads;
	TextFile project;
	String code;
	String message;
	bool staged = false;
	if (!read_project_source(p_ctx, "res://project.godot", project, staged, code, message)) {
		return autoloads;
	}
	bool in_section = false;
	const PackedStringArray lines = project.text.split("\n");
	for (int i = 0; i < lines.size(); i++) {
		const String line = lines[i].strip_edges();
		if (line.begins_with("[") && line.ends_with("]")) {
			in_section = line == "[autoload]";
			continue;
		}
		if (!in_section || line.is_empty() || line.begins_with(";") || line.begins_with("#")) {
			continue;
		}
		const int eq = line.find("=");
		if (eq <= 0) {
			continue;
		}
		const String name = line.substr(0, eq).strip_edges();
		String path = line.substr(eq + 1).strip_edges();
		if (path.length() >= 2 && (path[0] == '"' || path[0] == '\'')) {
			path = path.substr(1, path.length() - 2);
		}
		if (path.begins_with("*")) {
			path = path.substr(1);
		}
		if (name.is_valid_identifier() && path.begins_with("res://")) {
			autoloads[name] = path;
		}
	}
	return autoloads;
}

Array native_members(const String &p_class, const String &p_prefix, int p_limit) {
	Array result;
	if (!ClassDB::class_exists(p_class)) {
		return result;
	}
	HashSet<String> seen;
	List<MethodInfo> methods;
	ClassDB::get_method_list(p_class, &methods, false);
	for (const MethodInfo &method : methods) {
		const String name = method.name;
		if (!name.begins_with(p_prefix) || seen.has(name)) {
			continue;
		}
		seen.insert(name);
		Dictionary item;
		item["name"] = name;
		item["kind"] = "method";
		item["source"] = "native";
		item["detail"] = String(method.return_val.type != Variant::NIL ? Variant::get_type_name(method.return_val.type) : "void");
		result.push_back(item);
		if (result.size() >= p_limit) {
			return result;
		}
	}
	List<PropertyInfo> properties;
	ClassDB::get_property_list(p_class, &properties, true);
	for (const PropertyInfo &property : properties) {
		const String name = property.name;
		if (!name.begins_with(p_prefix) || seen.has(name)) {
			continue;
		}
		seen.insert(name);
		Dictionary item;
		item["name"] = name;
		item["kind"] = "property";
		item["source"] = "native";
		item["detail"] = Variant::get_type_name(property.type);
		result.push_back(item);
		if (result.size() >= p_limit) {
			return result;
		}
	}
	return result;
}

} // namespace

void CodeService::initialize(const String &p_project_root) {
	root = p_project_root.replace("\\", "/").simplify_path();
	while (root.length() > 1 && root.ends_with("/")) {
		root = root.substr(0, root.length() - 1);
	}
	cache.clear();
}

void CodeService::_collect_files(const String &p_relative_dir, const Vector<String> &p_include,
		const Vector<String> &p_exclude, Vector<String> &r_files,
		HashSet<String> &r_seen, int &r_dirs, bool &r_truncated) {
	if (r_files.size() >= SYMBOL_MAX_FILES) {
		r_truncated = true;
		return;
	}
	const String absolute = p_relative_dir.is_empty() ? root : root.path_join(p_relative_dir);
	Ref<DirAccess> dir = DirAccess::open(absolute);
	if (dir.is_null()) {
		return;
	}
	r_dirs++;

	PackedStringArray dirs = dir->get_directories();
	dirs.sort();
	for (int i = 0; i < dirs.size(); i++) {
		const String name = dirs[i];
		if (workspace_util::is_skipped_dir(name) || dir->is_link(absolute.path_join(name))) {
			continue;
		}
		const String child = p_relative_dir.is_empty() ? name : p_relative_dir + "/" + name;
		_collect_files(child, p_include, p_exclude, r_files, r_seen, r_dirs, r_truncated);
		if (r_files.size() >= SYMBOL_MAX_FILES) {
			r_truncated = true;
			return;
		}
	}

	PackedStringArray files = dir->get_files();
	files.sort();
	for (int i = 0; i < files.size(); i++) {
		const String name = files[i];
		if (dir->is_link(absolute.path_join(name))) {
			continue;
		}
		const String child = p_relative_dir.is_empty() ? name : p_relative_dir + "/" + name;
		if (child.get_extension().to_lower() != "gd" || !workspace_util::is_selected(child, p_include, p_exclude)) {
			continue;
		}
		if (!r_seen.has(child)) {
			r_seen.insert(child);
			r_files.push_back(child);
		}
		if (r_files.size() >= SYMBOL_MAX_FILES) {
			r_truncated = true;
			return;
		}
	}
}

ToolResult CodeService::query(const ToolContext &p_ctx, const Vector<String> &p_paths,
		const Vector<String> &p_include, const Vector<String> &p_exclude, const String &p_query,
		const Vector<String> &p_kinds, int p_max_results, int p_cursor) {
	if (root.is_empty()) {
		return ToolResult::failure(err::NOT_FOUND, "project root is not available");
	}
	if (p_query.contains("\n") || p_query.contains("\r")) {
		return ToolResult::failure(err::INVALID_PARAMS, "query must be a single line");
	}
	if (p_max_results < 1 || p_max_results > 1000) {
		return ToolResult::failure(err::INVALID_PARAMS, "max_results must be between 1 and 1000");
	}
	if (p_cursor < 0) {
		return ToolResult::failure(err::INVALID_PARAMS, "cursor must be non-negative");
	}
	if (p_paths.size() > SYMBOL_MAX_PATHS) {
		Dictionary data;
		data["count"] = p_paths.size();
		data["max"] = SYMBOL_MAX_PATHS;
		return ToolResult::failure(err::TOO_LARGE, "too many paths in one symbol query", data);
	}

	HashSet<String> kinds;
	for (int i = 0; i < p_kinds.size(); i++) {
		if (!is_known_kind(p_kinds[i])) {
			Dictionary data;
			data["param"] = "kinds";
			data["index"] = i;
			data["kind"] = p_kinds[i];
			return ToolResult::failure(err::INVALID_PARAMS, "unknown symbol kind", data);
		}
		kinds.insert(p_kinds[i]);
	}

	Vector<String> files;
	HashSet<String> seen;
	int scanned_dirs = 0;
	bool scan_truncated = false;
	auto append_staged_gd = [&](const String &p_under) {
		if (p_ctx.host == nullptr || p_ctx.session_id.is_empty()) {
			return;
		}
		const String prefix = p_under.is_empty() ? String() : p_under.trim_suffix("/") + "/";
		const Array staged = p_ctx.host->list_staged_files(p_ctx.session_id);
		for (int i = 0; i < staged.size() && files.size() < SYMBOL_MAX_FILES; i++) {
			if (staged[i].get_type() != Variant::STRING) {
				continue;
			}
			const String logical = String(staged[i]);
			String staged_text;
			bool after_exists = false;
			if (!logical.begins_with("res://") ||
					!p_ctx.host->get_staged_text(p_ctx.session_id, logical, staged_text, after_exists) ||
					!after_exists) {
				continue;
			}
			const String relative = relative_from_logical(logical);
			if (!prefix.is_empty() && !relative.begins_with(prefix)) {
				continue;
			}
			if (relative.get_extension().to_lower() != "gd" || !workspace_util::is_selected(relative, p_include, p_exclude) ||
					seen.has(relative) || relative.begins_with(".godot/") || relative.contains("/.godot/") ||
					relative.begins_with(".git/") || relative.contains("/.git/")) {
				continue;
			}
			seen.insert(relative);
			files.push_back(relative);
		}
	};
	if (p_paths.is_empty()) {
		_collect_files(String(), p_include, p_exclude, files, seen, scanned_dirs, scan_truncated);
		append_staged_gd(String());
	} else {
		for (int i = 0; i < p_paths.size(); i++) {
			const String relative = relative_from_logical(p_paths[i]);
			const String absolute = relative.is_empty() ? root : root.path_join(relative);
			const String logical = "res://" + relative;
			bool staged_exists = false;
			String staged_text;
			const bool staged = p_ctx.host != nullptr && !p_ctx.session_id.is_empty() &&
					p_ctx.host->get_staged_text(p_ctx.session_id, logical, staged_text, staged_exists);
			if (workspace_util::dir_exists(absolute)) {
				_collect_files(relative, p_include, p_exclude, files, seen, scanned_dirs, scan_truncated);
				append_staged_gd(relative);
			} else if (staged && staged_exists) {
				if (relative.get_extension().to_lower() == "gd" && workspace_util::is_selected(relative, p_include, p_exclude) &&
						!seen.has(relative)) {
					seen.insert(relative);
					files.push_back(relative);
				}
			} else if (staged) {
				Dictionary data;
				data["path"] = p_paths[i];
				data["staged"] = true;
				return ToolResult::failure(err::NOT_FOUND,
						"symbol path is staged for deletion and has not been applied", data);
			} else if (workspace_util::file_exists(absolute)) {
				if (relative.get_extension().to_lower() == "gd" && workspace_util::is_selected(relative, p_include, p_exclude) &&
						!seen.has(relative)) {
					seen.insert(relative);
					files.push_back(relative);
				}
			} else {
				Dictionary data;
				data["path"] = p_paths[i];
				return ToolResult::failure(err::NOT_FOUND, "symbol path was not found", data);
			}
		}
	}
	files.sort();

	Vector<CodeSymbol> matched;
	Array staged_paths;
	HashSet<String> staged_symbol_files;
	int scanned_files = 0;
	int parsed_files = 0;
	int cached_files = 0;
	int parse_errors = 0;
	int skipped_large = 0;
	int skipped_decode = 0;
	int skipped_missing = 0;
	auto collect_matches = [&](const Vector<CodeSymbol> &p_symbols) {
		for (int j = 0; j < p_symbols.size(); j++) {
			const CodeSymbol &symbol = p_symbols[j];
			if (!kinds.is_empty() && !kinds.has(symbol.kind)) {
				continue;
			}
			if (!p_query.is_empty() && symbol.name.findn(p_query) < 0) {
				continue;
			}
			matched.push_back(symbol);
		}
	};

	for (int i = 0; i < files.size(); i++) {
		if (p_ctx.is_cancelled()) {
			Dictionary data = base_result(scanned_files, parsed_files, cached_files, parse_errors,
					skipped_large, skipped_decode, skipped_missing, scan_truncated);
			return ToolResult::failure(err::CANCELLED, "symbol query was cancelled", data);
		}
		if (p_ctx.is_past_deadline()) {
			Dictionary data = base_result(scanned_files, parsed_files, cached_files, parse_errors,
					skipped_large, skipped_decode, skipped_missing, scan_truncated);
			return ToolResult::failure(err::TIMEOUT, "symbol query exceeded its deadline", data);
		}

		const String relative = files[i];
		const String logical = "res://" + relative;
		const String absolute = root.path_join(relative);
		bool staged_exists = false;
		String staged_text;
		bool staged_bom = false;
		if (p_ctx.host != nullptr && !p_ctx.session_id.is_empty() &&
				p_ctx.host->get_staged_text(p_ctx.session_id, logical, staged_text, staged_exists, &staged_bom)) {
			if (!staged_exists) {
				cache.erase(logical);
				skipped_missing++;
				continue;
			}
			scanned_files++;
			TextFile text;
			text.text = staged_text;
			text.bom = staged_bom;
			Vector<CodeSymbol> staged_symbols;
			if (!parse_symbols(text, logical, staged_symbols)) {
				parse_errors++;
				continue;
			}
			parsed_files++;
			staged_paths.push_back(logical);
			staged_symbol_files.insert(logical);
			collect_matches(staged_symbols);
			continue;
		}
		Ref<FileAccess> file = FileAccess::open(absolute, FileAccess::READ);
		if (file.is_null()) {
			cache.erase(logical);
			skipped_missing++;
			continue;
		}
		const uint64_t mtime = FileAccess::get_modified_time(absolute);
		const int64_t size = (int64_t)file->get_length();
		file.unref();
		scanned_files++;

		FileEntry &entry = cache[logical];
		if (mtime != 0 && entry.attempted && entry.mtime == mtime && entry.size == size) {
			cached_files++;
			if (entry.skip_code == "parse_failed") {
				parse_errors++;
			} else if (entry.skip_code == "too_large") {
				skipped_large++;
			} else if (entry.skip_code == "decode_failed") {
				skipped_decode++;
			}
		} else {
			entry = FileEntry();
			entry.attempted = true;
			entry.mtime = mtime;
			entry.size = size;

			TextFile text;
			String code;
			String message;
			if (!read_text_file(absolute, SYMBOL_MAX_FILE_BYTES, text, code, message)) {
				if (code == err::TOO_LARGE) {
					entry.skip_code = "too_large";
					skipped_large++;
				} else {
					entry.skip_code = "decode_failed";
					skipped_decode++;
				}
			} else {
				Vector<CodeSymbol> symbols;
				if (!parse_symbols(text, logical, symbols)) {
					entry.skip_code = "parse_failed";
					parse_errors++;
				} else {
					entry.parse_ok = true;
					entry.symbols = symbols;
					parsed_files++;
				}
			}
		}

		if (!entry.parse_ok) {
			continue;
		}
		collect_matches(entry.symbols);
	}

	const int start = MIN(p_cursor, matched.size());
	const int end = MIN(start + p_max_results, matched.size());
	const bool truncated = end < matched.size();

	Array symbols;
	for (int i = start; i < end; i++) {
		Dictionary item;
		item["path"] = matched[i].path;
		item["name"] = matched[i].name;
		item["kind"] = matched[i].kind;
		item["container"] = matched[i].container;
		item["line"] = matched[i].line;
		item["column"] = matched[i].column;
		item["end_line"] = matched[i].end_line;
		item["preview"] = matched[i].preview;
		if (staged_symbol_files.has(matched[i].path)) {
			item["staged"] = true;
		}
		symbols.push_back(item);
	}

	Dictionary data = base_result(scanned_files, parsed_files, cached_files, parse_errors,
			skipped_large, skipped_decode, skipped_missing, scan_truncated);
	data["symbols"] = symbols;
	data["count"] = symbols.size();
	data["matched"] = matched.size();
	data["truncated"] = truncated;
	data["next_cursor"] = truncated ? end : -1;
	data["scanned_dirs"] = scanned_dirs;
	if (!staged_paths.is_empty()) {
		data["staged_paths"] = staged_paths;
	}
	return ToolResult::success(data);
}

ToolResult CodeService::intel(const ToolContext &p_ctx, const String &p_action, const String &p_path,
		int p_line, int p_column, int p_max_results, const String &p_scope) {
	if (p_action != "hover" && p_action != "definition" && p_action != "references" &&
			p_action != "completion") {
		return ToolResult::failure(err::INVALID_PARAMS, "unknown semantic action");
	}
	if (p_max_results < 1 || p_max_results > 500) {
		return ToolResult::failure(err::INVALID_PARAMS, "max_results must be between 1 and 500");
	}
	if (p_scope != "file" && p_scope != "project") {
		return ToolResult::failure(err::INVALID_PARAMS, "scope must be file or project");
	}
	if (p_path.is_empty()) {
		return ToolResult::failure(err::INVALID_PARAMS, "path is required for semantic navigation");
	}

	const PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(p_path);
	if (!resolved.ok) {
		return ToolResult::failure(resolved.error_code, resolved.error_message);
	}
	if (!resolved.logical.begins_with("res://") ||
			resolved.logical.get_extension().to_lower() != "gd") {
		return ToolResult::failure(err::INVALID_PARAMS, "semantic navigation only supports project .gd files");
	}
	const String logical = resolved.logical;
	const String relative = relative_from_logical(logical);

	TextFile target;
	bool target_staged = false;
	String read_code;
	String read_message;
	if (!read_project_source(p_ctx, logical, target, target_staged, read_code, read_message)) {
		return ToolResult::failure(read_code, read_message);
	}
	const PackedStringArray lines = target.text.split("\n");
	if (p_line < 1 || p_line > lines.size()) {
		return ToolResult::failure(err::INVALID_PARAMS, "line is outside the file");
	}
	const String source_line = lines[p_line - 1];
	if (p_column < 1 || p_column > source_line.length() + 1) {
		return ToolResult::failure(err::INVALID_PARAMS, "column is outside the line");
	}
	const Vector<String> masked = mask_code_lines(lines);

	Vector<IntelSymbol> local_symbols;
	if (!collect_intel_symbols(p_ctx, *this, Vector<String>{ logical }, local_symbols,
				read_code, read_message)) {
		return ToolResult::failure(read_code, read_message);
	}

	Dictionary result;
	result["action"] = p_action;
	result["path"] = logical;
	result["line"] = p_line;
	result["column"] = p_column;
	result["staged"] = target_staged;

	if (p_action == "completion") {
		const String code_line = masked[p_line - 1];
		const int cursor = p_column - 1;
		int probe = cursor - 1;
		while (probe >= 0 && (code_line[probe] == ' ' || code_line[probe] == '\t')) {
			probe--;
		}
		String qualifier;
		String prefix;
		bool member_completion = false;
		if (probe >= 0 && code_line[probe] == '.') {
			member_completion = true;
			int i = probe - 1;
			while (i >= 0 && (code_line[i] == ' ' || code_line[i] == '\t')) {
				i--;
			}
			const int end = i + 1;
			while (i >= 0 && is_ident_char(code_line[i])) {
				i--;
			}
			qualifier = code_line.substr(i + 1, end - i - 1);
		} else {
			int end = cursor;
			while (end > 0 && is_ident_char(code_line[end - 1])) {
				end--;
			}
			prefix = code_line.substr(end, cursor - end);
		}

		Vector<IntelSymbol> all_symbols;
		if (!collect_intel_symbols(p_ctx, *this, Vector<String>(), all_symbols,
					read_code, read_message)) {
			return ToolResult::failure(read_code, read_message);
		}
		HashMap<String, String> autoloads = load_autoloads(p_ctx);
		Array candidates;
		HashSet<String> seen;

		auto add_candidate = [&](const String &p_name, const String &p_kind, const String &p_source,
									 const String &p_detail, const String &p_path_value) {
			if (p_name.is_empty() || !p_name.begins_with(prefix) || seen.has(p_name)) {
				return;
			}
			seen.insert(p_name);
			Dictionary item;
			item["name"] = p_name;
			item["kind"] = p_kind;
			item["source"] = p_source;
			item["detail"] = p_detail;
			if (!p_path_value.is_empty()) {
				item["path"] = p_path_value;
			}
			candidates.push_back(item);
		};

		auto add_symbols = [&](const Vector<IntelSymbol> &p_symbols, const String &p_source) {
			for (int i = 0; i < p_symbols.size(); i++) {
				if (p_symbols[i].name == "script") {
					continue;
				}
				add_candidate(p_symbols[i].name, p_symbols[i].kind, p_source,
						p_symbols[i].preview, p_symbols[i].path);
			}
		};

		String receiver_path;
		if (member_completion) {
			if (qualifier == "self" || qualifier.is_empty()) {
				add_symbols(local_symbols, "self");
			} else {
				for (int i = 0; i < local_symbols.size(); i++) {
					if (local_symbols[i].name == qualifier &&
							(local_symbols[i].kind == "variable" || local_symbols[i].kind == "constant")) {
						const String type = infer_symbol_type(local_symbols[i]);
						if (!type.is_empty()) {
							receiver_path = class_path_for(type, all_symbols);
						}
						break;
					}
				}
				if (receiver_path.is_empty()) {
					receiver_path = class_path_for(qualifier, all_symbols);
				}
				if (!receiver_path.is_empty()) {
					for (int i = 0; i < all_symbols.size(); i++) {
						if (all_symbols[i].path == receiver_path &&
								all_symbols[i].kind != "script") {
							add_candidate(all_symbols[i].name, all_symbols[i].kind, "member",
									all_symbols[i].preview, all_symbols[i].path);
						}
					}
				} else if (ClassDB::class_exists(qualifier)) {
					const Array native = native_members(qualifier, prefix, p_max_results);
					for (int i = 0; i < native.size() && candidates.size() < p_max_results; i++) {
						candidates.push_back(native[i]);
					}
				}
			}
		} else {
			add_symbols(local_symbols, "file");
			for (int i = 0; i < all_symbols.size(); i++) {
				if (all_symbols[i].kind == "class" && all_symbols[i].container.is_empty()) {
					add_candidate(all_symbols[i].name, "class", "global", all_symbols[i].preview,
							all_symbols[i].path);
				}
			}
			for (const KeyValue<String, String> &entry : autoloads) {
				add_candidate(entry.key, "autoload", "project", entry.value, entry.value);
			}
			LocalVector<StringName> classes;
			ClassDB::get_class_list(classes);
			for (int i = 0; i < int(classes.size()) && candidates.size() < p_max_results; i++) {
				add_candidate(String(classes[i]), "native_class", "native", "native Godot class", String());
			}
			static const char *const keywords[] = {
				"and", "as", "assert", "await", "break", "class", "class_name", "const",
				"continue", "elif", "else", "enum", "extends", "false", "for", "func", "if",
				"in", "is", "match", "not", "null", "or", "pass", "return", "self", "signal",
				"static", "super", "true", "var", "void", "while",
				nullptr
			};
			for (int i = 0; keywords[i] != nullptr && candidates.size() < p_max_results; i++) {
				add_candidate(keywords[i], "keyword", "language", String(), String());
			}
		}

		if (candidates.size() > p_max_results) {
			candidates.resize(p_max_results);
		}
		result["member_completion"] = member_completion;
		result["qualifier"] = qualifier;
		result["prefix"] = prefix;
		result["candidates"] = candidates;
		result["count"] = candidates.size();
		return ToolResult::success(result);
	}

	const IntelToken token = token_at(masked, lines, p_line, p_column);
	if (token.text.is_empty()) {
		result["token"] = String();
		result["definitions"] = Array();
		result["count"] = 0;
		return ToolResult::success(result);
	}
	const String qualifier = qualifier_before(masked[p_line - 1], token.start);
	result["token"] = token.text;
	result["qualifier"] = qualifier;

	Vector<IntelSymbol> all_symbols;
	if (!collect_intel_symbols(p_ctx, *this, Vector<String>(), all_symbols,
				read_code, read_message)) {
		return ToolResult::failure(read_code, read_message);
	}

	if (p_action == "references") {
		HashMap<String, String> autoloads;
		Vector<String> files;
		if (p_scope == "file") {
			files.push_back(relative);
		} else {
			const String project_root = p_ctx.host->get_path_sandbox().project_root_path();
			collect_gd_files(project_root, String(), files);
		}
		Array references;
		bool truncated = false;
		for (int i = 0; i < files.size() && !truncated; i++) {
			const String file_relative = files[i];
			const String file_logical = "res://" + file_relative;
			TextFile file_text;
			bool file_staged = false;
			String file_code;
			String file_message;
			if (!read_project_source(p_ctx, file_logical, file_text, file_staged, file_code, file_message)) {
				continue;
			}
			const PackedStringArray file_lines = file_text.text.split("\n");
			const Vector<String> file_masked = mask_code_lines(file_lines);
			for (int line_index = 0; line_index < file_masked.size() && !truncated; line_index++) {
				const String &code = file_masked[line_index];
				int pos = 0;
				while (pos < code.length()) {
					if (!is_ident_start(code[pos])) {
						pos++;
						continue;
					}
					const int start = pos;
					pos++;
					while (pos < code.length() && is_ident_char(code[pos])) {
						pos++;
					}
					if (code.substr(start, pos - start) != token.text) {
						continue;
					}
					bool declaration = false;
					for (int s = 0; s < all_symbols.size(); s++) {
						if (all_symbols[s].path == file_logical &&
								all_symbols[s].line == line_index + 1 &&
								all_symbols[s].name == token.text) {
							declaration = true;
							break;
						}
					}
					Dictionary item;
					item["path"] = file_logical;
					item["line"] = line_index + 1;
					item["column"] = start + 1;
					item["end_column"] = pos;
					item["preview"] = line_preview_at(file_lines, line_index + 1);
					item["declaration"] = declaration;
					item["staged"] = file_staged;
					references.push_back(item);
					if (references.size() >= p_max_results) {
						truncated = true;
						break;
					}
				}
			}
		}
		result["references"] = references;
		result["count"] = references.size();
		result["truncated"] = truncated;
		result["scope"] = p_scope;
		return ToolResult::success(result);
	}

	bool builtin = false;
	HashMap<String, String> autoloads = load_autoloads(p_ctx);
	const Vector<IntelSymbol> definitions = resolve_definitions(token.text, qualifier, logical,
			local_symbols, all_symbols, autoloads, builtin);
	const Array definition_array = symbols_to_array(definitions);
	result["definitions"] = definition_array;
	result["count"] = definitions.size();
	result["builtin"] = builtin;
	if (p_action == "hover") {
		if (!definitions.is_empty()) {
			result["kind"] = definitions[0].kind;
			result["preview"] = definitions[0].preview;
			result["container"] = definitions[0].container;
		} else if (builtin) {
			result["kind"] = "native_class";
			result["preview"] = token.text + " (native Godot class)";
		} else {
			result["kind"] = String();
			result["preview"] = line_preview_at(lines, p_line);
		}
	}
	return ToolResult::success(result);
}

ToolResult tool_workspace_symbols(ToolContext &p_ctx) {
	const ArgsView args(p_ctx.args);
	const String action = args.str("action", "query");
	if (action != "query") {
		const String path = args.str("path");
		const int line = args.integer("line", 1);
		const int column = args.integer("column", 1);
		const int max_results = args.integer("max_results", 100);
		const String scope = args.str("scope", "project");
		return p_ctx.host->get_code_service().intel(p_ctx, action, path, line, column,
				max_results, scope);
	}

	Vector<String> paths;
	const Array paths_arg = args.array("paths");
	for (int i = 0; i < paths_arg.size(); i++) {
		if (paths_arg[i].get_type() != Variant::STRING) {
			Dictionary data;
			data["param"] = "paths";
			data["index"] = i;
			return ToolResult::failure(err::INVALID_PARAMS, "paths must contain strings only", data);
		}
		const String given = paths_arg[i];
		const PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(given);
		if (!resolved.ok) {
			return ToolResult::failure(resolved.error_code, resolved.error_message);
		}
		if (resolved.logical.begins_with("user://")) {
			return ToolResult::failure(err::PATH_DENIED, "workspace.symbols only supports project files");
		}
		paths.push_back(resolved.logical);
	}

	Vector<String> include;
	const Array include_arg = p_ctx.args.has("include") ? Array(p_ctx.args["include"]) : Array();
	for (int i = 0; i < include_arg.size(); i++) {
		include.push_back(String(include_arg[i]));
	}
	Vector<String> exclude;
	const Array exclude_arg = p_ctx.args.has("exclude") ? Array(p_ctx.args["exclude"]) : Array();
	for (int i = 0; i < exclude_arg.size(); i++) {
		exclude.push_back(String(exclude_arg[i]));
	}
	Vector<String> kinds;
	const Array kinds_arg = p_ctx.args.has("kinds") ? Array(p_ctx.args["kinds"]) : Array();
	for (int i = 0; i < kinds_arg.size(); i++) {
		kinds.push_back(String(kinds_arg[i]));
	}

	const String query = args.str("query");
	const int max_results = args.integer("max_results", 200);
	const int cursor = args.integer("cursor", 0);
	return p_ctx.host->get_code_service().query(p_ctx, paths, include, exclude, query, kinds,
			max_results, cursor);
}

} // namespace agent
