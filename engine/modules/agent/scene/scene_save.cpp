#include "scene/scene_save.h"

#include "agent_host.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "scene/main/node.h"
#include "scene/scene_query.h"

#ifdef TOOLS_ENABLED
#include "editor/editor_interface.h"
#include "editor/editor_node.h"
#include "editor/file_system/editor_file_system.h"
#endif

namespace agent {

namespace {

ToolResult scene_save_failure(const String &p_code, const String &p_message, const Dictionary &p_data = Dictionary()) {
	return ToolResult::failure(p_code, p_message, p_data);
}

bool is_scene_path(const String &p_path) {
	return p_path.ends_with(".tscn") || p_path.ends_with(".scn");
}

bool restore_file(const String &p_absolute, bool p_had_file, const Vector<uint8_t> &p_old_bytes) {
	if (p_had_file) {
		Ref<FileAccess> file = FileAccess::open(p_absolute, FileAccess::WRITE);
		if (file.is_null()) {
			return false;
		}
		file->store_buffer(p_old_bytes.ptr(), p_old_bytes.size());
		return true;
	}
	if (!FileAccess::exists(p_absolute)) {
		return true;
	}
	return DirAccess::remove_absolute(p_absolute) == OK;
}

} // namespace

ToolResult tool_scene_save(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	if (EditorNode::get_singleton() == nullptr) {
		return scene_save_failure("precondition_failed", "scene.save requires an editor process");
	}
	EditorInterface *ei = EditorInterface::get_singleton();
	if (ei == nullptr) {
		return scene_save_failure("precondition_failed", "EditorInterface is not available");
	}

	Node *root = ei->get_edited_scene_root();
	if (root == nullptr) {
		Dictionary data;
		data["fix"] = "open a scene first with scene.open";
		return scene_save_failure("precondition_failed", "there is no edited scene to save", data);
	}

	const String requested_text = p_ctx.args.has("path") ? String(p_ctx.args["path"]) : String();
	const bool overwrite = p_ctx.args.has("overwrite") && bool(p_ctx.args["overwrite"]);
	const bool with_preview = p_ctx.args.has("with_preview") && bool(p_ctx.args["with_preview"]);
	const String current_path = root->get_scene_file_path();

	String logical = current_path;
	if (!requested_text.is_empty()) {
		if (!requested_text.begins_with("res://") || requested_text.contains("..") || requested_text.contains("\\")) {
			Dictionary data;
			data["path"] = requested_text;
			data["reason"] = "not_res_path";
			return scene_save_failure("path_denied", "scene.save only accepts paths inside res://", data);
		}
		if (!is_scene_path(requested_text)) {
			Dictionary data;
			data["path"] = requested_text;
			data["reason"] = "not_scene_extension";
			return scene_save_failure("path_denied", "scene.save only accepts .tscn or .scn files", data);
		}
		const PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(requested_text);
		if (!resolved.ok || !resolved.logical.begins_with("res://")) {
			Dictionary data;
			data["path"] = requested_text;
			data["reason"] = resolved.error_message;
			return scene_save_failure(resolved.ok ? "path_denied" : resolved.error_code, "scene save path is not allowed", data);
		}
		logical = resolved.logical;
	}

	if (logical.is_empty()) {
		Dictionary data;
		data["fix"] = "pass path when the edited scene has no file path yet";
		return scene_save_failure("precondition_failed", "the edited scene has no save path", data);
	}

	const PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(logical);
	if (!resolved.ok || !resolved.logical.begins_with("res://")) {
		Dictionary data;
		data["path"] = logical;
		data["reason"] = resolved.error_message;
		return scene_save_failure(resolved.ok ? "path_denied" : resolved.error_code, "scene save path is not allowed", data);
	}
	logical = resolved.logical;

	const bool same_as_current = logical == current_path;
	const bool exists = FileAccess::exists(resolved.absolute);
	const PackedStringArray open_scenes = ei->get_open_scenes();
	const PackedStringArray unsaved_scenes = ei->get_unsaved_scenes();
	const bool dirty_before = current_path.is_empty() ? false : unsaved_scenes.has(current_path);
	const bool target_unsaved = !same_as_current && open_scenes.has(logical) && unsaved_scenes.has(logical);

	if (target_unsaved) {
		Array scenes;
		for (int i = 0; i < unsaved_scenes.size(); i++) {
			scenes.push_back(unsaved_scenes[i]);
		}
		Dictionary data;
		data["path"] = logical;
		data["reason"] = "target_scene_unsaved";
		data["unsaved_scenes"] = scenes;
		data["fix"] = "save that scene first, or choose another path";
		return scene_save_failure("conflict", "the target scene has unsaved changes", data);
	}
	if (!same_as_current && exists && !overwrite) {
		Dictionary data;
		data["path"] = logical;
		data["exists"] = true;
		data["fix"] = "pass overwrite=true after confirming the replacement";
		return scene_save_failure("precondition_failed", "target scene already exists", data);
	}

	Dictionary data;
	data["path"] = logical;
	data["current_path"] = current_path;
	data["exists"] = exists;
	data["overwrite"] = overwrite;
	data["with_preview"] = with_preview;
	data["dirty_before"] = dirty_before;
	data["changed_path"] = !same_as_current;
	data["applied"] = false;
	data["dry_run"] = p_ctx.dry_run;
	if (p_ctx.dry_run) {
		data["would_save"] = true;
		if (exists) {
			data["bytes"] = FileAccess::get_size(resolved.absolute);
		}
		return ToolResult::success(data);
	}

	Vector<uint8_t> old_bytes;
	if (exists) {
		Error read_error = OK;
		old_bytes = FileAccess::get_file_as_bytes(resolved.absolute, &read_error);
		if (read_error != OK) {
			Dictionary fail;
			fail["path"] = logical;
			fail["error"] = int(read_error);
			fail["fix"] = "make the target scene readable before saving over it";
			return scene_save_failure("write_failed", "could not snapshot the target scene", fail);
		}
		Ref<FileAccess> probe = FileAccess::open(resolved.absolute, FileAccess::READ_WRITE);
		if (probe.is_null()) {
			Dictionary fail;
			fail["path"] = logical;
			fail["fix"] = "remove the read-only flag or choose another path";
			return scene_save_failure("precondition_failed", "target scene is not writable", fail);
		}
	} else {
		const String parent = resolved.absolute.get_base_dir();
		if (!DirAccess::dir_exists_absolute(parent)) {
			Dictionary fail;
			fail["path"] = logical;
			fail["fix"] = "create the target directory first";
			return scene_save_failure("precondition_failed", "target directory does not exist", fail);
		}
	}

	Error save_error = OK;
	if (same_as_current) {
		save_error = ei->save_scene();
	} else {
		// save_scene_as() returns void and can fail after logging an editor
		// warning. Verify both the file and the edited scene identity below
		// instead of trusting the call.
		ei->save_scene_as(logical, with_preview);
	}

	Node *after_root = ei->get_edited_scene_root();
	const String after_path = after_root != nullptr ? after_root->get_scene_file_path() : String();
	const bool saved = save_error == OK && FileAccess::exists(resolved.absolute) && after_path == logical;
	if (!saved) {
		const bool restored = restore_file(resolved.absolute, exists, old_bytes);
		Dictionary fail;
		fail["path"] = logical;
		fail["current_path"] = current_path;
		fail["error"] = int(save_error);
		fail["file_exists"] = FileAccess::exists(resolved.absolute);
		fail["edited_path"] = after_path;
		fail["restored"] = restored;
		if (!restored) {
			fail["restore_failed"] = true;
		}
		fail["fix"] = "check that the target is writable and that the scene is still valid";
		return scene_save_failure("write_failed", "scene could not be saved", fail);
	}

	if (EditorFileSystem *file_system = EditorFileSystem::get_singleton()) {
		file_system->update_file(logical);
	}
	invalidate_scene_cache(logical);

	Node *saved_root = ei->get_edited_scene_root();
	data["applied"] = true;
	data["saved"] = true;
	data["bytes"] = FileAccess::get_size(resolved.absolute);
	data["sha256"] = FileAccess::get_sha256(resolved.absolute);
	if (saved_root != nullptr) {
		data["root"] = "/root/" + String(saved_root->get_name());
		data["root_name"] = String(saved_root->get_name());
	}
	data["dirty_after"] = ei->get_unsaved_scenes().has(logical);
	data["edited_path"] = after_path;
	return ToolResult::success(data);
#else
	return scene_save_failure("unsupported", "scene.save requires an editor build");
#endif
}

} // namespace agent
