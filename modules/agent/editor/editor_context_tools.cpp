#include "editor/editor_context_tools.h"

#include "agent_host.h"
#include "workspace/workspace_util.h"

#ifdef TOOLS_ENABLED
#include "editor/editor_interface.h"
#include "editor/file_system/editor_file_system.h"
#include "editor/gui/code_editor.h"
#include "editor/script/script_editor_base.h"
#include "editor/script/script_editor_plugin.h"
#include "core/object/script_language.h"
#include "scene/gui/code_edit.h"
#include "scene/main/node.h"
#endif

namespace agent {

namespace {

#ifdef TOOLS_ENABLED

bool _is_scene_path(const String &p_path) {
	const String extension = p_path.get_extension().to_lower();
	return extension == "tscn" || extension == "scn";
}

ToolResult _editor_unavailable() {
	return ToolResult::failure("precondition_failed", "EditorInterface is not available");
}

ToolResult _confirmation_required(const String &p_request, const Dictionary &p_preview) {
	Dictionary data = p_preview;
	data["confirm_request"] = p_request;
	return ToolResult::failure("confirmation_required", "this action changes editor state; confirm to continue", data);
}

Dictionary _scene_info(const String &p_path, const String &p_current, const PackedStringArray &p_unsaved) {
	Dictionary info;
	info["path"] = p_path;
	info["name"] = p_path.is_empty() ? String("untitled") : p_path.get_file().get_basename();
	info["dirty"] = p_unsaved.has(p_path);
	info["current"] = p_path == p_current;
	return info;
}

void _collect_import_state(EditorFileSystemDirectory *p_dir, int &r_files, int &r_invalid, Array &r_invalid_paths, int p_depth) {
	if (p_dir == nullptr || p_depth > 12 || r_files > 20000) {
		return;
	}
	const int file_count = p_dir->get_file_count();
	r_files += file_count;
	for (int i = 0; i < file_count; i++) {
		if (r_files > 20000) {
			break;
		}
		if (!p_dir->get_file_import_is_valid(i)) {
			r_invalid++;
			if (r_invalid_paths.size() < 64) {
				r_invalid_paths.push_back(p_dir->get_file_path(i));
			}
		}
	}
	const int subdir_count = p_dir->get_subdir_count();
	for (int i = 0; i < subdir_count; i++) {
		_collect_import_state(p_dir->get_subdir(i), r_files, r_invalid, r_invalid_paths, p_depth + 1);
	}
}

#endif

} // namespace

ToolResult tool_editor_scene_tabs(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	if (!p_ctx.host->is_editor()) {
		return ToolResult::failure("unsupported", "editor.scene_tabs is only available in the editor process");
	}
	EditorInterface *ei = EditorInterface::get_singleton();
	if (ei == nullptr) {
		return _editor_unavailable();
	}

	const String action = String(p_ctx.args.get("action", String("list"))).strip_edges().to_lower();
	const PackedStringArray open_scenes = ei->get_open_scenes();
	const PackedStringArray unsaved = ei->get_unsaved_scenes();
	Node *edited_root = ei->get_edited_scene_root();
	const String current = edited_root != nullptr ? edited_root->get_scene_file_path() : String();

	if (action.is_empty() || action == "list" || action == "state") {
		Array scenes;
		for (int i = 0; i < open_scenes.size(); i++) {
			scenes.push_back(_scene_info(open_scenes[i], current, unsaved));
		}
		Dictionary data;
		data["scenes"] = scenes;
		data["current"] = current;
		data["unsaved"] = unsaved;
		data["count"] = open_scenes.size();
		return ToolResult::success(data);
	}

	if (action == "activate" || action == "open") {
		const String given = String(p_ctx.args.get("path", String())).strip_edges();
		if (given.is_empty()) {
			Dictionary data;
			data["param"] = "path";
			return ToolResult::failure("invalid_params", "editor.scene_tabs activate needs a path", data);
		}
		const PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(given);
		if (!resolved.ok || !resolved.logical.begins_with("res://") || !_is_scene_path(resolved.logical)) {
			Dictionary data;
			data["path"] = given;
			data["reason"] = resolved.error_message;
			return ToolResult::failure("path_denied", "activate needs a project scene path", data);
		}
		if (!workspace_util::file_exists(resolved.absolute)) {
			Dictionary data;
			data["path"] = resolved.logical;
			return ToolResult::failure("not_found", "scene does not exist", data);
		}
		Dictionary data;
		data["path"] = resolved.logical;
		data["was_open"] = open_scenes.has(resolved.logical);
		if (p_ctx.dry_run) {
			data["applied"] = false;
			data["status"] = "dry_run";
			return ToolResult::success(data);
		}
		ei->open_scene_from_path(resolved.logical);
		data["applied"] = true;
		return ToolResult::success(data);
	}

	if (action == "save") {
		const String target = String(p_ctx.args.get("target", String("current"))).strip_edges().to_lower();
		if (target != "current" && target != "all") {
			Dictionary data;
			data["target"] = target;
			return ToolResult::failure("invalid_params", "target must be current or all", data);
		}
		Dictionary preview;
		preview["target"] = target;
		preview["current"] = current;
		preview["unsaved"] = unsaved;
		if (p_ctx.dry_run) {
			preview["applied"] = false;
			preview["status"] = "dry_run";
			return ToolResult::success(preview);
		}
		if (!p_ctx.confirmed) {
			return _confirmation_required(target == "all" ? String("save all open scenes") : String("save the current scene"), preview);
		}
		if (target == "all") {
			ei->save_all_scenes();
			preview["saved"] = "all";
		} else {
			if (current.is_empty()) {
				return ToolResult::failure("no_scene", "there is no current scene to save", preview);
			}
			const Error err = ei->save_scene();
			if (err != OK) {
				return ToolResult::failure("save_failed", "save_scene failed", preview);
			}
			preview["saved"] = current;
		}
		preview["applied"] = true;
		return ToolResult::success(preview);
	}

	if (action == "close") {
		Dictionary preview;
		preview["current"] = current;
		preview["unsaved"] = unsaved;
		if (current.is_empty()) {
			return ToolResult::failure("no_scene", "there is no current scene to close", preview);
		}
		if (unsaved.size() > 0) {
			preview["fix"] = "save all scenes before closing; close would otherwise raise a modal save prompt";
			return ToolResult::failure("unsaved_scenes", "refusing to close while scenes have unsaved changes", preview);
		}
		if (p_ctx.dry_run) {
			preview["applied"] = false;
			preview["status"] = "dry_run";
			return ToolResult::success(preview);
		}
		if (!p_ctx.confirmed) {
			return _confirmation_required("close the current scene", preview);
		}
		const Error err = ei->close_scene();
		if (err != OK) {
			return ToolResult::failure("close_failed", "close_scene failed or was cancelled", preview);
		}
		preview["applied"] = true;
		return ToolResult::success(preview);
	}

	Dictionary data;
	data["action"] = action;
	Array supported;
	supported.push_back("list");
	supported.push_back("activate");
	supported.push_back("save");
	supported.push_back("close");
	data["supported"] = supported;
	return ToolResult::failure("unsupported", "unknown editor.scene_tabs action", data);
#else
	return ToolResult::failure("unsupported", "editor tools are only available in editor builds");
#endif
}

ToolResult tool_editor_script_state(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	if (!p_ctx.host->is_editor()) {
		return ToolResult::failure("unsupported", "editor.script_state is only available in the editor process");
	}
	EditorInterface *ei = EditorInterface::get_singleton();
	if (ei == nullptr) {
		return _editor_unavailable();
	}
	ScriptEditor *script_editor = ei->get_script_editor();
	if (script_editor == nullptr) {
		return ToolResult::failure("precondition_failed", "the script editor is not available");
	}

	ScriptEditorBase *current_editor = script_editor->get_current_editor();
	Ref<Resource> edited = current_editor != nullptr ? current_editor->get_edited_resource() : Ref<Resource>();
	const String current_path = edited.is_valid() ? edited->get_path() : String();

	Dictionary data;
	data["current"] = current_path;
	if (current_editor != nullptr) {
		Control *base_editor = current_editor->get_base_editor();
		CodeEdit *text_editor = Object::cast_to<CodeEdit>(base_editor);
		if (text_editor != nullptr) {
			data["caret_line"] = text_editor->get_caret_line(0) + 1;
			data["caret_column"] = text_editor->get_caret_column(0) + 1;
			data["has_selection"] = text_editor->has_selection(0);
			data["selection_from_line"] = text_editor->get_selection_from_line(0) + 1;
			data["selection_from_column"] = text_editor->get_selection_from_column(0) + 1;
			data["selection_to_line"] = text_editor->get_selection_to_line(0) + 1;
			data["selection_to_column"] = text_editor->get_selection_to_column(0) + 1;
		}
	}

	Array open_scripts;
	const Vector<Ref<Script>> scripts = script_editor->get_open_scripts();
	for (int i = 0; i < scripts.size(); i++) {
		if (scripts[i].is_valid()) {
			open_scripts.push_back(scripts[i]->get_path());
		}
	}
	data["open_scripts"] = open_scripts;
	data["count"] = open_scripts.size();
	return ToolResult::success(data);
#else
	return ToolResult::failure("unsupported", "editor tools are only available in editor builds");
#endif
}

ToolResult tool_resource_import_queue(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	if (!p_ctx.host->is_editor()) {
		return ToolResult::failure("unsupported", "resource.import_queue is only available in the editor process");
	}
	EditorInterface *ei = EditorInterface::get_singleton();
	if (ei == nullptr) {
		return _editor_unavailable();
	}
	EditorFileSystem *fs = ei->get_resource_filesystem();
	if (fs == nullptr) {
		return ToolResult::failure("precondition_failed", "the resource filesystem is not available");
	}

	const String action = String(p_ctx.args.get("action", String("state"))).strip_edges().to_lower();
	if (action.is_empty() || action == "state" || action == "list") {
		int files = 0;
		int invalid = 0;
		Array invalid_paths;
		_collect_import_state(fs->get_filesystem(), files, invalid, invalid_paths, 0);
		Dictionary data;
		data["scanning"] = fs->is_scanning();
		data["importing"] = fs->is_importing();
		data["progress"] = fs->get_scanning_progress();
		data["tracked_files"] = files;
		data["invalid_imports"] = invalid;
		data["invalid_import_samples"] = invalid_paths;
		return ToolResult::success(data);
	}

	if (action == "scan") {
		const String mode = String(p_ctx.args.get("mode", String("full"))).strip_edges().to_lower();
		if (mode != "full" && mode != "changes") {
			Dictionary data;
			data["mode"] = mode;
			return ToolResult::failure("invalid_params", "mode must be full or changes", data);
		}
		Dictionary preview;
		preview["mode"] = mode;
		if (p_ctx.dry_run) {
			preview["applied"] = false;
			preview["status"] = "dry_run";
			return ToolResult::success(preview);
		}
		if (!p_ctx.confirmed) {
			return _confirmation_required(mode == "changes" ? String("scan project changes") : String("rescan all project files"), preview);
		}
		if (mode == "changes") {
			fs->scan_changes();
		} else {
			fs->scan();
		}
		preview["applied"] = true;
		return ToolResult::success(preview);
	}

	if (action == "reimport") {
		Array paths = p_ctx.args.get("paths", Array());
		if (paths.is_empty()) {
			Dictionary data;
			data["param"] = "paths";
			return ToolResult::failure("invalid_params", "reimport needs one or more project paths", data);
		}
		Vector<String> resolved_paths;
		Array logical_paths;
		for (int i = 0; i < paths.size(); i++) {
			const String given = String(paths[i]).strip_edges();
			const PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(given);
			if (!resolved.ok || !resolved.logical.begins_with("res://")) {
				Dictionary data;
				data["path"] = given;
				data["reason"] = resolved.error_message;
				return ToolResult::failure("path_denied", "reimport only accepts project paths", data);
			}
			resolved_paths.push_back(resolved.logical);
			logical_paths.push_back(resolved.logical);
		}
		Dictionary preview;
		preview["paths"] = logical_paths;
		if (p_ctx.dry_run) {
			preview["applied"] = false;
			preview["status"] = "dry_run";
			return ToolResult::success(preview);
		}
		if (!p_ctx.confirmed) {
			return _confirmation_required(vformat("reimport %d project file(s)", resolved_paths.size()), preview);
		}
		fs->reimport_files(resolved_paths);
		preview["applied"] = true;
		return ToolResult::success(preview);
	}

	Dictionary data;
	data["action"] = action;
	Array supported;
	supported.push_back("state");
	supported.push_back("scan");
	supported.push_back("reimport");
	data["supported"] = supported;
	return ToolResult::failure("unsupported", "unknown resource.import_queue action", data);
#else
	return ToolResult::failure("unsupported", "editor tools are only available in editor builds");
#endif
}

ToolResult tool_editor_run_state(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	if (!p_ctx.host->is_editor()) {
		return ToolResult::failure("unsupported", "editor.run_state is only available in the editor process");
	}
	EditorInterface *ei = EditorInterface::get_singleton();
	if (ei == nullptr) {
		return _editor_unavailable();
	}

	const String action = String(p_ctx.args.get("action", String("state"))).strip_edges().to_lower();
	if (action.is_empty() || action == "state") {
		Dictionary data;
		data["playing"] = ei->is_playing_scene();
		data["scene"] = ei->get_playing_scene();
		return ToolResult::success(data);
	}

	if (action == "play") {
		const String target = String(p_ctx.args.get("target", String("current"))).strip_edges().to_lower();
		if (target != "current" && target != "main" && target != "custom") {
			Dictionary data;
			data["target"] = target;
			return ToolResult::failure("invalid_params", "target must be current, main, or custom", data);
		}
		Dictionary preview;
		preview["target"] = target;
		if (target == "custom") {
			const String given = String(p_ctx.args.get("path", String())).strip_edges();
			if (given.is_empty()) {
				Dictionary data;
				data["param"] = "path";
				return ToolResult::failure("invalid_params", "custom play needs a scene path", data);
			}
			const PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(given);
			if (!resolved.ok || !resolved.logical.begins_with("res://") || !_is_scene_path(resolved.logical)) {
				Dictionary data;
				data["path"] = given;
				data["reason"] = resolved.error_message;
				return ToolResult::failure("path_denied", "custom play needs a project scene path", data);
			}
			preview["path"] = resolved.logical;
		}
		if (p_ctx.dry_run) {
			preview["applied"] = false;
			preview["status"] = "dry_run";
			return ToolResult::success(preview);
		}
		if (!p_ctx.confirmed) {
			const String request = target == "main" ? String("play the main scene") : target == "custom" ? String("play a custom scene") : String("play the current scene");
			return _confirmation_required(request, preview);
		}
		if (target == "main") {
			ei->play_main_scene();
		} else if (target == "custom") {
			ei->play_custom_scene(String(preview["path"]));
		} else {
			ei->play_current_scene();
		}
		preview["applied"] = true;
		return ToolResult::success(preview);
	}

	if (action == "stop") {
		Dictionary preview;
		preview["playing"] = ei->is_playing_scene();
		preview["scene"] = ei->get_playing_scene();
		if (p_ctx.dry_run) {
			preview["applied"] = false;
			preview["status"] = "dry_run";
			return ToolResult::success(preview);
		}
		if (!p_ctx.confirmed) {
			return _confirmation_required("stop the running scene", preview);
		}
		ei->stop_playing_scene();
		preview["applied"] = true;
		return ToolResult::success(preview);
	}

	Dictionary data;
	data["action"] = action;
	Array supported;
	supported.push_back("state");
	supported.push_back("play");
	supported.push_back("stop");
	data["supported"] = supported;
	return ToolResult::failure("unsupported", "unknown editor.run_state action", data);
#else
	return ToolResult::failure("unsupported", "editor tools are only available in editor builds");
#endif
}

} // namespace agent
