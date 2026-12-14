#include "visual/editor_presentation.h"

#include "core/config/engine.h"
#include "core/io/resource_loader.h"
#include "core/object/script_language.h"
#include "core/variant/variant.h"
#include "scene/main/node.h"

#ifdef TOOLS_ENABLED
#include "editor/file_system/editor_file_system.h"
#include "editor/editor_interface.h"
#include "editor/editor_node.h"
#include "editor/gui/editor_bottom_panel.h"
#endif

namespace agent {
namespace EditorPresentation {

namespace {

Dictionary _action(const String &p_kind, const String &p_target, bool p_ok, const String &p_error = String()) {
	Dictionary item;
	item["kind"] = p_kind;
	item["target"] = p_target;
	item["ok"] = p_ok;
	if (!p_error.is_empty()) {
		item["error"] = p_error;
	}
	return item;
}

String _string(const Dictionary &p_values, const char *p_key, const String &p_fallback = String()) {
	const Variant value = p_values.get(p_key, Variant());
	return value.get_type() == Variant::STRING ? String(value) : p_fallback;
}

} // namespace

Array apply(const String &p_tool, const Dictionary &p_args, const Dictionary &p_result) {
	Array actions;
#ifdef TOOLS_ENABLED
	const Variant ok_value = p_result.get("ok", Variant());
	if (ok_value.get_type() != Variant::BOOL || !bool(ok_value)) {
		return actions;
	}
	EditorInterface *editor = EditorInterface::get_singleton();
	if (editor == nullptr) {
		return actions;
	}
	// A game process built from this editor binary still has the EditorInterface
	// singleton registered, but no EditorNode behind it: get_edited_scene_root()
	// and the setting/export dialogs dereference a null editor. Nothing on screen
	// belongs to the user here either, so no presentation is the correct answer.
	const Engine *engine = Engine::get_singleton();
	if (engine != nullptr && !engine->is_editor_hint()) {
		return actions;
	}
	const Dictionary data = p_result.get("data", Dictionary());

	// Scene tools: the tab must already show the scene, and the node that just
	// changed must be the one highlighted with its properties in the inspector.
	if (p_tool.begins_with("scene.") || p_tool == "tilemap.mutate" || p_tool == "gridmap.mutate") {
		const String focus = _string(data, "editor_focus");
		Node *root = editor->get_edited_scene_root();
		if (!focus.is_empty() && root != nullptr) {
			Node *node = root->get_node_or_null(NodePath(focus));
			if (node != nullptr) {
				editor->edit_node(node);
				actions.push_back(_action("node_select", focus, true));
			} else {
				actions.push_back(_action("node_select", focus, false, "node not found under the edited scene"));
			}
		}
		const String scene_path = _string(p_args, "scene_path");
		if (!scene_path.is_empty()) {
			actions.push_back(_action("scene_open", scene_path, true));
		}
	}

	// Main screens, dock tabs and raw UI automation move whole panels rather than
	// a scene node, but they are the most visible thing the user can watch happen,
	// so they belong in the same action stream as the scene edits.
	if (p_tool == "editor.view") {
		const String action = _string(p_args, "action");
		const String current = _string(data, "current", _string(data, "main_screen"));
		if (action == "main_screen" && !current.is_empty()) {
			const Variant changed = data.get("changed", Variant(true));
			actions.push_back(_action("screen_switch", current,
					changed.get_type() == Variant::BOOL ? bool(changed) : true));
		}
	}
	if (p_tool == "editor.ui_edit" || p_tool == "editor.ui_act") {
		const String action = _string(p_args, "action", "press");
		const String label = _string(data, "selected_text", _string(p_args, "value", _string(p_args, "target")));
		actions.push_back(_action(action == "press" ? "button_press" : "control_edit", label, true));
	}
	if (p_tool == "editor.open") {
		const String path = _string(p_args, "path");
		if (!path.is_empty()) {
			actions.push_back(_action("file_open", path, true));
		}
	}
	if (p_tool == "editor.selection") {
		const Variant picked = data.get("nodes", Variant());
		if (picked.get_type() == Variant::ARRAY) {
			const Array paths = picked;
			if (!paths.is_empty()) {
				actions.push_back(_action("selection", String(paths[0]), true));
			}
		}
	}
	if (p_tool == "editor.undo") {
		const String status = _string(data, "status", "ok");
		actions.push_back(_action("history_step", status, true));
	}

	// Backend settings: project settings live in a dialog, not in the scene tree,
	// so a write that only touches project.godot is invisible unless the dialog is
	// brought up on the exact key that changed.
	if (p_tool == "project.setting" || p_tool == "project.input" || p_tool == "project.autoload" ||
			p_tool == "engine.settings") {
		const String scope = _string(p_args, "scope", "project");
		const String key = _string(p_args, "setting", _string(p_args, "path", _string(p_args, "action_name")));
		if (!key.is_empty() && (p_tool != "engine.settings" || scope == "project")) {
			EditorNode::get_singleton()->open_setting_override(key);
			actions.push_back(_action("project_settings", key, true));
		}
	}

	// Backend runs print into the bottom docks. A build or test that only writes
	// into a buffer looks like nothing happened, so the dock it reports into is
	// brought forward at the same time.
	if (p_tool == "engine.build" || p_tool == "test.run" || p_tool == "script.run" ||
			p_tool == "debug.control" || p_tool == "logs.query") {
		EditorBottomPanel *panel = EditorNode::get_bottom_panel();
		if (panel != nullptr) {
			const String wanted = p_tool == "debug.control" ? String("Debugger") : String("Output");
			for (int i = 0; i < panel->get_tab_count(); i++) {
				if (String(panel->get_tab_title(i)).strip_edges() == wanted) {
					panel->set_current_tab(i);
					panel->show();
					actions.push_back(_action("dock_open", wanted, true));
					break;
				}
			}
		}
	}

	// Export: the dialog is where presets and output paths live, so it is shown
	// instead of leaving the run as an invisible file write.
	if (p_tool == "export.run" || p_tool == "export.preset") {
		const String preset = _string(p_args, "preset", _string(p_args, "name"));
		EditorNode::get_singleton()->open_export_dialog();
		actions.push_back(_action("export_dialog", preset, true));
	}

	// Imports and git restores change files without touching the open scene. The
	// file system dock has to rescan and the changed file has to be highlighted,
	// otherwise the run reads as "nothing happened" while the disk did change.
	if (p_tool == "resource.import_settings" || p_tool == "git.checkpoint" ||
			p_tool == "git.commit" || p_tool == "git.restore") {
		EditorFileSystem *file_system = EditorFileSystem::get_singleton();
		if (file_system != nullptr) {
			file_system->scan_changes();
			actions.push_back(_action("filesystem_rescan", "res://", true));
		}
		const String path = _string(data, "path", _string(p_args, "path"));
		if (!path.is_empty()) {
			editor->select_file(path);
			actions.push_back(_action("file_reveal", path, true));
		}
	}

	// Script and scene writes: the file must be open in the matching tab, not just
	// present on disk; a user reading the editor should see the new code.
	if (p_tool == "workspace.write" || p_tool == "workspace.apply_patch") {
		const String path = _string(p_args, "path");
		if (path.ends_with(".gd")) {
			Ref<Resource> loaded = ResourceLoader::load(path);
			Ref<Script> script = loaded;
			if (script.is_valid()) {
				// Switch the main screen first, then open the tab: `edit_script`'s
				// grab_focus is not enough here, the 2D/3D screen stays in front and
				// the script editor keeps showing its welcome page.
				editor->set_main_screen_editor("Script");
				editor->edit_script(script, -1, 0, true);
				actions.push_back(_action("script_open", path, true));
			} else {
				actions.push_back(_action("script_open", path, false, "script did not load"));
			}
		} else if (path.ends_with(".tscn")) {
			editor->select_file(path);
			actions.push_back(_action("file_reveal", path, true));
		}
	}

	// Generated assets and exports: reveal the file so the tree shows the icon and
	// the inspector can preview it.
	if (p_tool.begins_with("image.") || p_tool.begins_with("audio.") || p_tool == "canvas.export") {
		const String path = _string(data, "path");
		if (!path.is_empty()) {
			editor->select_file(path);
			actions.push_back(_action("file_reveal", path, true));
		}
	}

	// Resource-domain edits: open the resource so its properties are inspectable.
	if (p_tool.begins_with("material.") || p_tool.begins_with("theme.") || p_tool.begins_with("animation.")) {
		const String path = _string(data, "path");
		if (!path.is_empty()) {
			Ref<Resource> resource = ResourceLoader::load(path);
			if (resource.is_valid()) {
				editor->edit_resource(resource);
				actions.push_back(_action("resource_edit", path, true));
			}
		}
	}
#endif
	return actions;
}

} // namespace EditorPresentation
} // namespace agent
