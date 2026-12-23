/**************************************************************************/
/*  workspace_write.cpp                                                   */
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

#include "workspace/workspace_write.h"

#include "agent_host.h"
#include "sandbox/sandbox.h"
#include "workspace/editor_file_sync.h"
#include "workspace/text.h"
#include "workspace/workspace_util.h"

#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/tool_args.h"

namespace agent {

namespace {

constexpr int64_t kMaxWriteBytes = 16 * 1024 * 1024;

static ToolResult write_failure(const String &p_code, const String &p_message, const Dictionary &p_data = Dictionary()) {
	return ToolResult::failure(p_code, p_message, p_data);
}

} // namespace

ToolResult tool_workspace_write(ToolContext &p_ctx) {
	if (p_ctx.is_cancelled()) {
		Dictionary data;
		data["reason"] = p_ctx.cancel != nullptr ? p_ctx.cancel->get_reason() : String("cancelled");
		return write_failure("cancelled", "write was cancelled before it started", data);
	}

	const ArgsView args(p_ctx.args);
	const String raw_path = args.str("path").strip_edges();
	if (raw_path.is_empty()) {
		return write_failure("invalid_params", "path must not be empty");
	}
	if (!p_ctx.args.has("content") || p_ctx.args["content"].get_type() != Variant::STRING) {
		return write_failure("invalid_params", "content must be a string");
	}
	const String content = String(p_ctx.args["content"]);
	const int64_t content_bytes = int64_t(content.to_utf8_buffer().size());
	if (content_bytes > kMaxWriteBytes) {
		return write_failure("too_large", "content exceeds the 16 MiB limit");
	}

	const bool overwrite = args.boolean("overwrite");
	const bool create_dirs = args.boolean("create_dirs", true);

	const PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(raw_path);
	if (!resolved.ok) {
		return write_failure(resolved.error_code, resolved.error_message);
	}
	// Second boundary, independent of the logical path sandbox: the sandbox mode
	// decides whether this process may write at all and beyond the workspace.
	{
		const String denial = sandbox_path_denial(sandbox_policy_from_settings(), resolved.absolute, true);
		if (!denial.is_empty()) {
			Dictionary denied;
			denied["path"] = resolved.logical;
			denied["reason"] = denial;
			denied["fix"] = "switch agent/sandbox/mode to workspace_write or danger_full_access to allow this write";
			return write_failure("sandbox_denied", denial, denied);
		}
	}

	Dictionary data;
	data["path"] = resolved.logical;
	data["bytes"] = content_bytes;
	data["overwrite"] = overwrite;
	data["create_dirs"] = create_dirs;
	data["dry_run"] = p_ctx.dry_run;

	if (DirAccess::dir_exists_absolute(resolved.absolute)) {
		data["fix"] = "choose a file path, not the directory";
		return write_failure("precondition_failed", "destination is a directory", data);
	}
	const bool exists = FileAccess::exists(resolved.absolute);
	data["exists"] = exists;
	if (exists && !overwrite) {
		data["fix"] = "set overwrite=true to replace the existing file";
		return write_failure("precondition_failed", "destination already exists", data);
	}
	if (!create_dirs) {
		const String parent = resolved.absolute.get_base_dir();
		if (!parent.is_empty() && !DirAccess::dir_exists_absolute(parent)) {
			data["fix"] = "set create_dirs=true or create the parent directory first";
			return write_failure("not_found", "parent directory does not exist", data);
		}
	}

	TextFile before;
	bool before_exists = false;
	bool before_bom = false;
	bool before_editor_unsaved = false;
	String editor_text;
	if (read_open_script_text(resolved.logical, editor_text, before_editor_unsaved)) {
		before_exists = true;
		before.text = editor_text;
		if (exists) {
			String bom_code;
			String bom_message;
			TextFile disk_before;
			if (read_text_file(resolved.absolute, kMaxWriteBytes, disk_before, bom_code, bom_message)) {
				before_bom = disk_before.bom;
			}
		}
		data["from_editor"] = true;
		data["editor_unsaved"] = before_editor_unsaved;
	} else if (exists) {
		String read_code;
		String read_message;
		if (!read_text_file(resolved.absolute, kMaxWriteBytes, before, read_code, read_message)) {
			data["reason"] = read_message;
			data["fix"] = "binary or oversized files cannot be replaced by workspace.write";
			return write_failure("precondition_failed", "existing file is not replaceable text", data);
		}
		before_exists = true;
		before_bom = before.bom;
	}

	if (p_ctx.dry_run) {
		return ToolResult::success(data);
	}

	String validation_error;
	if (!workspace_util::validate_structured_resource(resolved.logical, content, validation_error)) {
		data["reason"] = validation_error;
		data["fix"] = "fix the syntax error and retry; this write did not land";
		return write_failure("invalid_resource", validation_error, data);
	}

	// Chat-initiated script writes land directly through the ScriptEditor instead
	// of waiting in the review overlay, so the code appears as soon as the write
	// is approved. Explicit RPC callers that ask for stage_writes keep the staged
	// contract (g292).
	const bool direct_chat_script = is_script_text_path(resolved.logical) && !p_ctx.chat_id.is_empty();
	if (p_ctx.stage_writes && !direct_chat_script && p_ctx.host != nullptr && !p_ctx.session_id.is_empty()) {
		String stage_error;
		if (!p_ctx.host->stage_text_file(p_ctx.session_id, resolved.logical, resolved.absolute,
					before_exists ? before.text : String(), before_exists, before_bom, content, true, false, stage_error)) {
			data["reason"] = stage_error;
			return write_failure("write_failed", stage_error, data);
		}
		data["staged"] = true;
		data["written"] = false;
		// G292: naming the way out inline. Before this, the model saw
		// written=false and had no tool that could apply the overlay, so it
		// hunted the dock for a 保留 button and burned its whole step budget.
		data["pending"] = p_ctx.host->list_staged_files(p_ctx.session_id).size();
		data["next"] = "call changes.keep to write the staged files to disk (changes.revert discards them)";
		return ToolResult::success(data);
	}

	String error_message;
	const bool wants_script_editor = is_script_text_path(resolved.logical);
	bool wrote_via_editor = false;
	String write_code;
	if (!write_script_text_file(resolved.logical, resolved.absolute, content, before_exists && before_bom,
				wrote_via_editor, write_code, error_message)) {
		data["reason"] = error_message;
		if (wants_script_editor) {
			data["fix"] = "save or resolve the script editor tab, then retry the write";
		}
		return write_failure("write_failed", error_message, data);
	}
	// Direct writes have no staged review transaction. Keep the operation
	// self-contained and report the real on-disk result.
	data["staged"] = false;
	data["written"] = true;
	// The bytes went straight to disk, so the editor filesystem has not seen
	// them: without this the next resource.query answers not_found for the
	// file the model just wrote.
	Vector<String> written_paths;
	written_paths.push_back(resolved.logical);
	workspace_util::refresh_engine_files(written_paths);
	if (wrote_via_editor) {
		data["editor_sync"] = "script_buffer";
		return ToolResult::success(data);
	}
	if (wants_script_editor && ensure_open_script_text(resolved.logical)) {
		// New scripts had no pre-write resource to open; show them now that the
		// file exists on disk and the filesystem cache was refreshed.
		data["editor_sync"] = "script_editor";
		flash_open_script_text(resolved.logical);
	}
	// A scene written on disk while its tab is open leaves the tree, viewport and
	// inspector on the old structure. Reloading the tab here is what makes the
	// agent's work appear in the editor instead of only in the file tree.
	const String scene_sync = workspace_util::sync_scene_after_write(resolved.logical);
	if (!scene_sync.is_empty()) {
		data["scene_sync"] = scene_sync;
	}
	return ToolResult::success(data);
}

} // namespace agent
