/**************************************************************************/
/*  search_tools.cpp                                                      */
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

#include "workspace/search_tools.h"

#include "agent_host.h"
#include "workspace/text.h"
#include "workspace/workspace_util.h"

#include "core/errors.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/os/mutex.h"
#include "core/os/time.h"
#include "core/string/regex.h"
#include "core/tool_args.h"

namespace agent {

namespace {

constexpr int64_t SEARCH_FILE_LIMIT = 1024 * 1024;
constexpr int SEARCH_MAX_FILES = 4000;
constexpr int SEARCH_MAX_QUERY = 256;
constexpr int SEARCH_PREVIEW_CHARS = 240;
// Process-wide text cache so repeated workspace.search calls only stat files
// instead of re-reading, re-decoding and re-splitting the whole project.
// workspace.search runs on worker threads, so every access is mutex-guarded.
constexpr int SEARCH_CACHE_MAX_ENTRIES = 200;
constexpr int64_t SEARCH_CACHE_MAX_BYTES = 32 * 1024 * 1024;
// Files modified within the last couple of seconds are never cached: another
// writer can rewrite a file with the same size inside the same mtime second.
constexpr double SEARCH_CACHE_SETTLE_SECONDS = 2.0;

struct SearchCacheEntry {
	uint64_t mtime = 0;
	int64_t size = 0;
	int64_t bytes = 0;
	uint64_t used = 0;
	String text;
	PackedStringArray lines;
};

class SearchFileCache {
public:
	bool get(const String &p_absolute, uint64_t p_mtime, int64_t p_size, String &r_text, PackedStringArray &r_lines) {
		MutexLock lock(mutex);
		SearchCacheEntry *entry = entries.getptr(p_absolute);
		if (entry == nullptr || entry->mtime != p_mtime || entry->size != p_size) {
			return false;
		}
		entry->used = ++clock;
		r_text = entry->text;
		r_lines = entry->lines;
		return true;
	}

