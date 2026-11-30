#include "workspace/code_service.h"

#include "agent_host.h"
#include "core/errors.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/path_sandbox.h"
#include "modules/gdscript/gdscript_parser.h"
#include "workspace/text.h"
#include "workspace/workspace_util.h"

namespace agent {

namespace {

constexpr int64_t SYMBOL_MAX_FILE_BYTES = 1024 * 1024;
constexpr int SYMBOL_MAX_FILES = 2000;
constexpr int SYMBOL_MAX_PATHS = 256;
constexpr int SYMBOL_PREVIEW_CHARS = 240;

bool is_skipped_dir(const String &p_name) {
	return p_name == ".git" || p_name == ".godot" || p_name == "dist" ||
			p_name == "node_modules" || p_name == "__pycache__" || p_name == ".venv";
}

bool matches_pattern(const Vector<String> &p_patterns, const String &p_relative) {
	for (int i = 0; i < p_patterns.size(); i++) {
		String pattern = p_patterns[i];
		if (pattern.begins_with("**/")) {
			pattern = pattern.substr(3);
		}
		if (p_relative.match(pattern) || p_relative.get_file().match(pattern)) {
			return true;
		}
	}
	return false;
}

bool is_selected(const String &p_relative, const Vector<String> &p_include, const Vector<String> &p_exclude) {
	if (!p_include.is_empty() && !matches_pattern(p_include, p_relative)) {
		return false;
	}
	if (!p_exclude.is_empty() && matches_pattern(p_exclude, p_relative)) {
		return false;
	}
	return true;
}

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
		if (is_skipped_dir(name) || dir->is_link(absolute.path_join(name))) {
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
		if (child.get_extension().to_lower() != "gd" || !is_selected(child, p_include, p_exclude)) {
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
	if (p_paths.is_empty()) {
		_collect_files(String(), p_include, p_exclude, files, seen, scanned_dirs, scan_truncated);
	} else {
		for (int i = 0; i < p_paths.size(); i++) {
			const String relative = relative_from_logical(p_paths[i]);
			const String absolute = relative.is_empty() ? root : root.path_join(relative);
			if (workspace_util::dir_exists(absolute)) {
				_collect_files(relative, p_include, p_exclude, files, seen, scanned_dirs, scan_truncated);
			} else if (workspace_util::file_exists(absolute)) {
				if (relative.get_extension().to_lower() == "gd" && is_selected(relative, p_include, p_exclude) &&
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
	int scanned_files = 0;
	int parsed_files = 0;
	int cached_files = 0;
	int parse_errors = 0;
	int skipped_large = 0;
	int skipped_decode = 0;
	int skipped_missing = 0;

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
		for (int j = 0; j < entry.symbols.size(); j++) {
			const CodeSymbol &symbol = entry.symbols[j];
			if (!kinds.is_empty() && !kinds.has(symbol.kind)) {
				continue;
			}
			if (!p_query.is_empty() && symbol.name.findn(p_query) < 0) {
				continue;
			}
			matched.push_back(symbol);
		}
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
	return ToolResult::success(data);
}

ToolResult tool_workspace_symbols(ToolContext &p_ctx) {
	Vector<String> paths;
	const Array paths_arg = p_ctx.args.has("paths") ? Array(p_ctx.args["paths"]) : Array();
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

	const String query = String(p_ctx.args.get("query", ""));
	const int max_results = int(p_ctx.args.get("max_results", 200));
	const int cursor = int(p_ctx.args.get("cursor", 0));
	return p_ctx.host->get_code_service().query(p_ctx, paths, include, exclude, query, kinds,
			max_results, cursor);
}

} // namespace agent
