#include "workspace/workspace_read.h"

#include <cstring>

#include "agent_host.h"
#include "core/core_bind.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/math/math_funcs.h"
#include "workspace/text.h"
#include "workspace/workspace_util.h"

namespace agent {

namespace {

void collect_tree(const String &p_absolute, const String &p_logical, int p_depth, int p_max_depth,
		bool p_include_hidden, int p_max_entries, AgentHost *p_host, const String &p_session_id,
		Array &r_entries, int &r_files, int &r_dirs, bool &r_truncated, Array &r_staged_paths) {
	if (r_truncated || p_depth > p_max_depth) {
		return;
	}
	Ref<DirAccess> dir = DirAccess::open(p_absolute);
	HashSet<String> seen;
	if (!dir.is_null()) {
		dir->list_dir_begin();
		String name = dir->get_next();
		while (!name.is_empty()) {
			if (r_entries.size() >= p_max_entries) {
				r_truncated = true;
				break;
			}
			if (name == "." || name == "..") {
				name = dir->get_next();
				continue;
			}
			const bool hidden = name.begins_with(".");
			if (hidden && !p_include_hidden) {
				name = dir->get_next();
				continue;
			}
			const bool is_dir = dir->current_is_dir();
			const String absolute = p_absolute.path_join(name);
			const String logical = p_logical.path_join(name);
			seen.insert(logical);
			String staged_text;
			bool staged_exists = false;
			bool staged_bom = false;
			const bool staged = p_host != nullptr && !p_session_id.is_empty() &&
					p_host->get_staged_text(p_session_id, logical, staged_text, staged_exists, &staged_bom);
			if (staged && !staged_exists) {
				name = dir->get_next();
				continue;
			}
			Dictionary entry;
			entry["path"] = logical;
			entry["name"] = name;
			entry["dir"] = is_dir;
			entry["hidden"] = hidden;
			if (!is_dir) {
				if (staged) {
					entry["size"] = int64_t(staged_text.utf8().length() + (staged_bom ? 3 : 0));
					entry["staged"] = true;
					r_staged_paths.push_back(logical);
				} else {
					entry["size"] = int64_t(FileAccess::get_size(absolute));
				}
				r_files++;
			} else {
				r_dirs++;
			}
			r_entries.push_back(entry);
			if (is_dir) {
				collect_tree(absolute, logical, p_depth + 1, p_max_depth, p_include_hidden,
						p_max_entries, p_host, p_session_id, r_entries, r_files, r_dirs, r_truncated,
						r_staged_paths);
			}
			name = dir->get_next();
		}
		dir->list_dir_end();
	}
	if (p_host == nullptr || p_session_id.is_empty() || p_depth > p_max_depth) {
		return;
	}
	String prefix = p_logical;
	if (!prefix.ends_with("/")) {
		prefix += "/";
	}
	const Array staged_files = p_host->list_staged_files(p_session_id);
	for (int i = 0; i < staged_files.size() && r_entries.size() < p_max_entries; i++) {
		if (staged_files[i].get_type() != Variant::STRING) {
			continue;
		}
		const String logical = String(staged_files[i]);
		if (!logical.begins_with(prefix) || seen.has(logical)) {
			continue;
		}
		const String rest = logical.substr(prefix.length());
		if (rest.is_empty() || rest.contains("/")) {
			continue;
		}
		const bool hidden = rest.begins_with(".");
		if (hidden && !p_include_hidden) {
			continue;
		}
		String staged_text;
		bool staged_exists = false;
		bool staged_bom = false;
		if (!p_host->get_staged_text(p_session_id, logical, staged_text, staged_exists, &staged_bom) ||
				!staged_exists) {
			continue;
		}
		Dictionary entry;
		entry["path"] = logical;
		entry["name"] = rest;
		entry["dir"] = false;
		entry["hidden"] = hidden;
		entry["size"] = int64_t(staged_text.utf8().length() + (staged_bom ? 3 : 0));
		entry["staged"] = true;
		r_entries.push_back(entry);
		r_files++;
		r_staged_paths.push_back(logical);
	}
}

Vector<uint8_t> text_to_utf8_bytes(const String &p_text, bool p_bom) {
	const CharString utf8 = p_text.utf8();
	const int bom_size = p_bom ? 3 : 0;
	Vector<uint8_t> bytes;
	bytes.resize(bom_size + utf8.length());
	uint8_t *write = bytes.ptrw();
	if (p_bom) {
		write[0] = 0xEF;
		write[1] = 0xBB;
		write[2] = 0xBF;
		write += 3;
	}
	if (utf8.length() > 0) {
		memcpy(write, utf8.get_data(), utf8.length());
	}
	return bytes;
}

ToolResult read_staged_text(const String &p_logical, const String &p_text, bool p_bom,
		int64_t p_offset, int64_t p_limit) {
	const Vector<uint8_t> bytes = text_to_utf8_bytes(p_text, p_bom);
	const int64_t total_chars = p_text.length();
	if (p_offset < 0 || p_offset > total_chars) {
		Dictionary d;
		d["path"] = p_logical;
		d["total_chars"] = total_chars;
		return ToolResult::failure("invalid_params", "offset is beyond the end of the file", d);
	}
	const int64_t take = MIN(p_limit, total_chars - p_offset);
	Dictionary data;
	data["path"] = p_logical;
	data["text"] = p_text.substr(int(p_offset), int(take));
	data["offset"] = p_offset;
	data["next_offset"] = p_offset + take;
	data["truncated"] = p_offset + take < total_chars;
	data["bytes"] = int64_t(bytes.size());
	data["total_chars"] = total_chars;
	data["sha256"] = workspace_util::sha256_hex(bytes);
	data["encoding"] = p_bom ? "utf-8-bom" : "utf-8";
	data["staged"] = true;
	return ToolResult::success(data);
}

} // namespace

ToolResult tool_workspace_read(ToolContext &p_ctx) {
	return workspace_read_resolved(p_ctx.host->get_path_sandbox(), p_ctx.args, p_ctx.host, p_ctx.session_id);
}

ToolResult workspace_read_resolved(const PathSandbox &p_sandbox, const Dictionary &p_args,
		AgentHost *p_host, const String &p_session_id) {
	const String path = p_args["path"];
	const int64_t offset = p_args.has("offset") ? int64_t(p_args["offset"]) : 0;
	const int64_t limit = p_args.has("limit") ? int64_t(p_args["limit"]) : 12000;
	const String mode = p_args.has("mode") ? String(p_args["mode"]).strip_edges().to_lower() : String("file");

	PathResolution resolved;
	const String normalized_path = path.replace("\\", "/").strip_edges();
	if (mode == "tree" && normalized_path == "res://") {
		resolved.ok = true;
		resolved.absolute = p_sandbox.project_root_path();
		resolved.logical = "res://";
	} else {
		resolved = p_sandbox.resolve(path);
	}
	if (!resolved.ok) {
		return ToolResult::failure(resolved.error_code, resolved.error_message, Dictionary());
	}
	if (mode == "bytes") {
		const int64_t max_bytes = p_args.has("max_bytes") ? int64_t(p_args["max_bytes"]) : 4 * 1024 * 1024;
		if (p_host != nullptr && !p_session_id.is_empty()) {
			String staged_text;
			bool staged_exists = false;
			bool staged_bom = false;
			if (p_host->get_staged_text(p_session_id, resolved.logical, staged_text, staged_exists, &staged_bom)) {
				if (!staged_exists) {
					Dictionary data;
					data["path"] = resolved.logical;
					data["staged"] = true;
					return ToolResult::failure("not_found", "file is staged for deletion and has not been applied", data);
				}
				const Vector<uint8_t> bytes = text_to_utf8_bytes(staged_text, staged_bom);
				const int64_t total = int64_t(bytes.size());
				if (offset < 0 || offset > total) {
					Dictionary data;
					data["path"] = resolved.logical;
					data["bytes"] = total;
					return ToolResult::failure("invalid_params", "offset is beyond the end of the file", data);
				}
				const int64_t take = MIN(max_bytes, total - offset);
				Vector<uint8_t> slice;
				slice.resize(int(take));
				if (take > 0) {
					memcpy(slice.ptrw(), bytes.ptr() + offset, size_t(take));
				}
				Dictionary data;
				data["path"] = resolved.logical;
				data["mode"] = "bytes";
				data["encoding"] = "base64";
				data["base64"] = CoreBind::Marshalls::get_singleton()->raw_to_base64(slice);
				data["offset"] = offset;
				data["next_offset"] = offset + take;
				data["truncated"] = offset + take < total;
				data["bytes"] = total;
				data["returned_bytes"] = take;
				data["sha256"] = workspace_util::sha256_hex(slice);
				data["sha256_scope"] = offset == 0 && take == total ? "file" : "chunk";
				data["staged"] = true;
				return ToolResult::success(data);
			}
		}
		Ref<FileAccess> file = FileAccess::open(resolved.absolute, FileAccess::READ);
		if (file.is_null()) {
			return ToolResult::failure("io_error", "cannot open file for binary read", Dictionary());
		}
		const int64_t total = int64_t(file->get_length());
		if (offset < 0 || offset > total) {
			Dictionary data;
			data["path"] = resolved.logical;
			data["bytes"] = total;
			return ToolResult::failure("invalid_params", "offset is beyond the end of the file", data);
		}
		const int64_t take = MIN(max_bytes, total - offset);
		if (offset > 0) {
			file->seek(offset);
		}
		const Vector<uint8_t> slice = file->get_buffer(int(take));
		Dictionary data;
		data["path"] = resolved.logical;
		data["mode"] = "bytes";
		data["encoding"] = "base64";
		data["base64"] = CoreBind::Marshalls::get_singleton()->raw_to_base64(slice);
		data["offset"] = offset;
		data["next_offset"] = offset + take;
		data["truncated"] = offset + take < total;
		data["bytes"] = total;
		data["returned_bytes"] = take;
		data["sha256"] = workspace_util::sha256_hex(slice);
		data["sha256_scope"] = offset == 0 && take == total ? "file" : "chunk";
		return ToolResult::success(data);
	}
	if (mode == "tree") {
		const int depth = p_args.has("depth") ? int(CLAMP(int64_t(p_args["depth"]), 0, 16)) : 2;
		const int max_entries = p_args.has("max_entries") ? int(CLAMP(int64_t(p_args["max_entries"]), 1, 4096)) : 512;
		const bool include_hidden = p_args.has("include_hidden") ? bool(p_args["include_hidden"]) : false;
		Array entries;
		Array staged_paths;
		int files = 0;
		int dirs = 0;
		bool truncated = false;
		collect_tree(resolved.absolute, resolved.logical, 0, depth, include_hidden, max_entries,
				p_host, p_session_id, entries, files, dirs, truncated, staged_paths);
		Dictionary data;
		data["mode"] = "tree";
		data["path"] = resolved.logical;
		data["entries"] = entries;
		data["count"] = entries.size();
		data["file_count"] = files;
		data["dir_count"] = dirs;
		data["depth"] = depth;
		data["truncated"] = truncated;
		if (!staged_paths.is_empty()) {
			data["staged_paths"] = staged_paths;
		}
		return ToolResult::success(data);
	}
	if (mode != "file") {
		return ToolResult::failure("invalid_params", "mode must be file or tree");
	}
	if (p_host != nullptr && !p_session_id.is_empty()) {
		String staged_text;
		bool staged_exists = false;
		bool staged_bom = false;
		if (p_host->get_staged_text(p_session_id, resolved.logical, staged_text, staged_exists, &staged_bom)) {
			if (!staged_exists) {
				Dictionary d;
				d["path"] = resolved.logical;
				return ToolResult::failure("not_found", "file is staged for deletion and has not been applied", d);
			}
			return read_staged_text(resolved.logical, staged_text, staged_bom, offset, limit);
		}
	}
	TextFile file;
	String code;
	String message;
	if (!read_text_file(resolved.absolute, 4 * 1024 * 1024, file, code, message)) {
		return ToolResult::failure(code, message);
	}

	const int64_t total_chars = file.text.length();
	if (offset < 0 || offset > total_chars) {
		Dictionary d;
		d["path"] = resolved.logical;
		d["total_chars"] = total_chars;
		return ToolResult::failure("invalid_params", "offset is beyond the end of the file", d);
	}
	const int64_t take = MIN(limit, total_chars - offset);
	const bool truncated = offset + take < total_chars;
	Dictionary data;
	data["path"] = resolved.logical;
	data["text"] = file.text.substr(int(offset), int(take));
	data["offset"] = offset;
	data["next_offset"] = offset + take;
	data["truncated"] = truncated;
	data["bytes"] = int64_t(file.bytes.size());
	data["total_chars"] = total_chars;
	data["sha256"] = workspace_util::sha256_hex(file.bytes);
	data["encoding"] = file.bom ? "utf-8-bom" : "utf-8";
	return ToolResult::success(data);
}

} // namespace agent
