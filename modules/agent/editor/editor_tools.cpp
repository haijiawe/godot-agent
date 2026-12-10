#include "editor/editor_tools.h"

#include "agent_host.h"
#include "core/io/resource_loader.h"
#include "core/object/script_language.h"
#include "core/object/undo_redo.h"
#include "scene/main/node.h"
#include "workspace/workspace_util.h"

#ifdef TOOLS_ENABLED
#include "editor/editor_data.h"
#include "editor/editor_interface.h"
#include "editor/editor_node.h"
#include "editor/editor_undo_redo_manager.h"
#include "editor/script/script_editor_plugin.h"
#endif

namespace agent {

namespace {

#ifdef TOOLS_ENABLED

bool _is_script_path(const String &p_path) {
	const String extension = p_path.get_extension().to_lower();
	return extension == "gd" || extension == "cs";
}

bool _is_scene_path(const String &p_path) {
	const String extension = p_path.get_extension().to_lower();
	return extension == "tscn" || extension == "scn";
}

String _root_logical(Node *p_root) {
	return "/root/" + String(p_root->get_name());
}

String _node_logical(Node *p_root, Node *p_node) {
	if (p_root == nullptr || p_node == nullptr) {
		return String();
	}
	if (p_node == p_root) {
		return _root_logical(p_root);
	}
	const String relative = String(p_root->get_path_to(p_node));
	return relative.is_empty() ? _root_logical(p_root) : _root_logical(p_root) + "/" + relative;
}

Node *_find_node(Node *p_root, const String &p_path) {
	if (p_root == nullptr) {
		return nullptr;
	}
	String path = p_path.strip_edges();
	if (path.is_empty() || path == "." || path == String(p_root->get_name()) || path == _root_logical(p_root)) {
		return p_root;
	}
	if (path.begins_with(_root_logical(p_root) + "/")) {
		path = path.substr(_root_logical(p_root).length() + 1);
	} else if (path.begins_with("/root/")) {
		return nullptr;
	} else if (path.begins_with(String(p_root->get_name()) + "/")) {
		path = path.substr(String(p_root->get_name()).length() + 1);
	}
	if (path.is_empty()) {
		return p_root;
	}
	return p_root->get_node_or_null(NodePath(path));
}

Dictionary _node_dict(Node *p_root, Node *p_node) {
	Dictionary out;
	out["path"] = _node_logical(p_root, p_node);
	out["name"] = String(p_node->get_name());
	out["type"] = p_node->get_class();
	const String instance_path = p_node->get_scene_file_path();
	if (!instance_path.is_empty()) {
		out["instance_path"] = instance_path;
	}
	return out;
}

Array _selection_array(Node *p_root, EditorSelection *p_selection) {
	Array out;
	if (p_selection == nullptr) {
		return out;
	}
	const List<Node *> selected = p_selection->get_full_selected_node_list();
	for (Node *node : selected) {
		if (node != nullptr) {
			out.push_back(_node_dict(p_root, node));
		}
	}
	return out;
}

#endif // TOOLS_ENABLED

ToolResult _unsupported(const String &p_message, const Dictionary &p_data = Dictionary());

ToolResult _unsupported(const String &p_message, const Dictionary &p_data) {
	return ToolResult::failure("unsupported", p_message, p_data);
}

} // namespace

ToolResult tool_editor_open(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	if (!p_ctx.host->is_editor()) {
		return _unsupported("editor.open is only available in the editor process");
	}
	EditorNode *editor_node = EditorNode::get_singleton();
	EditorInterface *ei = EditorInterface::get_singleton();
	if (editor_node == nullptr || ei == nullptr) {
		return ToolResult::failure("precondition_failed", "the editor is not ready");
	}

	const String given = String(p_ctx.args.get("path", String())).strip_edges();
	if (given.is_empty()) {
		Dictionary data;
		data["param"] = "path";
		data["expected"] = "project-relative or res:// path to a .gd/.cs script or a .tscn/.scn scene";
		return ToolResult::failure("invalid_params", "editor.open needs a path", data);
	}
	const PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(given);
	if (!resolved.ok || !resolved.logical.begins_with("res://")) {
		Dictionary data;
		data["path"] = given;
		data["reason"] = resolved.error_message;
		return ToolResult::failure(resolved.ok ? "path_denied" : resolved.error_code, "editor.open only accepts project paths", data);
	}
	if (!workspace_util::file_exists(resolved.absolute)) {
		Dictionary data;
		data["path"] = resolved.logical;
		data["fix"] = "check the path; it must exist in this project";
		return ToolResult::failure("not_found", "file does not exist", data);
	}

	const int line = int(p_ctx.args.get("line", 1));
	const int column = int(p_ctx.args.get("column", 1));
	const bool focus = bool(p_ctx.args.get("focus", true));
	const bool script_path = _is_script_path(resolved.logical);
	const bool scene_path = _is_scene_path(resolved.logical);
	if (!script_path && !scene_path) {
		Dictionary data;
		data["path"] = resolved.logical;
		Array supported;
		supported.push_back("gd");
		supported.push_back("cs");
		supported.push_back("tscn");
		supported.push_back("scn");
		data["supported"] = supported;
		return _unsupported("editor.open currently opens scripts and scenes only", data);
	}

	Dictionary data;
	data["path"] = resolved.logical;
	data["kind"] = script_path ? "script" : "scene";
	data["line"] = line;
	data["column"] = column;
	if (script_path) {
		data["would_open"] = true;
	}
	if (p_ctx.dry_run) {
		data["applied"] = false;
		data["status"] = "dry_run";
		return ToolResult::success(data);
	}

	Array warnings;
	if (script_path) {
		Ref<Resource> resource = ResourceLoader::load(resolved.logical);
		Ref<Script> script;
		if (resource.is_valid()) {
			script = Ref<Script>(Object::cast_to<Script>(resource.ptr()));
		}
		if (script.is_null()) {
			Dictionary error;
			error["path"] = resolved.logical;
			error["fix"] = "the file is not a script resource the editor can open";
			return ToolResult::failure("unsupported", "editor.open could not load a Script resource", error);
		}
		ei->edit_script(script, line, column, focus);
		ScriptEditor *script_editor = ei->get_script_editor();
		ScriptEditorBase *base = script_editor != nullptr ? script_editor->get_current_editor() : nullptr;
		Ref<Resource> edited = base != nullptr ? base->get_edited_resource() : Ref<Resource>();
		const bool applied = edited.is_valid() && edited->get_path() == resolved.logical;
		data["applied"] = applied;
		data["status"] = applied ? "opened" : "opening";
		data["current_path"] = edited.is_valid() ? edited->get_path() : String();
		if (base != nullptr) {
			TextEditorBase *text_base = Object::cast_to<TextEditorBase>(base);
			const Variant state = text_base != nullptr ? text_base->get_edit_state() : Variant();
			if (state.get_type() == Variant::DICTIONARY) {
				const Dictionary caret = state;
				data["cursor_line"] = int(caret.get("row", -1)) + 1;
				data["cursor_column"] = int(caret.get("column", -1)) + 1;
			}
		}
		if (!applied) {
			warnings.push_back("the editor has not switched to this script yet; read back current_path before assuming focus");
		}
	} else {
		ei->open_scene_from_path(resolved.logical);
		Node *root = ei->get_edited_scene_root();
		const bool applied = root != nullptr && root->get_scene_file_path() == resolved.logical;
		data["applied"] = applied;
		data["status"] = applied ? "opened" : "opening";
		data["scene_path"] = root != nullptr ? root->get_scene_file_path() : String();
		if (!applied) {
			warnings.push_back("scene opening is queued; poll scene.query until the edited scene matches");
		}
	}
	return ToolResult::success(data, warnings);
#else
	return _unsupported("editor.open is only available in an editor build");
#endif
}

ToolResult tool_editor_selection(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	if (!p_ctx.host->is_editor()) {
		return _unsupported("editor.selection is only available in the editor process");
	}
	EditorInterface *ei = EditorInterface::get_singleton();
	if (ei == nullptr) {
		return ToolResult::failure("precondition_failed", "EditorInterface is not available");
	}
	Node *root = ei->get_edited_scene_root();
	if (root == nullptr) {
		Dictionary data;
		data["scene_open"] = false;
		data["count"] = 0;
		data["nodes"] = Array();
		data["fix"] = "open a scene first with scene.open";
		return ToolResult::success(data);
	}
	EditorSelection *selection = ei->get_selection();
	if (selection == nullptr) {
		return ToolResult::failure("precondition_failed", "EditorSelection is not available");
	}

	const Array requested = p_ctx.args.get("paths", Array());
	const bool clear = bool(p_ctx.args.get("clear", false));
	const bool changing = clear || !requested.is_empty();
	if (!changing) {
		Dictionary data;
		data["applied"] = false;
		data["mode"] = "query";
		data["scene_path"] = root->get_scene_file_path();
		data["scene_root"] = _root_logical(root);
		const Array nodes = _selection_array(root, selection);
		data["count"] = nodes.size();
		data["nodes"] = nodes;
		return ToolResult::success(data);
	}

	if (p_ctx.session == nullptr || !p_ctx.session->capabilities.has(Capability::EDITOR_CONTROL)) {
		Dictionary data;
		data["capability"] = "editor.control";
		data["session_tier"] = p_ctx.session != nullptr ? p_ctx.session->tier : String();
		data["fix"] = "create a write-tier session or call editor.selection without paths/clear";
		return ToolResult::failure("precondition_failed", "changing the editor selection requires editor.control", data);
	}
	if (clear && !requested.is_empty()) {
		Dictionary data;
		data["param"] = "paths/clear";
		data["fix"] = "pass either paths to select or clear=true, not both";
		return ToolResult::failure("invalid_params", "paths and clear are mutually exclusive", data);
	}

	Array nodes;
	Array missing;
	Array would_select;
	if (!clear) {
		for (int i = 0; i < requested.size(); i++) {
			const String given_path = String(requested[i]);
			Node *node = _find_node(root, given_path);
			if (node == nullptr) {
				missing.push_back(given_path);
				continue;
			}
			nodes.push_back(node);
			would_select.push_back(_node_logical(root, node));
		}
		if (!missing.is_empty()) {
			Dictionary data;
			data["missing"] = missing;
			data["scene_root"] = _root_logical(root);
			data["fix"] = "use logical paths below the edited scene root, for example /root/Main/Box";
			return ToolResult::failure("not_found", "one or more nodes do not exist in the edited scene", data);
		}
		if (nodes.is_empty()) {
			Dictionary data;
			data["fix"] = "pass at least one path, or clear=true";
			return ToolResult::failure("invalid_params", "paths resolved to an empty selection", data);
		}
	}

	Dictionary data;
	data["mode"] = clear ? "clear" : "set";
	data["would_select"] = would_select;
	data["scene_path"] = root->get_scene_file_path();
	if (p_ctx.dry_run) {
		data["applied"] = false;
		data["status"] = "dry_run";
		return ToolResult::success(data);
	}

	selection->clear();
	for (int i = 0; i < nodes.size(); i++) {
		selection->add_node(Object::cast_to<Node>(nodes[i]));
	}
	selection->update(false);

	bool applied = true;
	if (clear) {
		applied = selection->get_full_selected_node_list().is_empty();
	} else {
		for (int i = 0; i < nodes.size(); i++) {
			Node *node = Object::cast_to<Node>(nodes[i]);
			if (node == nullptr || !selection->is_selected(node)) {
				applied = false;
				break;
			}
		}
	}
	data["applied"] = applied;
	data["status"] = applied ? "applied" : "mismatch";
	const Array selected = _selection_array(root, selection);
	data["count"] = selected.size();
	data["nodes"] = selected;
	Array warnings;
	if (!applied) {
		warnings.push_back("selection changed but the read-back did not match the requested nodes");
	}
	return ToolResult::success(data, warnings);
#else
	return _unsupported("editor.selection is only available in an editor build");
#endif
}

ToolResult tool_editor_undo(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	if (!p_ctx.host->is_editor()) {
		return _unsupported("editor.undo is only available in the editor process");
	}
	EditorInterface *ei = EditorInterface::get_singleton();
	EditorUndoRedoManager *manager = ei != nullptr ? ei->get_editor_undo_redo() : nullptr;
	if (ei == nullptr || manager == nullptr) {
		return ToolResult::failure("precondition_failed", "the editor undo manager is not available");
	}
	Node *root = ei->get_edited_scene_root();
	if (root == nullptr) {
		Dictionary data;
		data["fix"] = "open a scene first with scene.open";
		return ToolResult::failure("precondition_failed", "there is no edited scene to undo", data);
	}
	const int history_id = manager->get_history_id_for_object(root);
	UndoRedo *undo_redo = manager->get_history_undo_redo(history_id);
	if (undo_redo == nullptr) {
		return ToolResult::failure("precondition_failed", "the edited scene has no undo history");
	}

	const String mode = String(p_ctx.args.get("mode", "undo")).to_lower();
	const int steps = int(p_ctx.args.get("steps", 1));
	const bool agent_only = bool(p_ctx.args.get("agent_only", true));
	if (mode != "undo" && mode != "redo") {
		Dictionary data;
		data["param"] = "mode";
		data["got"] = mode;
		Array allowed;
		allowed.push_back("undo");
		allowed.push_back("redo");
		data["allowed"] = allowed;
		return ToolResult::failure("invalid_params", "mode must be undo or redo", data);
	}

	const int current = undo_redo->get_current_action();
	const int count = undo_redo->get_history_count();
	const int available = mode == "undo" ? current + 1 : count - current - 1;
	Array action_names;
	Vector<int> targets;
	for (int i = 0; i < steps; i++) {
		const int target = mode == "undo" ? current - i : current + 1 + i;
		if (target < 0 || target >= count) {
			break;
		}
		targets.push_back(target);
		action_names.push_back(undo_redo->get_action_name(target));
	}

	Dictionary data;
	data["mode"] = mode;
	data["history_id"] = history_id;
	data["scene_path"] = root->get_scene_file_path();
	data["requested_steps"] = steps;
	data["available"] = available;
	data["action_names"] = action_names;
	if (targets.is_empty()) {
		data["applied"] = false;
		data["steps_applied"] = 0;
		data["status"] = "nothing_to_do";
		return ToolResult::success(data);
	}

	if (agent_only) {
		for (int i = 0; i < action_names.size(); i++) {
			const String action = String(action_names[i]);
			if (!action.begins_with("Agent:") && !action.begins_with("[agent]")) {
				Dictionary error = data;
				error["blocked_at"] = i;
				error["action_name"] = action;
				error["fix"] = "pass agent_only=false to include user actions";
				return ToolResult::failure("precondition_failed", "the next editor action was not created by the agent", error);
			}
		}
	}

	if (p_ctx.dry_run) {
		data["applied"] = false;
		data["steps_applied"] = 0;
		data["would_apply"] = targets.size();
		data["status"] = "dry_run";
		return ToolResult::success(data);
	}

	int applied = 0;
	for (int i = 0; i < targets.size(); i++) {
		const bool ok = mode == "undo" ? manager->undo_history(history_id) : manager->redo_history(history_id);
		if (!ok) {
			break;
		}
		applied++;
	}
	data["applied"] = applied > 0;
	data["steps_applied"] = applied;
	data["status"] = applied == targets.size() ? "applied" : "partial";
	data["scene_version"] = int64_t(p_ctx.host->get_scene_version(root));
	Array warnings;
	if (applied != targets.size()) {
		warnings.push_back("the undo stack changed while applying steps; applied only the succeeded prefix");
	}
	ToolResult result = ToolResult::success(data, warnings);
	result.undo_seq = p_ctx.host->get_scene_version(root);
	return result;
#else
	return _unsupported("editor.undo is only available in an editor build");
#endif
}

} // namespace agent
