#include "scene/scene_open.h"

#include "agent_host.h"
#include "core/io/resource_loader.h"
#include "core/variant/array.h"
#include "scene/main/node.h"

#ifdef TOOLS_ENABLED
#include "editor/editor_interface.h"
#include "editor/editor_node.h"
#endif

namespace agent {

namespace {

ToolResult scene_open_failure(const String &p_code, const String &p_message, const Dictionary &p_data = Dictionary()) {
	return ToolResult::failure(p_code, p_message, p_data);
}

bool is_scene_path(const String &p_path) {
	return p_path.ends_with(".tscn") || p_path.ends_with(".scn");
}

} // namespace

ToolResult tool_scene_open(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	if (EditorNode::get_singleton() == nullptr) {
		return scene_open_failure("precondition_failed", "scene.open requires an editor process");
	}
	EditorInterface *ei = EditorInterface::get_singleton();
	if (ei == nullptr) {
		return scene_open_failure("precondition_failed", "EditorInterface is not available");
	}

	const String path = p_ctx.args.has("path") ? String(p_ctx.args["path"]) : String();
	if (path.is_empty()) {
		Dictionary data;
		data["param"] = "path";
		data["expected"] = "res:// path to a .tscn or .scn file";
		return scene_open_failure("invalid_params", "scene.open needs a path", data);
	}
	if (!path.begins_with("res://") || path.contains("..") || path.contains("\\")) {
		Dictionary data;
		data["path"] = path;
		data["reason"] = "not_res_path";
		return scene_open_failure("path_denied", "scene.open only accepts paths inside res://", data);
	}
	if (!is_scene_path(path)) {
		Dictionary data;
		data["path"] = path;
		data["reason"] = "not_scene_extension";
		return scene_open_failure("path_denied", "scene.open only accepts .tscn or .scn files", data);
	}

	const PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(path);
	if (!resolved.ok || !resolved.logical.begins_with("res://")) {
		Dictionary data;
		data["path"] = path;
		data["reason"] = resolved.error_message;
		return scene_open_failure(resolved.ok ? "path_denied" : resolved.error_code, "scene path is not allowed", data);
	}
	if (!ResourceLoader::exists(resolved.logical)) {
		Dictionary data;
		data["path"] = resolved.logical;
		data["fix"] = "check the scene path; it must exist in the project";
		return scene_open_failure("not_found", "scene file does not exist", data);
	}

	const bool reload = p_ctx.args.has("reload") && bool(p_ctx.args["reload"]);
	const PackedStringArray open_scenes = ei->get_open_scenes();
	const PackedStringArray unsaved_scenes = ei->get_unsaved_scenes();
	Node *edited_before = ei->get_edited_scene_root();
	const bool currently_edited = edited_before != nullptr && edited_before->get_scene_file_path() == resolved.logical;
	// get_open_scenes() can lag one editor frame behind save_scene_as(); the
	// edited root is authoritative for "this scene is already open".
	const bool currently_open = open_scenes.has(resolved.logical) || currently_edited;
	const bool dirty = unsaved_scenes.has(resolved.logical);

	if (reload && currently_open && dirty) {
		Array scenes;
		for (int i = 0; i < unsaved_scenes.size(); i++) {
			scenes.push_back(unsaved_scenes[i]);
		}
		Dictionary data;
		data["path"] = resolved.logical;
		data["reason"] = "unsaved_scene";
		data["unsaved_scenes"] = scenes;
		data["fix"] = "save the scene first, or call scene.open with reload=false";
		return scene_open_failure("conflict", "reload would discard unsaved scene changes", data);
	}

	Dictionary data;
	data["path"] = resolved.logical;
	data["currently_open"] = currently_open;
	data["currently_edited"] = currently_edited;
	data["dirty"] = dirty;
	data["reload"] = reload;
	data["would_open"] = !currently_edited;
	data["would_reload"] = reload && currently_open;
	data["applied"] = false;
	data["dry_run"] = p_ctx.dry_run;
	if (p_ctx.dry_run) {
		data["status"] = "dry_run";
		return ToolResult::success(data);
	}

	if (reload && currently_open) {
		ei->reload_scene_from_path(resolved.logical);
		data["action"] = "reloaded";
	} else if (currently_edited) {
		data["action"] = "already_open";
	} else {
		ei->open_scene_from_path(resolved.logical);
		data["action"] = currently_open ? "activated" : "opened";
	}

	// Opening is queued by the editor. Report a ready root only when the edited
	// scene is already the requested one; otherwise "loading" is the truthful
	// state and the caller should query again after a frame.
	Node *root = ei->get_edited_scene_root();
	const String edited_path = root != nullptr ? root->get_scene_file_path() : String();
	const bool ready = root != nullptr && edited_path == resolved.logical;
	data["status"] = ready ? "ready" : "loading";
	data["applied"] = ready;
	data["changed"] = reload || !currently_edited;
	if (ready) {
		data["root"] = "/root/" + String(root->get_name());
		data["root_name"] = String(root->get_name());
	}
	ToolResult result = ToolResult::success(data);
	result.undo_seq = 0;
	return result;
#else
	return scene_open_failure("unsupported", "scene.open requires an editor build");
#endif
}

} // namespace agent