	void put(const String &p_absolute, uint64_t p_mtime, int64_t p_size, const String &p_text, const PackedStringArray &p_lines) {
		if (p_mtime == 0 || p_size < 0 || p_size > SEARCH_FILE_LIMIT) {
			return;
		}
		const Time *time = Time::get_singleton();
		if (time != nullptr && (time->get_unix_time_from_system() - double(p_mtime)) < SEARCH_CACHE_SETTLE_SECONDS) {
			return;
		}
		MutexLock lock(mutex);
		SearchCacheEntry *existing = entries.getptr(p_absolute);
		if (existing != nullptr) {
			total_bytes -= existing->bytes;
			entries.erase(p_absolute);
		}
		SearchCacheEntry entry;
		entry.mtime = p_mtime;
		entry.size = p_size;
		entry.bytes = p_size;
		entry.used = ++clock;
		entry.text = p_text;
		entry.lines = p_lines;
		entries.insert(p_absolute, entry);
		total_bytes += entry.bytes;
		while (!entries.is_empty() && (entries.size() > SEARCH_CACHE_MAX_ENTRIES || total_bytes > SEARCH_CACHE_MAX_BYTES)) {
			String oldest_key;
			uint64_t oldest_used = UINT64_MAX;
			for (const KeyValue<String, SearchCacheEntry> &E : entries) {
				if (E.value.used < oldest_used) {
					oldest_used = E.value.used;
					oldest_key = E.key;
				}
			}
			if (oldest_key.is_empty()) {
				break;
			}
			SearchCacheEntry *victim = entries.getptr(oldest_key);
			if (victim != nullptr) {
				total_bytes -= victim->bytes;
			}
			entries.erase(oldest_key);
		}
	}

private:
	Mutex mutex;
	HashMap<String, SearchCacheEntry> entries;
	uint64_t clock = 0;
	int64_t total_bytes = 0;
};

SearchFileCache &search_file_cache() {
	static SearchFileCache cache;
	return cache;
}

bool is_binary_extension(const String &p_path) {
	static const char *extensions[] = {
		"png", "jpg", "jpeg", "webp", "bmp", "tga", "exr", "hdr",
		"wav", "ogg", "mp3", "flac", "ttf", "otf", "woff", "woff2",
		"glb", "fbx", "blend", "res", "scn", "uid", "exe", "dll",
		"so", "dylib", "a", "lib", "pdb", "zip", "gz", "7z", "pak", "pck",
		nullptr
	};
	const String ext = p_path.get_extension().to_lower();
	for (int i = 0; extensions[i] != nullptr; i++) {
		if (ext == extensions[i]) {
			return true;
		}
	}
	return false;
}

void collect_files(const String &p_root, const String &p_relative, const Vector<String> &p_include, const Vector<String> &p_exclude, Vector<String> &r_files, int &r_dirs, bool &r_truncated) {
	if (r_files.size() >= SEARCH_MAX_FILES) {
		r_truncated = true;
		return;
	}
	const String absolute = p_relative.is_empty() ? p_root : p_root.path_join(p_relative);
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
		const String child = p_relative.is_empty() ? name : p_relative + "/" + name;
		collect_files(p_root, child, p_include, p_exclude, r_files, r_dirs, r_truncated);
		if (r_files.size() >= SEARCH_MAX_FILES) {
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
		const String child = p_relative.is_empty() ? name : p_relative + "/" + name;
		if (!workspace_util::is_selected(child, p_include, p_exclude) || is_binary_extension(child)) {
			continue;
		}
		r_files.push_back(child);
		if (r_files.size() >= SEARCH_MAX_FILES) {
			r_truncated = true;
			return;
		}
	}
}

String regex_escape(const String &p_text) {
	String out;
	for (int i = 0; i < p_text.length(); i++) {
		const char32_t c = p_text[i];
		if (c == '.' || c == '^' || c == '$' || c == '*' || c == '+' || c == '?' ||
				c == '(' || c == ')' || c == '[' || c == ']' || c == '{' || c == '}' ||
				c == '|' || c == '\\') {
			out += "\\";
		}
		out += String::chr(c);
	}
	return out;
}

bool looks_catastrophic(const String &p_pattern) {
	for (int i = 0; i < p_pattern.length(); i++) {
		if (p_pattern[i] == '\\') {
			if (i + 1 < p_pattern.length() && p_pattern[i + 1] >= '1' && p_pattern[i + 1] <= '9') {
				return true; // backreference
			}
			i++;
			continue;
		}
		if (p_pattern[i] != '(') {
			continue;
		}
		int depth = 1;
		int j = i + 1;
		for (; j < p_pattern.length(); j++) {
			if (p_pattern[j] == '\\') {
				j++;
				continue;
			}
			if (p_pattern[j] == '(') {
				depth++;
			} else if (p_pattern[j] == ')') {
				depth--;
				if (depth == 0) {
					break;
				}
			}
		}
		if (j >= p_pattern.length() || j + 1 >= p_pattern.length()) {
			continue;
		}
		const char32_t next = p_pattern[j + 1];
		if (next != '+' && next != '*' && next != '{') {
			continue;
		}
		const String inner = p_pattern.substr(i + 1, j - i - 1);
		if (inner.find("+") != -1 || inner.find("*") != -1 || inner.find("{") != -1) {
			return true; // a quantified group that itself contains a quantifier
		}
	}
	return p_pattern.contains("(?R") || p_pattern.contains("(?0");
}

bool compile_query(const String &p_mode, const String &p_query, bool p_case_sensitive, Ref<RegEx> &r_regex, String &r_error) {
	String pattern;
	if (p_mode == "regex") {
		pattern = p_query;
	} else if (p_mode == "symbol") {
		if (!p_query.is_valid_identifier()) {
			r_error = "symbol query must be an identifier";
			return false;
		}
		pattern = "(?:func|class_name|signal|const|var|enum)\\s+" + regex_escape(p_query) + "\\b";
	}
	if (pattern.length() > SEARCH_MAX_QUERY) {
		r_error = "regex is longer than 256 characters";
		return false;
	}
	if (looks_catastrophic(pattern)) {
		r_error = "regex contains a nested quantifier or backreference";
		return false;
	}
	if (!p_case_sensitive) {
		pattern = "(?i)" + pattern;
	}
	r_regex = RegEx::create_from_string(pattern, false);
	if (r_regex.is_null() || !r_regex->is_valid()) {
		r_error = "regex does not compile";
		return false;
	}
	return true;
}

Array context_slice(const PackedStringArray &p_lines, int p_line, int p_count, bool p_before) {
	Array out;
	if (p_count <= 0) {
		return out;
	}
	if (p_before) {
		const int start = MAX(0, p_line - p_count);
		for (int i = start; i < p_line; i++) {
			out.push_back(p_lines[i]);
		}
	} else {
		const int end = MIN(p_lines.size(), p_line + 1 + p_count);
		for (int i = p_line + 1; i < end; i++) {
			out.push_back(p_lines[i]);
		}
	}
	return out;
}

Dictionary partial_search_result(const Array &p_matches, int p_scanned_files, int p_scanned_dirs) {
	Dictionary data;
	data["matches"] = p_matches;
	data["scanned_files"] = p_scanned_files;
	data["scanned_dirs"] = p_scanned_dirs;
	return data;
}

} // namespace

ToolResult tool_workspace_search(ToolContext &p_ctx) {
	const ArgsView args(p_ctx.args);
	const String query = args.str("query");
	const String mode = args.str("mode", "text");
	const bool case_sensitive = args.boolean("case_sensitive");
	const int max_results = args.integer("max_results", 100);
	const int context_lines = args.integer("context_lines", 0);
	const int cursor = args.integer("cursor", 0);
	const Array include_arg = args.array("include");
	const Array exclude_arg = args.array("exclude");
	const String path_filter = args.str("path").strip_edges();

	if (query.is_empty()) {
		return ToolResult::failure(err::INVALID_PARAMS, "query must not be empty");
	}
	if (query.contains("\n") || query.contains("\r")) {
		return ToolResult::failure(err::INVALID_PARAMS, "query must be a single line");
	}
	if (mode != "text" && mode != "regex" && mode != "symbol") {
		return ToolResult::failure(err::INVALID_PARAMS, "mode must be text, regex or symbol");
	}
	if (max_results < 1 || max_results > 500) {
		return ToolResult::failure(err::INVALID_PARAMS, "max_results must be between 1 and 500");
	}
	if (context_lines < 0 || context_lines > 3) {
		return ToolResult::failure(err::INVALID_PARAMS, "context_lines must be between 0 and 3");
	}
	if (cursor < 0) {
		return ToolResult::failure(err::INVALID_PARAMS, "cursor must be non-negative");
	}

	Vector<String> include;
	if (!path_filter.is_empty()) {
		include.push_back(path_filter.begins_with("res://") ? path_filter.substr(6) : path_filter);
	}
	for (int i = 0; i < include_arg.size(); i++) {
		String pattern = String(include_arg[i]);
		if (pattern.begins_with("res://")) {
			pattern = pattern.substr(6);
		}
		include.push_back(pattern);
	}
	Vector<String> exclude;
	for (int i = 0; i < exclude_arg.size(); i++) {
		String pattern = String(exclude_arg[i]);
		if (pattern.begins_with("res://")) {
			pattern = pattern.substr(6);
		}
		exclude.push_back(pattern);
	}

	Ref<RegEx> regex;
	if (mode != "text") {
		String error;
		if (!compile_query(mode, query, case_sensitive, regex, error)) {
			return ToolResult::failure(err::INVALID_PARAMS, error);
		}
	}

	const String root = p_ctx.host->get_path_sandbox().project_root_path();
	if (root.is_empty()) {
		return ToolResult::failure(err::NOT_FOUND, "project root is not available");
	}
	Vector<String> files;
	int scanned_dirs = 0;
	bool scan_truncated = false;
	collect_files(root, String(), include, exclude, files, scanned_dirs, scan_truncated);
	if (p_ctx.host != nullptr && !p_ctx.session_id.is_empty()) {
		const Array staged = p_ctx.host->list_staged_files(p_ctx.session_id);
		for (int i = 0; i < staged.size() && files.size() < SEARCH_MAX_FILES; i++) {
			if (staged[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary entry = staged[i];
			const String logical = String(entry.get("logical", ""));
			if (!logical.begins_with("res://")) {
				continue;
			}
			const String relative = logical.substr(6);
			if (relative.is_empty() || files.has(relative) || is_binary_extension(relative) ||
					!workspace_util::is_selected(relative, include, exclude) || relative.begins_with(".godot/") ||
					relative.contains("/.godot/") || relative.begins_with(".git/") || relative.contains("/.git/")) {
				continue;
			}
			if (!bool(entry.get("after_exists", false))) {
				continue;
			}
			files.push_back(relative);
		}
	}
	files.sort();

	Array matches;
	int scanned_files = 0;
	int skipped_large = 0;
	int skipped_non_text = 0;
	int seen = 0;
	bool truncated = scan_truncated;

	for (int file_index = 0; file_index < files.size(); file_index++) {
		if (p_ctx.is_cancelled()) {
			return ToolResult::failure(err::CANCELLED, "search was cancelled", partial_search_result(matches, scanned_files, scanned_dirs));
		}
		if (p_ctx.is_past_deadline()) {
			return ToolResult::failure(err::TIMEOUT, "search exceeded its deadline", partial_search_result(matches, scanned_files, scanned_dirs));
		}
		if (matches.size() >= max_results) {
			truncated = true;
			break;
		}
		const String relative = files[file_index];
		const String absolute = root.path_join(relative);
		String text;
		PackedStringArray lines;
		bool staged_hit = false;
		if (p_ctx.host != nullptr && !p_ctx.session_id.is_empty()) {
			bool staged_exists = true;
			if (p_ctx.host->get_staged_text(p_ctx.session_id, "res://" + relative, text, staged_exists)) {
				if (!staged_exists) {
					continue;
				}
				staged_hit = true;
			}
		}
		if (staged_hit) {
			lines = text.split("\n");
		} else {
			const uint64_t mtime = FileAccess::get_modified_time(absolute);
			const int64_t size = FileAccess::get_size(absolute);
			SearchFileCache &cache = search_file_cache();
			if (!cache.get(absolute, mtime, size, text, lines)) {
				TextFile file;
				String code;
				String message;
				if (!read_text_file(absolute, SEARCH_FILE_LIMIT, file, code, message)) {
					if (code == err::TOO_LARGE) {
						skipped_large++;
					} else if (code == err::DECODE_FAILED) {
						skipped_non_text++;
					}
					continue;
				}
				text = file.text;
				lines = text.split("\n");
				cache.put(absolute, mtime, size, text, lines);
			}
		}
		scanned_files++;
		for (int line_index = 0; line_index < lines.size(); line_index++) {
			const String &line = lines[line_index];
			int column = -1;
			if (mode == "text") {
				column = case_sensitive ? line.find(query) : line.findn(query);
			} else {
				Ref<RegExMatch> hit = regex->search(line);
				if (!hit.is_null()) {
					column = hit->get_start(0);
				}
			}
			if (column < 0) {
				continue;
			}
			seen++;
			if (seen <= cursor) {
				continue;
			}
			if (matches.size() >= max_results) {
				truncated = true;
				break;
			}
			Dictionary item;
			item["path"] = "res://" + relative;
			item["line"] = line_index + 1;
			item["column"] = column + 1;
			item["preview"] = line.length() > SEARCH_PREVIEW_CHARS ? line.substr(0, SEARCH_PREVIEW_CHARS) + "..." : line;
			if (staged_hit) {
				item["staged"] = true;
			}
			if (context_lines > 0) {
				item["before"] = context_slice(lines, line_index, context_lines, true);
				item["after"] = context_slice(lines, line_index, context_lines, false);
			}
			matches.push_back(item);
			if (matches.size() >= max_results) {
				truncated = true;
				break;
			}
		}
	}

	if (matches.size() >= max_results) {
		truncated = true;
	}
	Dictionary data;
	data["mode"] = mode;
	data["query"] = query;
	data["matches"] = matches;
	data["truncated"] = truncated;
	data["next_cursor"] = truncated ? cursor + matches.size() : -1;
	data["scanned_files"] = scanned_files;
	data["scanned_dirs"] = scanned_dirs;
	data["skipped_large"] = skipped_large;
	data["skipped_non_text"] = skipped_non_text;
	return ToolResult::success(data);
}

} // namespace agent
