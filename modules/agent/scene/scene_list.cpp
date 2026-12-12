#include "scene/scene_list.h"

#include "agent_host.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/config/project_settings.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"
#include "scene/main/node.h"

#ifdef TOOLS_ENABLED
#include "editor/editor_interface.h"
#endif

namespace agent {

namespace {

#ifdef TOOLS_ENABLED

constexpr int SCENE_LIST_LIMIT = 400;

void _collect_scene_files(const String &p_dir, Vector<String> &r_out, int p_limit) {
	Ref<DirAccess> dir = DirAccess::open(p_dir);
	if (dir.is_null()) {
		return;
	}
	dir->list_dir_begin();
	String entry = dir->get_next();
	while (!entry.is_empty() && int(r_out.size()) < p_limit) {
		if (entry.begins_with(".")) {
			entry = dir->get_next();
			continue;
		}
		const String full = p_dir.path_join(entry);
		if (dir->current_is_dir()) {
			_collect_scene_files(full, r_out, p_limit);
		} else {
			const String extension = entry.get_extension().to_lower();
			if (extension == "tscn" || extension == "scn") {
				r_out.push_back(full);
			}
		}
		entry = dir->get_next();
	}
	dir->list_dir_end();
}

#endif

} // namespace

ToolResult tool_scene_list(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	if (!p_ctx.host->is_editor()) {
		return ToolResult::failure("unsupported", "scene.list is only available in the editor process");
	}
	EditorInterface *editor = EditorInterface::get_singleton();
	if (editor == nullptr) {
		return ToolResult::failure("precondition_failed", "the editor interface is not ready");
	}
	int limit = SCENE_LIST_LIMIT;
	if (p_ctx.args.has("limit")) {
		if (p_ctx.args["limit"].get_type() != Variant::INT) {
			Dictionary data;
			data["param"] = "limit";
			data["expected"] = "int";
			return ToolResult::failure("invalid_params", "limit must be an int", data);
		}
		limit = CLAMP(int(p_ctx.args["limit"]), 1, SCENE_LIST_LIMIT);
	}
	const bool include_unsaved = !p_ctx.args.has("include_unsaved") || bool(p_ctx.args["include_unsaved"]);

	Vector<String> found;
	_collect_scene_files("res://", found, limit);

	const PackedStringArray open_scenes = editor->get_open_scenes();
	const PackedStringArray unsaved_scenes = editor->get_unsaved_scenes();
	Node *edited_root = editor->get_edited_scene_root();
	const String edited_path = edited_root != nullptr ? edited_root->get_scene_file_path() : String();
	ProjectSettings *settings = ProjectSettings::get_singleton();
	const String main_scene = settings != nullptr
			? String(settings->get_setting("application/run/main_scene", Variant()))
			: String();

	Array scenes;
	for (int i = 0; i < found.size(); i++) {
		const String path = found[i];
		Dictionary row;
		row["path"] = path;
		row["file"] = path.get_file();
		row["open"] = open_scenes.has(path) || edited_path == path;
		row["unsaved"] = unsaved_scenes.has(path);
		row["main"] = main_scene == path;
		scenes.push_back(row);
	}

	Array open_list;
	for (int i = 0; i < open_scenes.size(); i++) {
		if (!open_scenes[i].is_empty()) {
			open_list.push_back(open_scenes[i]);
		}
	}
	Array unsaved_list;
	if (include_unsaved) {
		for (int i = 0; i < unsaved_scenes.size(); i++) {
			if (!unsaved_scenes[i].is_empty()) {
				unsaved_list.push_back(unsaved_scenes[i]);
			}
		}
	}

	Dictionary data;
	data["scenes"] = scenes;
	data["count"] = int(scenes.size());
	data["limit"] = limit;
	data["truncated"] = int(found.size()) >= limit;
	data["main_scene"] = main_scene;
	data["main_scene_exists"] = main_scene.is_empty() ? false : FileAccess::exists(main_scene);
	data["edited_scene"] = edited_path;
	data["open_scenes"] = open_list;
	data["unsaved_scenes"] = unsaved_list;
	return ToolResult::success(data);
#else
	return ToolResult::failure("unsupported", "scene.list is only available in an editor build");
#endif
}

} // namespace agent
