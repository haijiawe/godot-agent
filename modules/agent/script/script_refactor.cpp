#include "script/script_tools.h"

#include "agent_host.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "workspace/editor_file_sync.h"

namespace agent {

namespace {

constexpr int REFACTOR_MAX_FILES = 4000;
constexpr int REFACTOR_MAX_HITS = 2000;
constexpr int REFACTOR_MAX_DEPTH = 32;
constexpr int64_t REFACTOR_MAX_FILE_BYTES = 16 * 1024 * 1024;

ToolResult refactor_failure(const String &p_code, const String &p_message, const Dictionary &p_data = Dictionary()) {
	return ToolResult::failure(p_code, p_message, p_data);
}

bool identifier_start(char32_t p_char) {
	return p_char == '_' || (p_char >= 'a' && p_char <= 'z') || (p_char >= 'A' && p_char <= 'Z');
}

bool identifier_char(char32_t p_char) {
	return identifier_start(p_char) || (p_char >= '0' && p_char <= '9');
}

bool valid_identifier(const String &p_text) {
	if (p_text.is_empty()) {
		return false;
	}
	if (!identifier_start(p_text[0])) {
		return false;
	}
	for (int i = 1; i < p_text.length(); i++) {
		if (!identifier_char(p_text[i])) {
			return false;
		}
	}
	return true;
}
struct Hit {
	String path;
	String logical;
	int line = 1;
	int column = 1;
	int count = 1;
};

String relative_to_root(const String &p_root, const String &p_absolute) {
	String path = p_absolute.replace("\\", "/");
	const String root = p_root.replace("\\", "/");
	if (path.begins_with(root)) {
		path = path.substr(root.length());
	}
	if (path.begins_with("/")) {
		path = path.substr(1);
	}
	return path;
}

void collect_gd_files(const String &p_directory, const String &p_root, Vector<String> &r_out, int p_depth = 0) {
	if (p_depth > REFACTOR_MAX_DEPTH || r_out.size() >= REFACTOR_MAX_FILES) {
		return;
	}
	Ref<DirAccess> dir = DirAccess::open(p_directory);
	if (dir.is_null()) {
		return;
	}
	dir->list_dir_begin();
	String name = dir->get_next();
	while (!name.is_empty() && r_out.size() < REFACTOR_MAX_FILES) {
		if (name.begins_with(".") || name == "node_modules" || name == "dist" || name == "__pycache__") {
			name = dir->get_next();
			continue;
		}
		const String child = p_directory.path_join(name);
		if (dir->current_is_dir()) {
			collect_gd_files(child, p_root, r_out, p_depth + 1);
		} else if (name.get_extension().to_lower() == "gd") {
			r_out.push_back(child);
		}
		name = dir->get_next();
	}
	dir->list_dir_end();
}

bool skip_string(const String &p_text, int &r_index) {
	const int length = p_text.length();
	if (r_index >= length) {
		return false;
	}
	const char32_t quote = p_text[r_index];
	bool triple = false;
	if (r_index + 2 < length && p_text[r_index + 1] == quote && p_text[r_index + 2] == quote) {
		triple = true;
		r_index += 3;
	} else {
		r_index++;
	}
	while (r_index < length) {
		if (p_text[r_index] == '\\') {
			r_index += 2;
			continue;
		}
		if (triple) {
			if (r_index + 2 < length && p_text[r_index] == quote && p_text[r_index + 1] == quote && p_text[r_index + 2] == quote) {
				r_index += 3;
				return true;
			}
		} else if (p_text[r_index] == quote) {
			r_index++;
			return true;
		}
		r_index++;
	}
	return true;
}

bool is_identifier_boundary(const String &p_text, int p_index, int p_length, const String &p_symbol) {
	if (p_index < 0 || p_index + p_length > p_text.length()) {
		return false;
	}
	if (p_text.substr(p_index, p_length) != p_symbol) {
		return false;
	}
	if (p_index > 0 && identifier_char(p_text[p_index - 1])) {
		return false;
	}
	if (p_index + p_length < p_text.length() && identifier_char(p_text[p_index + p_length])) {
		return false;
	}
	return true;
}
struct FileEdit {
	String absolute;
	String logical;
	String before;
	String after;
	Array hits;
};

bool find_symbol(const String &p_text, const String &p_symbol, const String &p_logical, Array &r_hits, int &r_count) {
	const int length = p_text.length();
	int line = 1;
	int column = 1;
	bool line_comment = false;
	int i = 0;
	while (i < length) {
		const char32_t c = p_text[i];
		if (c == '\n') {
			line++;
			column = 1;
			line_comment = false;
			i++;
			continue;
		}
		if (line_comment) {
			column++;
			i++;
			continue;
		}
		if (c == '#') {
			line_comment = true;
			column++;
			i++;
			continue;
		}
		if (c == '"' || c == '\'') {
			const int start_line = line;
			const int start_column = column;
			int next = i;
			skip_string(p_text, next);
			for (int j = i; j < next && j < length; j++) {
				if (p_text[j] == '\n') {
					line++;
					column = 1;
				} else {
					column++;
				}
			}
			if (line == start_line) {
				column = start_column + (next - i);
			}
			i = next;
			continue;
		}
		if (is_identifier_boundary(p_text, i, p_symbol.length(), p_symbol)) {
			Dictionary hit;
			hit["line"] = line;
			hit["column"] = column;
			r_hits.push_back(hit);
			r_count++;
			if (r_hits.size() >= REFACTOR_MAX_HITS) {
				return true;
			}
			i += p_symbol.length();
			column += p_symbol.length();
			continue;
		}
		column++;
		i++;
	}
	return true;
}

String replace_symbol(const String &p_text, const String &p_old, const String &p_new, int &r_replaced) {
	String out;
	out.reserve(p_text.length());
	const int length = p_text.length();
	int line = 1;
	int i = 0;
	bool line_comment = false;
	while (i < length) {
		const char32_t c = p_text[i];
		if (c == '\n') {
			line_comment = false;
			out += "\n";
			i++;
			continue;
		}
		if (line_comment) {
			out += p_text[i];
			i++;
			continue;
		}
		if (c == '#') {
			line_comment = true;
			out += p_text[i];
			i++;
			continue;
		}
		if (c == '"' || c == '\'') {
			const int start = i;
			skip_string(p_text, i);
			out += p_text.substr(start, i - start);
			continue;
		}
		if (is_identifier_boundary(p_text, i, p_old.length(), p_old)) {
			out += p_new;
			r_replaced++;
			i += p_old.length();
			continue;
		}
		out += p_text[i];
		i++;
	}
	return out;
}

enum class RefactorReadStatus {
	Ok,
	TooLarge,
	ReadFailed,
};

RefactorReadStatus read_refactor_script_source(const String &p_logical, const String &p_absolute, String &r_text) {
	String editor_text;
	bool editor_unsaved = false;
	if (read_open_script_text(p_logical, editor_text, editor_unsaved)) {
		if (editor_text.to_utf8_buffer().size() > REFACTOR_MAX_FILE_BYTES) {
			return RefactorReadStatus::TooLarge;
		}
		r_text = editor_text;
		return RefactorReadStatus::Ok;
	}
	const int64_t size = FileAccess::get_size(p_absolute);
	if (size < 0 || size > REFACTOR_MAX_FILE_BYTES) {
		return RefactorReadStatus::TooLarge;
	}
	r_text = FileAccess::get_file_as_string(p_absolute);
	if (r_text.is_empty() && size > 0) {
		return RefactorReadStatus::ReadFailed;
	}
	return RefactorReadStatus::Ok;
}

bool write_text_file(const String &p_logical, const String &p_absolute, const String &p_text, String &r_code, String &r_message) {
	bool via_editor = false;
	return write_script_text_file(p_logical, p_absolute, p_text, false, via_editor, r_code, r_message);
}

void scan_triple_quote_state(const String &p_line, char32_t &r_state) {
	for (int i = 0; i < p_line.length();) {
		if (r_state == 0) {
			if (p_line[i] == '#') {
				break;
			}
			if (i + 2 < p_line.length() && (p_line[i] == '"' || p_line[i] == '\'') &&
					p_line[i + 1] == p_line[i] && p_line[i + 2] == p_line[i]) {
				r_state = p_line[i];
				i += 3;
				continue;
			}
		} else if (i + 2 < p_line.length() && p_line[i] == r_state &&
				p_line[i + 1] == r_state && p_line[i + 2] == r_state) {
			r_state = 0;
			i += 3;
			continue;
		}
		i++;
	}
}

String normalize_gd_whitespace(const String &p_text, int &r_trailing, int &r_blank) {
	const String text = p_text.replace("\r\n", "\n").replace("\r", "\n");
	const Vector<String> lines = text.split("\n");
	String out;
	char32_t triple_state = 0;
	int blank_run = 0;
	for (int i = 0; i < lines.size(); i++) {
		const String line = lines[i];
		const bool preserve = triple_state != 0 || line.contains("\"\"\"") || line.contains("'''");
		scan_triple_quote_state(line, triple_state);
		if (preserve) {
			out += line;
			if (i + 1 < lines.size()) {
				out += "\n";
			}
			blank_run = 0;
			continue;
		}
		const String trimmed = line.strip_edges(false, true);
		if (trimmed.length() != line.length()) {
			r_trailing++;
		}
		if (trimmed.strip_edges().is_empty()) {
			blank_run++;
			if (blank_run > 2) {
				r_blank++;
				continue;
			}
		} else {
			blank_run = 0;
		}
		out += trimmed;
		if (i + 1 < lines.size()) {
			out += "\n";
		}
	}
	while (out.ends_with("\n\n")) {
		out = out.substr(0, out.length() - 1);
	}
	if (!out.is_empty() && !out.ends_with("\n")) {
		out += "\n";
	}
	return out;
}
} // namespace

ToolResult tool_script_rename_symbol(ToolContext &p_ctx) {
	const String old_name = p_ctx.args.get("old", "");
	const String new_name = p_ctx.args.get("new", "");
	if (!valid_identifier(old_name) || !valid_identifier(new_name)) {
		return refactor_failure("invalid_params", "old and new must be valid GDScript identifiers");
	}
	const String language = p_ctx.args.get("language", "gdscript");
	if (language != "gdscript" && language != "gd") {
		return refactor_failure("unsupported", "only GDScript rename is supported in this build");
	}
	const String root = p_ctx.host->project_root_path();
	Vector<String> files;
	Array excluded;
	if (p_ctx.args.has("exclude") && p_ctx.args["exclude"].get_type() == Variant::ARRAY) {
		excluded = p_ctx.args["exclude"];
	}
	if (p_ctx.args.has("paths") && p_ctx.args["paths"].get_type() == Variant::ARRAY) {
		const Array paths = p_ctx.args["paths"];
		for (int i = 0; i < paths.size(); i++) {
			const String given = String(paths[i]);
			const PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(given);
			if (!resolved.ok) {
				Dictionary data;
				data["path"] = given;
				data["reason"] = resolved.error_code;
				return refactor_failure("path_denied", "rename path is outside the project", data);
			}
			if (DirAccess::dir_exists_absolute(resolved.absolute)) {
				collect_gd_files(resolved.absolute, root, files);
			} else if (resolved.absolute.get_extension().to_lower() == "gd") {
				files.push_back(resolved.absolute);
			}
		}
	} else {
		collect_gd_files(root, root, files);
	}
	Vector<FileEdit> edits;
	int total = 0;
	for (int i = 0; i < files.size(); i++) {
		const String absolute = files[i].replace("\\", "/");
		const String logical = "res://" + relative_to_root(root, absolute);
		bool skip = false;
		for (int j = 0; j < excluded.size(); j++) {
			if (logical.contains(String(excluded[j])) || absolute.contains(String(excluded[j]))) {
				skip = true;
				break;
			}
		}
		if (skip) {
			continue;
		}
		String text;
		if (read_refactor_script_source(logical, absolute, text) != RefactorReadStatus::Ok) {
			continue;
		}
		Array hits;
		int count = 0;
		find_symbol(text, old_name, logical, hits, count);
		if (count == 0) {
			continue;
		}
		FileEdit edit;
		edit.absolute = absolute;
		edit.logical = logical;
		edit.before = text;
		edit.hits = hits;
		int replaced = 0;
		edit.after = replace_symbol(text, old_name, new_name, replaced);
		edits.push_back(edit);
		total += count;
		if (total >= REFACTOR_MAX_HITS) {
			break;
		}
	}
	Array files_report;
	for (int i = 0; i < edits.size(); i++) {
		Dictionary item;
		item["path"] = edits[i].logical;
		item["hits"] = edits[i].hits;
		item["count"] = edits[i].hits.size();
		files_report.push_back(item);
	}
	Dictionary data;
	data["old"] = old_name;
	data["new"] = new_name;
	data["files"] = files_report;
	data["file_count"] = edits.size();
	data["occurrences"] = total;
	data["truncated"] = total >= REFACTOR_MAX_HITS;
	if (p_ctx.dry_run) {
		data["dry_run"] = true;
		return ToolResult::success(data);
	}
	if (!p_ctx.confirmed) {
		data["action"] = "script.rename_symbol";
		return refactor_failure("confirmation_required", "renaming a script symbol requires confirmation", data);
	}
	Vector<FileEdit> written;
	for (int i = 0; i < edits.size(); i++) {
		String code;
		String message;
		if (!write_text_file(edits[i].logical, edits[i].absolute, edits[i].after, code, message)) {
			for (int j = written.size() - 1; j >= 0; j--) {
				String ignored_code;
				String ignored_message;
				write_text_file(written[j].logical, written[j].absolute, written[j].before, ignored_code, ignored_message);
			}
			Dictionary fail;
			fail["path"] = edits[i].logical;
			fail["reason"] = message;
			return refactor_failure("write_failed", "symbol rename failed and was rolled back", fail);
		}
		written.push_back(edits[i]);
	}
	data["renamed"] = true;
	data["written_files"] = written.size();
	return ToolResult::success(data);
}

ToolResult tool_script_format(ToolContext &p_ctx) {
	const String mode = p_ctx.args.has("mode") ? String(p_ctx.args["mode"]).strip_edges().to_lower() : String("whitespace");
	if (mode != "whitespace") {
		return refactor_failure("unsupported", "only whitespace formatting is supported in this build");
	}
	if (!p_ctx.args.has("paths") || p_ctx.args["paths"].get_type() != Variant::ARRAY) {
		return refactor_failure("invalid_params", "script.format needs a paths array");
	}
	const Array paths = p_ctx.args["paths"];
	if (paths.is_empty()) {
		return refactor_failure("invalid_params", "script.format needs at least one path");
	}
	const String root = p_ctx.host->project_root_path();
	Vector<FileEdit> edits;
	Array report;
	int trailing = 0;
	int collapsed = 0;
	for (int i = 0; i < paths.size(); i++) {
		const String given = String(paths[i]);
		const PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(given);
		if (!resolved.ok) {
			Dictionary data;
			data["path"] = given;
			data["reason"] = resolved.error_code;
			return refactor_failure("path_denied", "format path is outside the project", data);
		}
		if (resolved.absolute.get_extension().to_lower() != "gd") {
			Dictionary data;
			data["path"] = given;
			return refactor_failure("unsupported", "script.format only supports .gd files", data);
		}
		if (!FileAccess::exists(resolved.absolute)) {
			Dictionary data;
			data["path"] = given;
			return refactor_failure("not_found", "script file does not exist", data);
		}
		const String logical = "res://" + relative_to_root(root, resolved.absolute);
		String before;
		const RefactorReadStatus read_status = read_refactor_script_source(logical, resolved.absolute, before);
		if (read_status == RefactorReadStatus::TooLarge) {
			Dictionary data;
			data["path"] = given;
			data["max_bytes"] = REFACTOR_MAX_FILE_BYTES;
			return refactor_failure("too_large", "script file is too large to format", data);
		}
		if (read_status == RefactorReadStatus::ReadFailed) {
			Dictionary data;
			data["path"] = given;
			return refactor_failure("read_failed", "cannot read script file", data);
		}
		int file_trailing = 0;
		int file_blank = 0;
		const String after = normalize_gd_whitespace(before, file_trailing, file_blank);
		FileEdit edit;
		edit.absolute = resolved.absolute;
		edit.logical = logical;
		edit.before = before;
		edit.after = after;
		Dictionary item;
		item["path"] = edit.logical;
		item["changed"] = after != before;
		item["trailing_whitespace_removed"] = file_trailing;
		item["blank_lines_collapsed"] = file_blank;
		if (after != before) {
			item["preview"] = after.substr(0, MIN(4000, after.length()));
			edits.push_back(edit);
			trailing += file_trailing;
			collapsed += file_blank;
		}
		report.push_back(item);
	}
	Dictionary data;
	data["mode"] = mode;
	data["files"] = report;
	data["file_count"] = report.size();
	data["changed_files"] = edits.size();
	data["trailing_whitespace_removed"] = trailing;
	data["blank_lines_collapsed"] = collapsed;
	data["undo_recorded"] = false;
	if (p_ctx.dry_run) {
		data["dry_run"] = true;
		return ToolResult::success(data);
	}
	if (edits.is_empty()) {
		data["formatted"] = false;
		return ToolResult::success(data);
	}
	if (!p_ctx.confirmed) {
		data["action"] = "script.format";
		return refactor_failure("confirmation_required", "formatting scripts requires confirmation", data);
	}
	for (int i = 0; i < edits.size(); i++) {
		String code;
		String message;
		if (!write_text_file(edits[i].logical, edits[i].absolute, edits[i].after, code, message)) {
			for (int j = i - 1; j >= 0; j--) {
				String ignored_code;
				String ignored_message;
				write_text_file(edits[j].logical, edits[j].absolute, edits[j].before, ignored_code, ignored_message);
			}
			Dictionary fail;
			fail["path"] = edits[i].logical;
			fail["reason"] = message;
			return refactor_failure("write_failed", "script formatting failed and was rolled back", fail);
		}
	}
	data["formatted"] = true;
	data["written_files"] = edits.size();
	return ToolResult::success(data);
}

} // namespace agent


