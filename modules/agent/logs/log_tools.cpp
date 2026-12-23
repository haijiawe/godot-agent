/**************************************************************************/
/*  log_tools.cpp                                                         */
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

#include "logs/log_tools.h"

#include "logs/agent_log.h"

#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/os/os.h"

namespace agent {

namespace {

constexpr int64_t MAX_FILE_TAIL_BYTES = 8 * 1024 * 1024;

String _read_log_tail(const String &p_absolute, int64_t &r_size, bool &r_exists) {
	r_exists = false;
	r_size = 0;
	Ref<FileAccess> file = FileAccess::open(p_absolute, FileAccess::READ);
	if (file.is_null()) {
		return String();
	}
	r_exists = true;
	r_size = file->get_length();
	const int64_t start = MAX<int64_t>(0, r_size - MAX_FILE_TAIL_BYTES);
	if (start > 0) {
		file->seek(start);
	}
	const PackedByteArray bytes = file->get_buffer(r_size - start);
	String text;
	if (!bytes.is_empty()) {
		int begin = 0;
		if (start > 0) {
			// The tail can begin inside a multi-byte UTF-8 character. Skip the
			// continuation bytes so String::utf8 never receives a broken prefix.
			while (begin < bytes.size() && (bytes[begin] & 0xC0) == 0x80) {
				begin++;
			}
		}
		text = String::utf8(reinterpret_cast<const char *>(bytes.ptr()) + begin, bytes.size() - begin);
	}
	if (start > 0) {
		const int newline = text.find("\n");
		if (newline >= 0) {
			text = text.substr(newline + 1);
		}
	}
	return text;
}

} // namespace

static ToolResult _logs_file_query(ToolContext &p_ctx);

ToolResult tool_logs_query(ToolContext &p_ctx) {
	const int lines = int(p_ctx.args.get("lines", 200));
	const String source = String(p_ctx.args.get("source", "memory")).strip_edges().to_lower();
	const String level = String(p_ctx.args.get("level", "all")).strip_edges().to_lower();
	const int64_t since_seq = int64_t(p_ctx.args.get("since_seq", 0));

	if (source != "memory" && source != "file") {
		Array allowed;
		allowed.push_back("memory");
		allowed.push_back("file");
		Dictionary data;
		data["param"] = "source";
		data["allowed"] = allowed;
		data["got"] = source;
		return ToolResult::failure("invalid_params", "logs.query source is not recognized", data);
	}
	if (source == "file") {
		return _logs_file_query(p_ctx);
	}

	if (lines < 1 || lines > 2000) {
		Dictionary data;
		data["param"] = "lines";
		data["expected"] = "1..2000";
		data["got"] = lines;
		return ToolResult::failure("invalid_params", "logs.query lines must be between 1 and 2000", data);
	}
	if (level != "all" && level != "info" && level != "warning" && level != "error") {
		Array allowed;
		allowed.push_back("all");
		allowed.push_back("info");
		allowed.push_back("warning");
		allowed.push_back("error");
		Dictionary data;
		data["param"] = "level";
		data["allowed"] = allowed;
		data["got"] = level;
		return ToolResult::failure("invalid_params", "logs.query level is not recognized", data);
	}
	if (since_seq < 0) {
		Dictionary data;
		data["param"] = "since_seq";
		data["expected"] = ">= 0";
		data["got"] = since_seq;
		return ToolResult::failure("invalid_params", "logs.query since_seq must be non-negative", data);
	}

	AgentLog *log = AgentLog::get_singleton();
	if (log == nullptr) {
		return ToolResult::failure("precondition_failed", "the engine log capture is not installed");
	}
	return ToolResult::success(log->query(lines, level, uint64_t(since_seq)));
}

ToolResult tool_logs_clear(ToolContext &p_ctx) {
	AgentLog *log = AgentLog::get_singleton();
	if (log == nullptr) {
		return ToolResult::failure("precondition_failed", "the engine log capture is not installed");
	}
	Dictionary data = log->clear(p_ctx.dry_run);
	if (p_ctx.dry_run) {
		data["dry_run"] = true;
		data["would_clear"] = int(data["cleared_count"]) > 0;
	}
	return ToolResult::success(data);
}

static ToolResult _logs_file_query(ToolContext &p_ctx) {
	const int lines = int(p_ctx.args.get("lines", 200));
	const String contains = String(p_ctx.args.get("contains", "")).strip_edges();
	const bool scan = bool(p_ctx.args.get("scan", false));
	const String directory = String(p_ctx.args.get("directory", "user://logs")).strip_edges();

	if (lines < 1 || lines > 2000) {
		Dictionary data;
		data["param"] = "lines";
		data["expected"] = "1..2000";
		data["got"] = lines;
		return ToolResult::failure("invalid_params", "logs.query source=file lines must be between 1 and 2000", data);
	}

	Vector<String> sources;
	if (p_ctx.args.has("paths")) {
		if (p_ctx.args["paths"].get_type() != Variant::ARRAY) {
			Dictionary data;
			data["param"] = "paths";
			data["expected"] = "array of log file paths";
			data["got"] = Variant::get_type_name(p_ctx.args["paths"].get_type());
			return ToolResult::failure("invalid_params", "logs.query source=file paths must be an array", data);
		}
		const Array raw_paths = p_ctx.args["paths"];
		if (raw_paths.size() > 32) {
			Dictionary data;
			data["param"] = "paths";
			data["expected"] = "at most 32 paths";
			data["got"] = raw_paths.size();
			return ToolResult::failure("invalid_params", "logs.query source=file accepts at most 32 paths", data);
		}
		for (int i = 0; i < raw_paths.size(); i++) {
			if (raw_paths[i].get_type() != Variant::STRING) {
				Dictionary data;
				data["param"] = "paths";
				data["expected"] = "string path";
				data["got"] = raw_paths[i];
				return ToolResult::failure("invalid_params", "logs.query source=file paths entries must be strings", data);
			}
			const String path = String(raw_paths[i]).strip_edges();
			if (!path.is_empty()) {
				sources.push_back(path);
			}
		}
	}
	if (scan) {
		Ref<DirAccess> dir = DirAccess::open(ProjectSettings::get_singleton()->globalize_path(directory));
		if (dir.is_null()) {
			dir = DirAccess::open(directory);
		}
		if (dir.is_valid()) {
			dir->list_dir_begin();
			String name = dir->get_next();
			while (!name.is_empty() && sources.size() < 32) {
				if (!dir->current_is_dir() && name.to_lower().ends_with(".log")) {
					const String path = directory.path_join(name);
					if (!sources.has(path)) {
						sources.push_back(path);
					}
				}
				name = dir->get_next();
			}
			dir->list_dir_end();
		}
	}
	if (sources.is_empty()) {
		sources.push_back("user://logs/godot.log");
	}

	struct SourceState {
		String path;
		String text;
		int64_t size = 0;
		bool exists = false;
		uint64_t modified = 0;
	};
	Vector<SourceState> states;
	for (int i = 0; i < sources.size(); i++) {
		SourceState state;
		state.path = sources[i];
		state.text = _read_log_tail(state.path, state.size, state.exists);
		state.modified = state.exists ? FileAccess::get_modified_time(state.path) : 0;
		states.push_back(state);
	}
	SourceState *state_ptr = states.ptrw();
	for (int i = 1; i < states.size(); i++) {
		SourceState current = state_ptr[i];
		int j = i - 1;
		while (j >= 0 && state_ptr[j].modified > current.modified) {
			state_ptr[j + 1] = state_ptr[j];
			j--;
		}
		state_ptr[j + 1] = current;
	}

	Array files;
	Array matched_entries;
	int matched = 0;
	const String needle = contains.to_lower();
	for (int i = 0; i < states.size(); i++) {
		Array file_lines;
		if (!states[i].text.is_empty()) {
			const PackedStringArray raw_lines = states[i].text.split("\n");
			for (int line_index = 0; line_index < raw_lines.size(); line_index++) {
				String line = raw_lines[line_index];
				if (line.ends_with("\r")) {
					line = line.substr(0, line.length() - 1);
				}
				if (line.is_empty()) {
					continue;
				}
				line = AgentLog::sanitize_text(line);
				if (line.length() > 4096) {
					line = line.substr(0, 4096);
				}
				if (!needle.is_empty() && !line.to_lower().contains(needle)) {
					continue;
				}
				Dictionary entry;
				entry["file"] = states[i].path;
				entry["line"] = line;
				entry["mtime"] = int64_t(states[i].modified);
				matched_entries.push_back(entry);
				file_lines.push_back(line);
				matched++;
			}
		}
		Dictionary file;
		file["path"] = states[i].path;
		file["exists"] = states[i].exists;
		file["size"] = states[i].size;
		file["mtime"] = int64_t(states[i].modified);
		file["matched"] = file_lines.size();
		files.push_back(file);
	}

	const int start = matched > lines ? matched - lines : 0;
	Array returned_lines;
	Array returned_entries;
	for (int i = start; i < matched; i++) {
		const Dictionary entry = matched_entries[i];
		returned_entries.push_back(entry);
		returned_lines.push_back(entry.get("line", String()));
	}

	Dictionary data;
	data["source"] = states.size() == 1 ? "file" : "files";
	data["path"] = states[0].path;
	data["exists"] = states[0].exists;
	data["size"] = states[0].size;
	data["files"] = files;
	data["file_count"] = files.size();
	data["lines"] = returned_lines;
	data["entries"] = returned_entries;
	data["matched"] = matched;
	data["returned"] = returned_lines.size();
	data["truncated"] = matched > returned_lines.size();
	data["tail_bytes"] = MAX_FILE_TAIL_BYTES;
	return ToolResult::success(data);
}

} // namespace agent
