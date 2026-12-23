/**************************************************************************/
/*  workspace_batch.cpp                                                   */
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

#include "workspace/workspace_batch.h"

#include "agent_host.h"
#include "sandbox/sandbox.h"
#include "workspace/editor_file_sync.h"
#include "workspace/text.h"
#include "workspace/workspace_util.h"

#include "core/core_bind.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/os/os.h"
#include "core/tool_args.h"

namespace agent {

namespace {

constexpr int kMaxBatchOperations = 256;

// Opt-in, environment-gated timing. A batch of small files is the one place
// where a per-file cost becomes visible; this splits it into path resolution,
// payload validation and everything else without shipping a debug build.
static bool perf_trace_enabled() {
	static const bool enabled = OS::get_singleton()->has_environment("AGENT_PERF_TRACE");
	return enabled;
}

static uint64_t perf_now() {
	return OS::get_singleton()->get_ticks_usec();
}

static ToolResult batch_failure(const String &p_code, const String &p_message, const Dictionary &p_data = Dictionary()) {
	return ToolResult::failure(p_code, p_message, p_data);
}

struct BatchPath {
	String logical;
	String absolute;
};

static bool resolve_batch_path(ToolContext &p_ctx, const Variant &p_value, BatchPath &r_path, ToolResult &r_failure) {
	const String logical = String(p_value).strip_edges();
	if (logical.is_empty()) {
		r_failure = batch_failure("invalid_params", "path must not be empty");
		return false;
	}
	const PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(logical);
	if (!resolved.ok) {
		r_failure = batch_failure(resolved.error_code, resolved.error_message);
		return false;
	}
	// Batch operations copy, move and delete, so every operand crosses the mode
	// fence exactly like a direct write does.
	const String denial = sandbox_path_denial(sandbox_policy_from_settings(), resolved.absolute, true);
	if (!denial.is_empty()) {
		Dictionary data;
		data["path"] = resolved.logical;
		data["fix"] = "switch agent/sandbox/mode to workspace_write or danger_full_access to allow this operation";
		r_failure = batch_failure("sandbox_denied", denial, data);
		return false;
	}
	r_path.logical = resolved.logical;
	r_path.absolute = resolved.absolute;
	return true;
}

} // namespace

ToolResult tool_workspace_batch(ToolContext &p_ctx) {
	const Array operations = ArgsView(p_ctx.args).array("operations");
	if (operations.is_empty()) {
		return batch_failure("invalid_params", "operations must not be empty");
	}
	if (operations.size() > kMaxBatchOperations) {
		return batch_failure("precondition_failed", "too many operations");
	}

	const bool dry_run = p_ctx.dry_run;
	Array planned;
	Vector<String> staged_targets;
	Vector<String> touched;
	Vector<String> direct_script_targets;
	int completed = 0;
	const bool perf_trace = perf_trace_enabled();
	const uint64_t perf_start = perf_trace ? perf_now() : 0;
	uint64_t perf_resolve_us = 0;
	uint64_t perf_payload_us = 0;
	uint64_t perf_exists_us = 0;
	uint64_t perf_stage_us = 0;
	// Both of these used to be per-file: txn_id() formats a fresh system
	// timestamp and make_dir_recursive re-walks a directory that the previous
	// operation just created. One batch needs one of each per distinct path.
	const String batch_txn = workspace_util::txn_id();
	Vector<String> ensured_dirs;
	for (int index = 0; index < operations.size(); index++) {
		if (operations[index].get_type() != Variant::DICTIONARY) {
			return batch_failure("invalid_params", "operation must be an object");
		}
		const Dictionary op = operations[index];
		const String action = String(op.get("action", "")).strip_edges().to_lower();
		if (action != "copy" && action != "move" && action != "delete" && action != "mkdir" && action != "write") {
			return batch_failure("invalid_params", "action must be copy, move, delete, mkdir or write");
		}

		BatchPath from;
		BatchPath to;
		if (action != "mkdir" && action != "write") {
			if (!op.has("from")) {
				return batch_failure("invalid_params", "from is required");
			}
			ToolResult path_failure;
			if (!resolve_batch_path(p_ctx, op["from"], from, path_failure)) {
				return path_failure;
			}
		}
		if (action == "copy" || action == "move" || action == "mkdir" || action == "write") {
			// G292: mkdir has exactly one meaningful path, so accept `path` as a
			// synonym of `to`. A model that reads "create a directory" writes
			// {"action":"mkdir","path":"breakout"} first, and failing that on a
			// naming technicality costs a whole retry round.
			Variant destination;
			if (op.has("to")) {
				destination = op["to"];
			} else if (action == "mkdir" && op.has("path")) {
				destination = op["path"];
			}
			if (destination.get_type() == Variant::NIL) {
				Dictionary fix;
				fix["param"] = "to";
				fix["expected"] = "destination path (mkdir also accepts path)";
				return batch_failure("invalid_params", "to is required", fix);
			}
			ToolResult path_failure;
			const uint64_t t_resolve = perf_trace ? perf_now() : 0;
			if (!resolve_batch_path(p_ctx, destination, to, path_failure)) {
				return path_failure;
			}
			if (perf_trace) {
				perf_resolve_us += perf_now() - t_resolve;
			}
		}

		if (!dry_run && p_ctx.stage_writes && p_ctx.host != nullptr && !p_ctx.session_id.is_empty() &&
				action != "write") {
			Vector<String> paths;
			if (!from.logical.is_empty()) {
				paths.push_back(from.logical);
			}
			if (!to.logical.is_empty()) {
				paths.push_back(to.logical);
			}
			for (const String &path : paths) {
				if (staged_targets.has(path) || p_ctx.host->has_staged_file(p_ctx.session_id, path)) {
					return batch_failure("staged_conflict",
							vformat("batch action %s touches a staged file; apply or discard the staged file first, or split the batch",
									action),
							Dictionary());
				}
			}
		}

		Dictionary item;
		item["action"] = action;
		if (action != "mkdir" && action != "write") {
			item["from"] = from.logical;
			if (!FileAccess::exists(from.absolute)) {
				item["error"] = "not_found";
				planned.push_back(item);
				return batch_failure("not_found", "source does not exist", item);
			}
			if (DirAccess::dir_exists_absolute(from.absolute)) {
				item["error"] = "directory_not_supported";
				planned.push_back(item);
				return batch_failure("precondition_failed", "batch operations accept files; use resource.relocate/delete for directories", item);
			}
		}
		if (action == "copy" || action == "move" || action == "write") {
			item["to"] = to.logical;
			const bool overwrite = bool(op.get("overwrite", false));
			const uint64_t t_exists = perf_trace ? perf_now() : 0;
			if (FileAccess::exists(to.absolute) || DirAccess::dir_exists_absolute(to.absolute)) {
				if (action != "write" || !overwrite) {
					item["error"] = "destination_exists";
					planned.push_back(item);
					return batch_failure("precondition_failed", "destination already exists", item);
				}
				if (DirAccess::dir_exists_absolute(to.absolute)) {
					item["error"] = "destination_is_directory";
					planned.push_back(item);
					return batch_failure("precondition_failed", "destination is a directory", item);
				}
			}
			if (perf_trace) {
				perf_exists_us += perf_now() - t_exists;
			}
		}
		if (action == "mkdir" && DirAccess::dir_exists_absolute(to.absolute)) {
			item["to"] = to.logical;
			item["error"] = "destination_exists";
			planned.push_back(item);
			return batch_failure("precondition_failed", "destination already exists", item);
		}

		Vector<uint8_t> payload;
		const uint64_t t_payload = perf_trace ? perf_now() : 0;
		if (action == "write") {
			if (!op.has("data_base64") || op["data_base64"].get_type() != Variant::STRING) {
				return batch_failure("invalid_params", "write needs data_base64");
			}
			const String encoded = String(op["data_base64"]).strip_edges();
			payload = CoreBind::Marshalls::get_singleton()->base64_to_raw(encoded);
			if (CoreBind::Marshalls::get_singleton()->raw_to_base64(payload) != encoded) {
				return batch_failure("invalid_params", "data_base64 is not valid base64");
			}
			if (payload.size() > 16 * 1024 * 1024) {
				return batch_failure("too_large", "binary payload is larger than 16 MiB");
			}
			item["bytes"] = int64_t(payload.size());
			item["sha256"] = workspace_util::sha256_hex(payload);
			item["overwrite"] = bool(op.get("overwrite", false));
			item["create_dirs"] = bool(op.get("create_dirs", false));
		}
		if (perf_trace) {
			perf_payload_us += perf_now() - t_payload;
		}
		planned.push_back(item);

		if (dry_run) {
			completed++;
			continue;
		}
		const bool chat_script_transfer = !p_ctx.chat_id.is_empty() &&
				(is_script_text_path(from.logical) || is_script_text_path(to.logical));
		if (p_ctx.stage_writes && !chat_script_transfer && p_ctx.host != nullptr && !p_ctx.session_id.is_empty() &&
				(action == "copy" || action == "move" || action == "delete")) {
			TextFile source_file;
			String read_code;
			String read_message;
			if (read_text_file(from.absolute, 16 * 1024 * 1024, source_file, read_code, read_message)) {
				String stage_error;
				if (action == "copy" || action == "move") {
					if (!p_ctx.host->stage_text_file(p_ctx.session_id, to.logical, to.absolute,
								String(), false, false, source_file.text, true, source_file.bom, stage_error)) {
						item["error"] = "staging_failed";
						item["message"] = stage_error;
						planned[planned.size() - 1] = item;
						return batch_failure("write_failed", stage_error, item);
					}
				}
				if (action == "delete" || action == "move") {
					if (!p_ctx.host->stage_text_file(p_ctx.session_id, from.logical, from.absolute,
								source_file.text, true, source_file.bom, String(), false, false, stage_error)) {
						if (action == "move") {
							p_ctx.host->discard_staged_files(p_ctx.session_id, to.logical);
						}
						item["error"] = "staging_failed";
						item["message"] = stage_error;
						planned[planned.size() - 1] = item;
						return batch_failure("write_failed", stage_error, item);
					}
				}
				item["staged"] = true;
				item["written"] = false;
				planned[planned.size() - 1] = item;
				if (!from.logical.is_empty()) {
					staged_targets.push_back(from.logical);
				}
				if (!to.logical.is_empty()) {
					staged_targets.push_back(to.logical);
				}
				completed++;
				continue;
			}
		}
		Error error = OK;
		if (action == "copy") {
			String source_editor_text;
			bool source_unsaved = false;
			if (is_script_text_path(from.logical) &&
					read_open_script_text(from.logical, source_editor_text, source_unsaved)) {
				// Copy the live editor text so unsaved edits are not silently lost.
				String copy_code;
				String copy_message;
				if (!workspace_util::write_file_bytes(to.absolute, source_editor_text.to_utf8_buffer(), copy_code, copy_message)) {
					error = FAILED;
					item["error"] = copy_code;
					item["message"] = copy_message;
				}
			} else {
				error = DirAccess::copy_absolute(from.absolute, to.absolute);
			}
			if (error == OK && is_script_text_path(to.logical)) {
				direct_script_targets.push_back(to.logical);
			}
		} else if (action == "move") {
			if (is_script_text_path(from.logical)) {
				String source_editor_text;
				bool source_unsaved = false;
				if (read_open_script_text(from.logical, source_editor_text, source_unsaved)) {
					if (source_unsaved) {
						item["error"] = "script_unsaved";
						item["message"] = "save the open script before moving it";
						planned[planned.size() - 1] = item;
						return batch_failure("precondition_failed", "save the open script before moving it", item);
					}
					bool was_dirty = false;
					close_clean_script_text(from.logical, was_dirty);
				}
			}
			error = DirAccess::rename_absolute(from.absolute, to.absolute);
			if (error == OK && is_script_text_path(to.logical)) {
				direct_script_targets.push_back(to.logical);
			}
		} else if (action == "delete") {
			error = DirAccess::remove_absolute(from.absolute);
		} else if (action == "mkdir") {
			error = DirAccess::make_dir_recursive_absolute(to.absolute);
		} else {
			const bool direct_script_write = !p_ctx.chat_id.is_empty() && is_script_text_path(to.logical);
			if (p_ctx.stage_writes && !direct_script_write && p_ctx.host != nullptr && !p_ctx.session_id.is_empty()) {
				String text;
				bool bom = false;
				String decode_message;
				if (decode_utf8(payload, text, bom, decode_message)) {
					bool before_exists = FileAccess::exists(to.absolute);
					String before_text;
					bool before_bom = false;
					bool before_is_text = true;
					if (before_exists) {
						TextFile before;
						String read_code;
						String read_message;
						if (!read_text_file(to.absolute, 16 * 1024 * 1024, before, read_code, read_message)) {
							before_is_text = false;
						} else {
							before_text = before.text;
							before_bom = before.bom;
						}
					}
					if (before_is_text) {
						String validation_error;
						if (!workspace_util::validate_structured_resource(to.logical, text, validation_error)) {
							item["error"] = "invalid_resource";
							item["message"] = validation_error;
							planned[planned.size() - 1] = item;
							return batch_failure("invalid_resource", validation_error, item);
						}
						String stage_error;
						const uint64_t t_stage = perf_trace ? perf_now() : 0;
						const bool stage_ok = p_ctx.host->stage_text_file(p_ctx.session_id, to.logical, to.absolute,
								before_text, before_exists, before_bom, text, true, bom, stage_error);
						if (perf_trace) {
							perf_stage_us += perf_now() - t_stage;
						}
						if (!stage_ok) {
							item["error"] = "staging_failed";
							item["message"] = stage_error;
							planned[planned.size() - 1] = item;
							return batch_failure("write_failed", stage_error, item);
						}
						item["staged"] = true;
						item["written"] = false;
						planned[planned.size() - 1] = item;
						staged_targets.push_back(to.logical);
						completed++;
						continue;
					}
				}
			}
			const bool create_dirs = bool(op.get("create_dirs", false));
			// A batch that writes straight to disk has no overlay pass to catch a
			// broken scene later, so it gets the same parse check here.
			const String extension = to.logical.get_extension().to_lower();
			if (extension == "tscn" || extension == "tres") {
				String text;
				bool bom = false;
				String decode_message;
				if (decode_utf8(payload, text, bom, decode_message)) {
					String validation_error;
					if (!workspace_util::validate_structured_resource(to.logical, text, validation_error)) {
						item["error"] = "invalid_resource";
						item["message"] = validation_error;
						planned[planned.size() - 1] = item;
						return batch_failure("invalid_resource", validation_error, item);
					}
				}
			}
			String code;
			String message;
			if (create_dirs) {
				const String base_dir = to.absolute.get_base_dir();
				if (!ensured_dirs.has(base_dir)) {
					if (!workspace_util::make_dir_recursive(base_dir, code, message)) {
						item["error"] = code;
						item["message"] = message;
						planned[planned.size() - 1] = item;
						return batch_failure(code, message, item);
					}
					ensured_dirs.push_back(base_dir);
				}
			}
			if (direct_script_write) {
				String script_text;
				bool script_bom = false;
				String script_decode_message;
				if (decode_utf8(payload, script_text, script_bom, script_decode_message)) {
					bool via_editor = false;
					String script_code;
					String script_message;
					if (!write_script_text_file(to.logical, to.absolute, script_text, script_bom,
								via_editor, script_code, script_message)) {
						item["error"] = script_code;
						item["message"] = script_message;
						planned[planned.size() - 1] = item;
						return batch_failure(script_code, script_message, item);
					}
					item["written"] = true;
					if (via_editor) {
						item["via_editor"] = true;
					} else {
						direct_script_targets.push_back(to.logical);
					}
					planned[planned.size() - 1] = item;
					touched.push_back(to.logical);
					completed++;
					continue;
				}
			}
			const String temp = to.absolute + ".agent-tmp-" + batch_txn + "-" + itos(index);
			if (!workspace_util::write_file_bytes(temp, payload, code, message)) {
				item["error"] = code;
				item["message"] = message;
				planned[planned.size() - 1] = item;
				return batch_failure(code, message, item);
			}
			if (!workspace_util::replace_file_atomic(temp, to.absolute, code, message)) {
				workspace_util::remove_file(temp, code, message);
				item["error"] = "write_failed";
				item["message"] = message;
				planned[planned.size() - 1] = item;
				Dictionary data;
				data["completed"] = completed;
				data["failed_at"] = index;
				data["operation"] = item;
				data["planned"] = planned;
				return batch_failure("write_failed", message, data);
			}
			item["written"] = true;
			if (direct_script_write) {
				direct_script_targets.push_back(to.logical);
			}
		}
		if (error != OK) {
			if (action == "move" && is_script_text_path(from.logical)) {
				ensure_open_script_text(from.logical);
			}
			item["error"] = (int)error;
			planned[planned.size() - 1] = item;
			Dictionary data;
			data["completed"] = completed;
			data["failed_at"] = index;
			data["operation"] = item;
			data["planned"] = planned;
			return batch_failure("write_failed", "batch operation failed", data);
		}
		// Operations that skip the review overlay write straight to disk, so the
		// editor's own view of the project has to be told which paths moved.
		if (action == "delete") {
			touched.push_back(from.logical);
		} else if (action == "mkdir" || action == "copy" || action == "move") {
			touched.push_back(to.logical);
		} else if (bool(item.get("written", false))) {
			touched.push_back(to.logical);
		}
		completed++;
	}

	Dictionary data;
	data["dry_run"] = dry_run;
	data["count"] = operations.size();
	data["completed"] = completed;
	data["planned"] = planned;
	if (!dry_run && !touched.is_empty()) {
		workspace_util::refresh_engine_files(touched);
	}
	for (int i = 0; i < direct_script_targets.size(); i++) {
		if (ensure_open_script_text(direct_script_targets[i])) {
			flash_open_script_text(direct_script_targets[i]);
		}
	}
	if (perf_trace) {
		const uint64_t total = perf_now() - perf_start;
		const int64_t other = int64_t(total) - int64_t(perf_resolve_us) - int64_t(perf_payload_us) -
				int64_t(perf_exists_us) - int64_t(perf_stage_us);
		print_line(vformat(
				"AGENT_PERF batch count=%d resolve_us=%d payload_us=%d exists_us=%d stage_us=%d other_us=%d total_us=%d",
				operations.size(), int64_t(perf_resolve_us), int64_t(perf_payload_us),
				int64_t(perf_exists_us), int64_t(perf_stage_us), other, int64_t(total)));
	}
	return ToolResult::success(data);
}

} // namespace agent
