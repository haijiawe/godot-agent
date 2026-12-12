#include "editor/editor_view_tools.h"

#include "agent_host.h"
#include "visual/preview_service.h"
#include "core/config/project_settings.h"
#include "core/core_bind.h"
#include "core/input/input_event.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/image.h"
#include "core/object/object.h"
#include "core/os/time.h"
#include "core/string/ustring.h"
#include "core/templates/local_vector.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"
#include "main/main.h"
#include "scene/gui/base_button.h"
#include "scene/gui/button.h"
#include "scene/gui/control.h"
#include "scene/main/node.h"
#include "scene/main/scene_tree.h"
#include "scene/main/window.h"
#include "servers/display/display_server.h"

#ifdef TOOLS_ENABLED
#include "editor/docks/editor_dock.h"
#include "editor/editor_data.h"
#include "editor/editor_interface.h"
#include "editor/editor_main_screen.h"
#include "editor/editor_node.h"
#include "editor/gui/editor_icon_manager.h"
#include "editor/settings/editor_settings.h"
#include "editor/scene/3d/node_3d_editor_constants.h"
#include "editor/scene/3d/node_3d_editor_plugin.h"
#include "editor/scene/3d/node_3d_editor_viewport.h"
#include "editor/scene/canvas_item_editor_plugin.h"
#include "editor/themes/editor_scale.h"
#include "editor/editor_undo_redo_manager.h"
#include "scene/debugger/canvas_item_manipulator.h"
#include "scene/debugger/view_3d_controller.h"
#endif

namespace agent {

namespace {

Array _point2_json(const Point2 &p_point) {
	Array out;
	out.push_back(p_point.x);
	out.push_back(p_point.y);
	return out;
}

#ifdef TOOLS_ENABLED

constexpr int VIEW_SCAN_LIMIT = 20000;
constexpr int MAX_AGENT_NODE_PATHS = 16;

EditorMainScreen *_main_screen() {
	if (EditorNode::get_singleton() == nullptr) {
		return nullptr;
	}
	return EditorNode::get_editor_main_screen();
}

String _dock_title(EditorDock *p_dock) {
	return p_dock != nullptr ? p_dock->get_display_title() : String();
}

String _screen_key(const String &p_title) {
	const String t = p_title.strip_edges().to_lower();
	if (t == "3d" || t == "spatial") {
		return "3d";
	}
	if (t == "2d" || t == "canvas") {
		return "2d";
	}
	if (t == "script" || t == "scripts") {
		return "script";
	}
	if (t == "assetlib" || t == "asset_lib" || t == "assets") {
		return "assetlib";
	}
	return t;
}

String _current_main_screen() {
	EditorMainScreen *ms = _main_screen();
	if (ms == nullptr) {
		return String();
	}
	const int index = ms->get_current_tab();
	return index >= 0 ? _dock_title(ms->get_dock(index)) : String();
}

Array _main_screens() {
	Array out;
	EditorMainScreen *ms = _main_screen();
	if (ms == nullptr) {
		return out;
	}
	for (int i = 0; i < ms->get_tab_count(); i++) {
		EditorDock *dock = ms->get_dock(i);
		Dictionary item;
		item["title"] = _dock_title(dock);
		item["key"] = _screen_key(_dock_title(dock));
		item["current"] = i == ms->get_current_tab();
		out.push_back(item);
	}
	return out;
}

String _tool_mode_3d(Node3DEditor *p_editor) {
	if (p_editor == nullptr) {
		return String();
	}
	switch (p_editor->get_tool_mode()) {
		case Node3DEditor::TOOL_MODE_SELECT:
			return "select";
		case Node3DEditor::TOOL_MODE_MOVE:
			return "move";
		case Node3DEditor::TOOL_MODE_ROTATE:
			return "rotate";
		case Node3DEditor::TOOL_MODE_SCALE:
			return "scale";
		case Node3DEditor::TOOL_MODE_TRANSFORM:
			return "transform";
		case Node3DEditor::TOOL_MODE_LIST_SELECT:
			return "list_select";
		case Node3DEditor::TOOL_RULER:
			return "ruler";
		default:
			return "other";
	}
}

String _tool_mode_2d(CanvasItemEditor *p_editor) {
	if (p_editor == nullptr) {
		return String();
	}
	switch (p_editor->get_current_tool()) {
		case CanvasItemManipulator::TOOL_SELECT:
			return "select";
		case CanvasItemManipulator::TOOL_MOVE:
			return "move";
		case CanvasItemManipulator::TOOL_ROTATE:
			return "rotate";
		case CanvasItemManipulator::TOOL_SCALE:
			return "scale";
		case CanvasItemManipulator::TOOL_EDIT_PIVOT:
			return "edit_pivot";
		case CanvasItemManipulator::TOOL_LIST_SELECT:
			return "list_select";
		default:
			return "other";
	}
}

void _collect_buttons(Node *p_node, LocalVector<BaseButton *> &r_out, int &r_visited) {
	if (p_node == nullptr || r_visited >= VIEW_SCAN_LIMIT) {
		return;
	}
	r_visited++;
	if (BaseButton *button = Object::cast_to<BaseButton>(p_node)) {
		r_out.push_back(button);
	}
	for (int i = 0; i < p_node->get_child_count(); i++) {
		_collect_buttons(p_node->get_child(i), r_out, r_visited);
	}
}

BaseButton *_button_for_accessibility_name_in(Node *p_root, const String &p_name) {
	if (p_root == nullptr) {
		return nullptr;
	}
	LocalVector<BaseButton *> buttons;
	int visited = 0;
	_collect_buttons(p_root, buttons, visited);
	for (BaseButton *button : buttons) {
		if (button->get_accessibility_name() == p_name) {
			return button;
		}
	}
	return nullptr;
}

BaseButton *_button_for_icon_in(Node *p_root, const StringName &p_icon_name) {
	if (p_root == nullptr) {
		return nullptr;
	}
	const Ref<Texture2D> target = EditorIconManager::get_icon(p_icon_name);
	if (target.is_null()) {
		return nullptr;
	}
	LocalVector<BaseButton *> buttons;
	int visited = 0;
	_collect_buttons(p_root, buttons, visited);
	for (BaseButton *button : buttons) {
		Button *icon_button = Object::cast_to<Button>(button);
		if (icon_button != nullptr && icon_button->get_button_icon() == target) {
			return button;
		}
	}
	return nullptr;
}

BaseButton *_button_for_tooltip_in(Node *p_root, const String &p_needle) {
	if (p_root == nullptr) {
		return nullptr;
	}
	LocalVector<BaseButton *> buttons;
	int visited = 0;
	_collect_buttons(p_root, buttons, visited);
	const String needle = p_needle.to_lower();
	for (BaseButton *button : buttons) {
		if (button->get_tooltip_text().to_lower().contains(needle)) {
			return button;
		}
	}
	return nullptr;
}

BaseButton *_button_for_shortcut_in(Node *p_root, const String &p_path) {
	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings == nullptr || p_root == nullptr) {
		return nullptr;
	}
	Ref<Shortcut> shortcut = settings->get_shortcut(p_path);
	if (shortcut.is_null()) {
		return nullptr;
	}
	LocalVector<BaseButton *> buttons;
	int visited = 0;
	_collect_buttons(p_root, buttons, visited);
	for (BaseButton *button : buttons) {
		if (button->get_shortcut() == shortcut) {
			return button;
		}
	}
	return nullptr;
}

BaseButton *_button_for_shortcut(const String &p_path) {
	EditorNode *editor = EditorNode::get_singleton();
	if (editor == nullptr) {
		return nullptr;
	}
	if (BaseButton *button = _button_for_shortcut_in(editor->get_gui_base(), p_path)) {
		return button;
	}
	SceneTree *tree = SceneTree::get_singleton();
	if (tree != nullptr && tree->get_root() != nullptr) {
		for (int i = 0; i < tree->get_root()->get_child_count(); i++) {
			if (BaseButton *button = _button_for_shortcut_in(tree->get_root()->get_child(i), p_path)) {
				return button;
			}
		}
	}
	return nullptr;
}

bool _set_tool_mode_3d(const String &p_name) {
	if (p_name == "list_select") {
		Node3DEditor *editor = Node3DEditor::get_singleton();
		BaseButton *button = _button_for_icon_in(editor, SNAME("ListSelect"));
		if (button == nullptr) {
			button = _button_for_accessibility_name_in(editor, "Show List of Selectable Nodes");
		}
		if (button == nullptr) {
			button = _button_for_tooltip_in(editor, "list of selectable nodes");
		}
		if (button == nullptr) {
			return false;
		}
		button->emit_signal(StringName("pressed"));
		return true;
	}
	String path;
	if (p_name == "select") {
		path = "spatial_editor/tool_select";
	} else if (p_name == "move") {
		path = "spatial_editor/tool_move";
	} else if (p_name == "rotate") {
		path = "spatial_editor/tool_rotate";
	} else if (p_name == "scale") {
		path = "spatial_editor/tool_scale";
	} else if (p_name == "transform") {
		path = "spatial_editor/tool_transform";
	} else if (p_name == "ruler") {
		path = "spatial_editor/measure";
	} else {
		return false;
	}
	BaseButton *button = _button_for_shortcut(path);
	if (button == nullptr) {
		return false;
	}
	button->emit_signal(StringName("pressed"));
	return true;
}

Dictionary _camera_3d(int p_index) {
	Dictionary out;
	Node3DEditor *editor = Node3DEditor::get_singleton();
	if (editor == nullptr || p_index < 0 || p_index >= int(Node3DEditor::VIEWPORTS_COUNT)) {
		return out;
	}
	Node3DEditorViewport *viewport = editor->get_editor_viewport(p_index);
	if (viewport == nullptr) {
		return out;
	}
	const Dictionary state = viewport->get_state();
	const Vector3 focus = state.get("position", Vector3());
	Array position;
	position.push_back(focus.x);
	position.push_back(focus.y);
	position.push_back(focus.z);
	out["position"] = position;
	out["x_rotation"] = double(state.get("x_rotation", 0.0f));
	out["y_rotation"] = double(state.get("y_rotation", 0.0f));
	out["distance"] = double(state.get("distance", 1.0f));
	out["orthogonal"] = bool(state.get("orthogonal", false));
	out["viewport_index"] = p_index;
	return out;
}

Dictionary _snap_3d() {
	Dictionary out;
	Node3DEditor *editor = Node3DEditor::get_singleton();
	if (editor == nullptr) {
		return out;
	}
	const Dictionary state = editor->get_state();
	out["enabled"] = bool(state.get("snap_enabled", false));
	out["translate"] = double(state.get("translate_snap", 1.0f));
	out["rotate"] = double(state.get("rotate_snap", 15.0f));
	out["scale"] = double(state.get("scale_snap", 0.1f));
	return out;
}

bool _read_vector3(const Variant &p_value, Vector3 &r_out) {
	if (p_value.get_type() == Variant::ARRAY) {
		const Array array = p_value;
		if (array.size() != 3) {
			return false;
		}
		for (int i = 0; i < 3; i++) {
			if (array[i].get_type() != Variant::INT && array[i].get_type() != Variant::FLOAT) {
				return false;
			}
		}
		r_out = Vector3(double(array[0]), double(array[1]), double(array[2]));
		return true;
	}
	if (p_value.get_type() == Variant::DICTIONARY) {
		const Dictionary dict = p_value;
		if (!dict.has("x") || !dict.has("y") || !dict.has("z")) {
			return false;
		}
		r_out = Vector3(double(dict["x"]), double(dict["y"]), double(dict["z"]));
		return true;
	}
	return false;
}

bool _view_rotation(const String &p_view, real_t &r_x, real_t &r_y) {
	if (p_view == "top") {
		r_x = 90.0f;
		r_y = 0.0f;
		return true;
	}
	if (p_view == "front") {
		r_x = 0.0f;
		r_y = 0.0f;
		return true;
	}
	if (p_view == "right") {
		r_x = 0.0f;
		r_y = 90.0f;
		return true;
	}
	if (p_view == "back") {
		r_x = 0.0f;
		r_y = 180.0f;
		return true;
	}
	return false;
}

bool _view_state_matches(const Dictionary &p_a, const Dictionary &p_b) {
	const Vector3 pa = p_a.get("position", Vector3());
	const Vector3 pb = p_b.get("position", Vector3());
	return pa.is_equal_approx(pb) &&
			Math::is_equal_approx(double(p_a.get("x_rotation", 0.0f)), double(p_b.get("x_rotation", 0.0f))) &&
			Math::is_equal_approx(double(p_a.get("y_rotation", 0.0f)), double(p_b.get("y_rotation", 0.0f))) &&
			Math::is_equal_approx(double(p_a.get("distance", 1.0f)), double(p_b.get("distance", 1.0f))) &&
			bool(p_a.get("orthogonal", false)) == bool(p_b.get("orthogonal", false));
}

String _default_shot_path() {
	return "user://agent/screenshots/editor-" + itos(int64_t(Time::get_singleton()->get_unix_time_from_system())) + ".png";
}

void _fit_width(const Ref<Image> &p_image, int p_max_width) {
	if (p_image.is_null() || p_max_width <= 0 || p_image->get_width() <= p_max_width) {
		return;
	}
	const int height = MAX(1, p_image->get_height() * p_max_width / p_image->get_width());
	p_image->resize(p_max_width, height, Image::INTERPOLATE_BILINEAR);
}

Array _selected_node_paths(Node *p_root, EditorSelection *p_selection) {
	Array out;
	if (p_root == nullptr || p_selection == nullptr) {
		return out;
	}
	const List<Node *> selected = p_selection->get_full_selected_node_list();
	const String root_path = "/root/" + String(p_root->get_name());
	for (Node *node : selected) {
		if (node == p_root) {
			out.push_back(root_path);
		} else if (node != nullptr && p_root->is_ancestor_of(node)) {
			const String relative = String(p_root->get_path_to(node));
			out.push_back(relative.is_empty() ? root_path : root_path + "/" + relative);
		}
	}
	return out;
}

String _node_path(Node *p_root, Node *p_node) {
	if (p_root == nullptr || p_node == nullptr) {
		return String();
	}
	const String root_path = "/root/" + String(p_root->get_name());
	if (p_node == p_root) {
		return root_path;
	}
	if (!p_root->is_ancestor_of(p_node)) {
		return String(p_node->get_path());
	}
	const String relative = String(p_root->get_path_to(p_node));
	return relative.is_empty() ? root_path : root_path + "/" + relative;
}

Array _selection_meta_states(Node *p_root) {
	Array out;
	EditorInterface *editor_interface = EditorInterface::get_singleton();
	EditorSelection *selection = editor_interface != nullptr ? editor_interface->get_selection() : nullptr;
	if (p_root == nullptr || selection == nullptr) {
		return out;
	}
	for (Node *node : selection->get_top_selected_node_list()) {
		if (node == nullptr) {
			continue;
		}
		Dictionary item;
		item["path"] = _node_path(p_root, node);
		item["type"] = node->get_class();
		item["locked"] = node->has_meta("_edit_lock_");
		item["grouped"] = node->has_meta("_edit_group_");
		out.push_back(item);
	}
	return out;
}

bool _all_meta(const Array &p_states, const String &p_key) {
	if (p_states.is_empty()) {
		return false;
	}
	for (int i = 0; i < p_states.size(); i++) {
		const Dictionary item = p_states[i];
		if (!bool(item.get(p_key, false))) {
			return false;
		}
	}
	return true;
}

bool _none_meta(const Array &p_states, const String &p_key) {
	if (p_states.is_empty()) {
		return false;
	}
	for (int i = 0; i < p_states.size(); i++) {
		const Dictionary item = p_states[i];
		if (bool(item.get(p_key, false))) {
			return false;
		}
	}
	return true;
}

void _collect_top_selected_node3d(LocalVector<Node3D *> &r_nodes) {
	EditorInterface *editor_interface = EditorInterface::get_singleton();
	EditorSelection *selection = editor_interface != nullptr ? editor_interface->get_selection() : nullptr;
	if (selection == nullptr) {
		return;
	}
	const List<Node *> &top = selection->get_top_selected_node_list();
	for (Node *node : top) {
		Node3D *node3d = Object::cast_to<Node3D>(node);
		if (node3d != nullptr) {
			r_nodes.push_back(node3d);
		}
	}
}

ToolResult _invalid(const String &p_message, const Dictionary &p_data = Dictionary()) {
	return ToolResult::failure("invalid_params", p_message, p_data);
}

Control *_viewport_surface(const String &p_space, int p_viewport_index, Dictionary &r_data) {
	if (p_space == "3d") {
		Node3DEditor *editor3d = Node3DEditor::get_singleton();
		Node3DEditorViewport *viewport = editor3d != nullptr ? editor3d->get_editor_viewport(p_viewport_index) : nullptr;
		Control *surface = viewport != nullptr ? viewport->get_surface() : nullptr;
		if (surface == nullptr) {
			r_data["reason"] = "viewport_not_available";
		}
		return surface;
	}
	CanvasItemEditor *canvas = CanvasItemEditor::get_singleton();
	CanvasItemEditorViewport *surface = canvas != nullptr ? canvas->get_viewport_control() : nullptr;
	if (surface == nullptr) {
		r_data["reason"] = "viewport_not_available";
	}
	return surface;
}

Error _emit_mouse_button(Control *p_surface, const Point2 &p_point, bool p_pressed, bool p_shift = false) {
	Ref<InputEventMouseButton> event;
	event.instantiate();
	event->set_button_index(MouseButton::LEFT);
	event->set_pressed(p_pressed);
	event->set_shift_pressed(p_shift);
	event->set_position(p_point);
	event->set_global_position(p_point);
	if (p_pressed) {
		event->set_button_mask(MouseButtonMask::LEFT);
	}
	return p_surface->emit_signal("gui_input", event);
}

Error _emit_mouse_motion(Control *p_surface, const Point2 &p_point, bool p_shift = false) {
	Ref<InputEventMouseMotion> event;
	event.instantiate();
	event->set_shift_pressed(p_shift);
	event->set_position(p_point);
	event->set_global_position(p_point);
	event->set_button_mask(MouseButtonMask::LEFT);
	return p_surface->emit_signal("gui_input", event);
}

Error _emit_wheel(Control *p_surface, const Point2 &p_point, bool p_up) {
	Ref<InputEventMouseButton> event;
	event.instantiate();
	event->set_button_index(p_up ? MouseButton::WHEEL_UP : MouseButton::WHEEL_DOWN);
	event->set_pressed(true);
	event->set_factor(1.0f);
	event->set_position(p_point);
	event->set_global_position(p_point);
	return p_surface->emit_signal("gui_input", event);
}

bool _normalized(const Dictionary &p_args, const char *p_key, double &r_value, const double p_default) {
	r_value = p_args.has(p_key) ? double(p_args[p_key]) : p_default;
	return r_value >= 0.0 && r_value <= 1.0;
}

double _gizmo_world_scale(Node3DEditorViewport *p_viewport, const Transform3D &p_gizmo, double p_surface_height) {
	Camera3D *camera = p_viewport != nullptr ? p_viewport->get_camera_3d() : nullptr;
	if (camera == nullptr) {
		return 0.0;
	}
	const Transform3D camera_xform = camera->get_transform();
	const Vector3 camz = -camera_xform.basis.get_column(2).normalized();
	const Vector3 camy = -camera_xform.basis.get_column(1).normalized();
	const Plane camera_plane(camz, camera_xform.origin);
	const double gizmo_d = MAX(Math::abs(camera_plane.distance_to(p_gizmo.origin)), CMP_EPSILON);
	const double d0 = camera->unproject_position(camera_xform.origin + camz * gizmo_d).y;
	const double d1 = camera->unproject_position(camera_xform.origin + camz * gizmo_d + camy).y;
	const double dd = MAX(Math::abs(d0 - d1), CMP_EPSILON);
	double gizmo_size = 80.0;
	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings != nullptr) {
		gizmo_size = double(settings->get("editors/3d/manipulator_gizmo_size"));
	}
	const double scale = MAX(1.0, double(EDSCALE));
	const double base_height = 400.0 * scale;
	return (gizmo_size / dd) * scale * MIN(base_height, p_surface_height) / base_height;
}

Vector3 _gizmo_ring_point(const Transform3D &p_gizmo, int p_axis, double p_radius, double p_angle) {
	const Vector3 u = p_gizmo.basis.get_column((p_axis + 1) % 3).normalized();
	const Vector3 v = p_gizmo.basis.get_column((p_axis + 2) % 3).normalized();
	return p_gizmo.origin + (u * Math::cos(p_angle) + v * Math::sin(p_angle)) * p_radius;
}

Array _vec3_json(const Vector3 &p_value) {
	Array out;
	out.push_back(p_value.x);
	out.push_back(p_value.y);
	out.push_back(p_value.z);
	return out;
}

int _axis_index(const String &p_axis) {
	if (p_axis == "x") {
		return 0;
	}
	if (p_axis == "y") {
		return 1;
	}
	if (p_axis == "z") {
		return 2;
	}
	return -1;
}

int _plane_normal_index(const String &p_axis, bool &r_is_plane) {
	r_is_plane = true;
	if (p_axis == "xy") {
		return 2;
	}
	if (p_axis == "xz") {
		return 1;
	}
	if (p_axis == "yz") {
		return 0;
	}
	r_is_plane = false;
	return -1;
}

#endif // TOOLS_ENABLED

} // namespace

ToolResult tool_editor_view(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	if (!p_ctx.host->is_editor()) {
		return ToolResult::failure("unsupported", "editor.view is only available in the editor process");
	}
	if (_main_screen() == nullptr) {
		return ToolResult::failure("precondition_failed", "the editor main screen is not ready");
	}

	const String action = String(p_ctx.args.get("action", "state")).strip_edges();
	static const char *const actions[] = { "state", "main_screen", "tool_mode", "snap", "camera", "focus", "screenshot", "click", "select_box", "drag", "rotate", "scale", "translate", "zoom", "lock", "unlock", "group", "ungroup" };
	bool known = false;
	for (const char *name : actions) {
		if (action == name) {
			known = true;
			break;
		}
	}
	if (!known) {
		Dictionary data;
		Array supported;
		for (const char *name : actions) {
			supported.push_back(name);
		}
		data["supported"] = supported;
		return _invalid("unknown editor.view action", data);
	}

	if (action == "state") {
		Dictionary data;
		const String title = _current_main_screen();
		data["main_screen"] = title;
		data["space"] = _screen_key(title);
		data["screens"] = _main_screens();
		Node3DEditor *editor3d = Node3DEditor::get_singleton();
		CanvasItemEditor *editor2d = CanvasItemEditor::get_singleton();
		if (editor3d != nullptr) {
			data["tool_mode_3d"] = _tool_mode_3d(editor3d);
			data["snap"] = _snap_3d();
			data["viewport_count"] = int(Node3DEditor::VIEWPORTS_COUNT);
			data["camera"] = _camera_3d(0);
		}
		if (editor2d != nullptr) {
			data["tool_mode_2d"] = _tool_mode_2d(editor2d);
			data["zoom_2d"] = editor2d->get_zoom();
			data["view_offset"] = _point2_json(editor2d->get_view_offset());
			CanvasItemEditorViewport *surface = editor2d->get_viewport_control();
			if (surface != nullptr) {
				data["viewport_size"] = _point2_json(surface->get_size());
				SubViewport *scene_root = EditorNode::get_singleton() != nullptr ? EditorNode::get_singleton()->get_scene_root() : nullptr;
				if (scene_root != nullptr) {
					data["canvas_origin"] = _point2_json(scene_root->get_global_canvas_transform().get_origin());
				}
			}
		}
		EditorInterface *editor_interface = EditorInterface::get_singleton();
		Node *edited_root = editor_interface != nullptr ? editor_interface->get_edited_scene_root() : nullptr;
		data["selection"] = _selection_meta_states(edited_root);
		return ToolResult::success(data);
	}

	if (action == "main_screen") {
		const String wanted = String(p_ctx.args.get("name", "")).strip_edges();
		if (wanted.is_empty()) {
			Dictionary data;
			data["param"] = "name";
			data["screens"] = _main_screens();
			return _invalid("main_screen needs a screen name", data);
		}
		EditorMainScreen *ms = _main_screen();
		const String previous = _current_main_screen();
		const String key = _screen_key(wanted);
		int target = -1;
		Array available;
		for (int i = 0; i < ms->get_tab_count(); i++) {
			const String title = _dock_title(ms->get_dock(i));
			available.push_back(title);
			if (target < 0 && (_screen_key(title) == key || title.to_lower() == wanted.to_lower())) {
				target = i;
			}
		}
		if (target < 0) {
			Dictionary data;
			data["available"] = available;
			return ToolResult::failure("not_found", "no such main screen", data);
		}
		if (!p_ctx.dry_run) {
			ms->set_current_tab(target);
		}
		Dictionary data;
		data["previous"] = previous;
		data["current"] = p_ctx.dry_run ? _dock_title(ms->get_dock(target)) : _current_main_screen();
		data["changed"] = previous != String(data["current"]);
		data["dry_run"] = p_ctx.dry_run;
		return ToolResult::success(data);
	}

	if (action == "tool_mode") {
		const String name = String(p_ctx.args.get("name", "")).strip_edges().to_lower();
		if (name.is_empty()) {
			Dictionary data;
			data["param"] = "name";
			return _invalid("tool_mode needs a mode name", data);
		}
		const String title = _current_main_screen();
		const String space = _screen_key(title);
		if (space == "3d") {
			Node3DEditor *editor = Node3DEditor::get_singleton();
			if (editor == nullptr) {
				return ToolResult::failure("precondition_failed", "the 3D editor is not available");
			}
			const String previous = _tool_mode_3d(editor);
			bool applied = false;
			if (!p_ctx.dry_run) {
				applied = _set_tool_mode_3d(name);
				if (!applied) {
					Dictionary data;
					Array supported;
					supported.push_back("select");
					supported.push_back("move");
					supported.push_back("rotate");
					supported.push_back("scale");
					supported.push_back("transform");
					supported.push_back("ruler");
					supported.push_back("list_select");
					data["supported"] = supported;
					return ToolResult::failure("unsupported", "cannot switch the 3D tool mode in this build", data);
				}
			}
			Dictionary data;
			data["space"] = "3d";
			data["previous"] = previous;
			data["current"] = p_ctx.dry_run ? name : _tool_mode_3d(editor);
			data["applied"] = !p_ctx.dry_run && String(data["current"]) == name;
			data["dry_run"] = p_ctx.dry_run;
			return ToolResult::success(data);
		}
		if (space == "2d") {
			CanvasItemEditor *editor = CanvasItemEditor::get_singleton();
			if (editor == nullptr) {
				return ToolResult::failure("precondition_failed", "the 2D editor is not available");
			}
			CanvasItemManipulator::Tool tool = CanvasItemManipulator::TOOL_MAX;
			if (name == "select") {
				tool = CanvasItemManipulator::TOOL_SELECT;
			} else if (name == "move") {
				tool = CanvasItemManipulator::TOOL_MOVE;
			} else if (name == "rotate") {
				tool = CanvasItemManipulator::TOOL_ROTATE;
			} else if (name == "scale") {
				tool = CanvasItemManipulator::TOOL_SCALE;
			} else if (name == "edit_pivot") {
				tool = CanvasItemManipulator::TOOL_EDIT_PIVOT;
			} else if (name == "list_select") {
				tool = CanvasItemManipulator::TOOL_LIST_SELECT;
			}
			if (tool == CanvasItemManipulator::TOOL_MAX) {
				Dictionary data;
				Array supported;
				supported.push_back("select");
				supported.push_back("move");
				supported.push_back("rotate");
				supported.push_back("scale");
				supported.push_back("edit_pivot");
				supported.push_back("list_select");
				data["supported"] = supported;
				return _invalid("unknown 2D tool mode", data);
			}
			const String previous = _tool_mode_2d(editor);
			if (!p_ctx.dry_run) {
				editor->set_current_tool(tool);
			}
			Dictionary data;
			data["space"] = "2d";
			data["previous"] = previous;
			data["current"] = p_ctx.dry_run ? name : _tool_mode_2d(editor);
			data["applied"] = !p_ctx.dry_run && String(data["current"]) == name;
			data["dry_run"] = p_ctx.dry_run;
			return ToolResult::success(data);
		}
		Dictionary data;
		data["space"] = space;
		data["fix"] = "switch to the 2D or 3D main screen first";
		return ToolResult::failure("precondition_failed", "tool_mode needs the 2D or 3D main screen", data);
	}

	if (action == "lock" || action == "unlock" || action == "group" || action == "ungroup") {
		const String title = _current_main_screen();
		const String space = _screen_key(title);
		Node *command_root = nullptr;
		if (space == "3d") {
			command_root = Node3DEditor::get_singleton();
		} else if (space == "2d") {
			command_root = CanvasItemEditor::get_singleton();
		}
		if (command_root == nullptr) {
			Dictionary data;
			data["space"] = space;
			data["fix"] = "switch to the 2D or 3D main screen first";
			return ToolResult::failure("precondition_failed", "selection commands need the 2D or 3D main screen", data);
		}
		EditorInterface *editor_interface = EditorInterface::get_singleton();
		Node *edited_root = editor_interface != nullptr ? editor_interface->get_edited_scene_root() : nullptr;
		const Array before = _selection_meta_states(edited_root);
		const String meta_key = (action == "lock" || action == "unlock") ? "locked" : "grouped";
		const bool adds_meta = action == "lock" || action == "group";
		const bool already = adds_meta ? _all_meta(before, meta_key) : _none_meta(before, meta_key);
		Dictionary data;
		data["space"] = space;
		data["action"] = action;
		data["count"] = before.size();
		data["selected_before"] = before;
		data["already"] = already;
		if (before.is_empty()) {
			data["reason"] = "no_selection";
			return ToolResult::failure("precondition_failed", "no nodes are selected", data);
		}
		if (p_ctx.dry_run) {
			data["would_apply"] = !already;
			data["dry_run"] = true;
			return ToolResult::success(data);
		}
		if (already) {
			data["applied"] = false;
			data["changed"] = false;
			return ToolResult::success(data);
		}
		const String shortcut_path = "editor/" + action + "_selected_nodes";
		BaseButton *button = _button_for_shortcut_in(command_root, shortcut_path);
		if (button == nullptr) {
			data["shortcut"] = shortcut_path;
			return ToolResult::failure("unsupported", "the editor selection command is not available", data);
		}
		button->emit_signal(StringName("pressed"));
		const Array after = _selection_meta_states(edited_root);
		data["selected_after"] = after;
		data["changed"] = before != after;
		data["applied"] = true;
		return ToolResult::success(data);
	}

	if (action == "snap") {
		Node3DEditor *editor = Node3DEditor::get_singleton();
		if (editor == nullptr) {
			return ToolResult::failure("precondition_failed", "the 3D editor is not available");
		}
		Dictionary patch;
		if (p_ctx.args.has("enabled")) {
			patch["snap_enabled"] = bool(p_ctx.args["enabled"]);
		}
		if (p_ctx.args.has("translate")) {
			const double value = double(p_ctx.args["translate"]);
			if (value <= 0.0) {
				Dictionary data;
				data["param"] = "translate";
				data["expected"] = "> 0";
				return _invalid("translate snap must be positive", data);
			}
			patch["translate_snap"] = value;
		}
		if (p_ctx.args.has("rotate")) {
			const double value = double(p_ctx.args["rotate"]);
			if (value <= 0.0) {
				Dictionary data;
				data["param"] = "rotate";
				data["expected"] = "> 0";
				return _invalid("rotate snap must be positive", data);
			}
			patch["rotate_snap"] = value;
		}
		if (p_ctx.args.has("scale")) {
			const double value = double(p_ctx.args["scale"]);
			if (value <= 0.0) {
				Dictionary data;
				data["param"] = "scale";
				data["expected"] = "> 0";
				return _invalid("scale snap must be positive", data);
			}
			patch["scale_snap"] = value;
		}
		if (patch.is_empty()) {
			Dictionary data;
			data["snap"] = _snap_3d();
			return _invalid("snap needs enabled/translate/rotate/scale", data);
		}
		const Dictionary before = _snap_3d();
		if (!p_ctx.dry_run) {
			editor->set_state(patch);
		}
		Dictionary data;
		data["before"] = before;
		data["after"] = p_ctx.dry_run ? before : _snap_3d();
		data["dry_run"] = p_ctx.dry_run;
		return ToolResult::success(data);
	}

	if (action == "camera") {
		const int index = int(p_ctx.args.get("viewport_index", 0));
		if (index < 0 || index >= int(Node3DEditor::VIEWPORTS_COUNT)) {
			Dictionary data;
			data["param"] = "viewport_index";
			data["expected"] = "0..3";
			return _invalid("viewport_index is out of range", data);
		}
		Node3DEditorViewport *viewport = Node3DEditor::get_singleton() != nullptr ? Node3DEditor::get_singleton()->get_editor_viewport(index) : nullptr;
		if (viewport == nullptr) {
			return ToolResult::failure("precondition_failed", "the 3D viewport is not available");
		}
		Dictionary patch;
		if (p_ctx.args.has("position")) {
			Vector3 position;
			if (!_read_vector3(p_ctx.args["position"], position)) {
				Dictionary data;
				data["param"] = "position";
				data["expected"] = "[x,y,z] or {x,y,z}";
				return _invalid("camera position is malformed", data);
			}
			patch["position"] = position;
		}
		if (p_ctx.args.has("x_rotation")) {
			patch["x_rotation"] = float(double(p_ctx.args["x_rotation"]));
		}
		if (p_ctx.args.has("y_rotation")) {
			patch["y_rotation"] = float(double(p_ctx.args["y_rotation"]));
		}
		if (p_ctx.args.has("distance")) {
			const double distance = double(p_ctx.args["distance"]);
			if (distance <= 0.0) {
				Dictionary data;
				data["param"] = "distance";
				data["expected"] = "> 0";
				return _invalid("camera distance must be positive", data);
			}
			patch["distance"] = float(distance);
		}
		if (p_ctx.args.has("orthogonal")) {
			patch["orthogonal"] = bool(p_ctx.args["orthogonal"]);
		}
		if (patch.is_empty()) {
			return ToolResult::success(_camera_3d(index));
		}
		const Dictionary before = _camera_3d(index);
		if (!p_ctx.dry_run) {
			viewport->set_state(patch);
			viewport->get_controller()->update_camera(0);
		}
		Dictionary data;
		data["before"] = before;
		data["after"] = p_ctx.dry_run ? before : _camera_3d(index);
		data["applied"] = !p_ctx.dry_run;
		data["dry_run"] = p_ctx.dry_run;
		return ToolResult::success(data);
	}

	if (action == "screenshot") {
		String space = p_ctx.args.has("space") ? String(p_ctx.args["space"]).strip_edges().to_lower() : String();
		if (space.is_empty()) {
			space = _screen_key(_current_main_screen());
		}
		// "window" captures the editor frame; "screen" captures the whole display,
		// which is the only way to see a modal dialog that lives in its own OS window.
		if (space != "2d" && space != "3d" && space != "window" && space != "screen") {
			Dictionary data;
			data["param"] = "space";
			data["expected"] = "2d|3d|window|screen";
			data["got"] = space;
			return _invalid("screenshot needs a 2D, 3D, window or screen space", data);
		}
		const String view = p_ctx.args.has("view") ? String(p_ctx.args["view"]).strip_edges().to_lower() : String("current");
		if (view != "current" && view != "top" && view != "front" && view != "right" && view != "back") {
			Dictionary data;
			data["param"] = "view";
			data["expected"] = "current|top|front|right|back";
			data["got"] = view;
			return _invalid("unknown screenshot view", data);
		}
		if ((space == "window" || space == "screen") && view != "current") {
			Dictionary data;
			data["param"] = "view";
			data["reason"] = "window_current_only";
			return _invalid("fixed views are only available in the 3D viewport", data);
		}
		if (space == "2d" && view != "current") {
			Dictionary data;
			data["param"] = "view";
			data["reason"] = "2d_current_only";
			return _invalid("fixed views are only available in the 3D viewport", data);
		}
		const int index = int(p_ctx.args.get("viewport_index", 0));
		if (space == "3d" && (index < 0 || index >= int(Node3DEditor::VIEWPORTS_COUNT))) {
			Dictionary data;
			data["param"] = "viewport_index";
			data["expected"] = "0..3";
			return _invalid("viewport_index is out of range", data);
		}
		const int max_width = p_ctx.args.has("max_width") ? int(p_ctx.args["max_width"]) : 1280;
		if (max_width < 64 || max_width > 3840) {
			Dictionary data;
			data["param"] = "max_width";
			data["expected"] = "64..3840";
			return _invalid("max_width is out of range", data);
		}
		const bool include_image = p_ctx.args.has("include_image") ? bool(p_ctx.args["include_image"]) : false;
		const bool agent_stage = p_ctx.args.has("agent_stage") ? bool(p_ctx.args["agent_stage"]) : false;
		Array agent_node_paths;
		if (p_ctx.args.has("node_paths") && p_ctx.args["node_paths"].get_type() == Variant::ARRAY) {
			const Array raw_paths = p_ctx.args["node_paths"];
			for (int i = 0; i < raw_paths.size() && agent_node_paths.size() < MAX_AGENT_NODE_PATHS; i++) {
				if (raw_paths[i].get_type() == Variant::STRING) {
					const String path = String(raw_paths[i]).strip_edges();
					if (!path.is_empty()) {
						agent_node_paths.push_back(path);
					}
				}
			}
		}
		String save_to = p_ctx.args.has("save_to") ? String(p_ctx.args["save_to"]).strip_edges() : String();
		if (save_to.is_empty()) {
			save_to = _default_shot_path();
		}
		if (!save_to.to_lower().ends_with(".png")) {
			Dictionary data;
			data["param"] = "save_to";
			data["expected"] = "res:// or user://agent/ path ending in .png";
			return _invalid("screenshot save_to must end with .png", data);
		}
		PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(save_to);
		if (!resolved.ok) {
			Dictionary data;
			data["param"] = "save_to";
			data["path"] = save_to;
			return ToolResult::failure(resolved.error_code, resolved.error_message, data);
		}
		if (!resolved.logical.begins_with("user://agent/")) {
			Dictionary data;
			data["param"] = "save_to";
			data["expected"] = "user://agent/...png";
			data["got"] = resolved.logical;
			return _invalid("screenshots may only be written under user://agent/", data);
		}

		Dictionary data;
		data["space"] = space;
		data["view"] = view;
		data["path"] = resolved.logical;
		data["max_width"] = max_width;
		data["include_image"] = include_image;
		data["agent_stage"] = agent_stage;
		data["agent_nodes"] = agent_node_paths;
		if (p_ctx.dry_run) {
			data["would_capture"] = true;
			if (include_image) {
				data["would_include_image"] = true;
			}
			if (agent_stage) {
				data["would_overlay_nodes"] = agent_node_paths.size();
			}
			data["dry_run"] = true;
			return ToolResult::success(data);
		}

		if (DisplayServer::get_singleton() == nullptr || DisplayServer::get_singleton()->get_name() == "headless") {
			data["reason"] = "no_render_output";
			return ToolResult::failure("precondition_failed",
					"headless has no render output; run the editor with a window to capture a screenshot", data);
		}
		EditorInterface *editor_interface = EditorInterface::get_singleton();
		if (editor_interface == nullptr) {
			return ToolResult::failure("precondition_failed", "EditorInterface is not available");
		}

		Node3DEditorViewport *camera_vp = nullptr;
		Viewport *viewport = nullptr;
		if (space == "3d") {
			Node3DEditor *editor3d = Node3DEditor::get_singleton();
			camera_vp = editor3d != nullptr ? editor3d->get_editor_viewport(index) : nullptr;
			viewport = editor_interface->get_editor_viewport_3d(index);
			if (camera_vp == nullptr || viewport == nullptr) {
				data["reason"] = "viewport_unavailable";
				return ToolResult::failure("precondition_failed", "the 3D editor viewport is not available", data);
			}
		} else if (space == "2d") {
			viewport = editor_interface->get_editor_viewport_2d();
			if (viewport == nullptr) {
				data["reason"] = "viewport_unavailable";
				return ToolResult::failure("precondition_failed", "the 2D editor viewport is not available", data);
			}
		} else if (space == "window") {
			Window *editor_window = EditorNode::get_singleton() != nullptr ? EditorNode::get_singleton()->get_tree()->get_root() : nullptr;
			viewport = editor_window;
			if (viewport == nullptr) {
				data["reason"] = "viewport_unavailable";
				return ToolResult::failure("precondition_failed", "the editor window is not available", data);
			}
		}
		Ref<Image> image;
		if (space == "screen") {
			// Modal dialogs live in their own OS window, so neither the 2D/3D
			// viewport nor the main window texture contains them.
			image = DisplayServer::get_singleton()->screen_get_image(0);
		} else {
			const Ref<ViewportTexture> texture = viewport->get_texture();
			if (texture.is_null()) {
				data["reason"] = "no_render_output";
				return ToolResult::failure("precondition_failed", "the editor viewport has no readable texture", data);
			}
			image = texture->get_image();
		}

		Dictionary saved_camera;
		bool camera_moved = false;
		if (space == "3d" && view != "current") {
			real_t rx = 0.0f;
			real_t ry = 0.0f;
			if (!_view_rotation(view, rx, ry)) {
				Dictionary invalid;
				invalid["param"] = "view";
				return _invalid("unknown screenshot view", invalid);
			}
			saved_camera = camera_vp->get_state();
			Dictionary patch;
			patch["x_rotation"] = rx;
			patch["y_rotation"] = ry;
			patch["orthogonal"] = true;
			camera_vp->set_state(patch);
			Ref<View3DController> controller = camera_vp->get_controller();
			if (controller.is_valid()) {
				controller->update_camera(0);
			}
			camera_moved = true;
			// ViewportTexture::get_image() returns the previous finished frame.
			DisplayServer::get_singleton()->process_events();
			Main::iteration();
			Main::iteration();
		}

		if (image.is_null() || image->is_empty()) {
			if (camera_moved) {
				camera_vp->set_state(saved_camera);
				Ref<View3DController> controller = camera_vp->get_controller();
				if (controller.is_valid()) {
					controller->update_camera(0);
				}
			}
			data["reason"] = "no_render_output";
			return ToolResult::failure("precondition_failed", "the editor viewport texture is empty", data);
		}
		Ref<Image> agent_image = image;
		int agent_boxes = 0;
		Array agent_box_info;
		String agent_stage_reason;
		if (agent_stage) {
			if (view != "current") {
				agent_stage_reason = "fixed_view_has_no_projected_boxes";
			} else if (agent_node_paths.is_empty()) {
				agent_stage_reason = "no_node_paths";
			} else {
				// Project now, while the camera is still in the state that produced
				// this frame; restoring it first would shift the boxes.
				agent_image = PreviewService::decorate_image_with_nodes(
						image, agent_node_paths, &agent_boxes, &agent_box_info);
				if (agent_boxes == 0) {
					agent_stage_reason = "no_resolvable_nodes";
				}
			}
		}

		if (camera_moved) {
			camera_vp->set_state(saved_camera);
			Ref<View3DController> controller = camera_vp->get_controller();
			if (controller.is_valid()) {
				controller->update_camera(0);
			}
			const Dictionary after = camera_vp->get_state();
			if (!_view_state_matches(saved_camera, after)) {
				Dictionary fail;
				fail["reason"] = "camera_restore_failed";
				fail["before"] = saved_camera;
				fail["after"] = after;
				return ToolResult::failure("precondition_failed", "camera state was not restored; screenshot discarded", fail);
			}
		}

		_fit_width(image, max_width);
		if (agent_image != image) {
			_fit_width(agent_image, max_width);
		}
		const Error mkdir_error = DirAccess::make_dir_recursive_absolute(resolved.absolute.get_base_dir());
		if (mkdir_error != OK && mkdir_error != ERR_ALREADY_EXISTS) {
			data["reason"] = "write_failed";
			data["error"] = int(mkdir_error);
			return ToolResult::failure("io_error", "cannot create the screenshot directory", data);
		}
		const Error save_error = image->save_png(resolved.absolute);
		if (save_error != OK) {
			data["reason"] = "write_failed";
			data["error"] = int(save_error);
			return ToolResult::failure("io_error", "cannot write the screenshot PNG", data);
		}
		Error read_error = OK;
		const Vector<uint8_t> written = FileAccess::get_file_as_bytes(resolved.absolute, &read_error);
		if (read_error != OK) {
			data["reason"] = "read_back_failed";
			data["error"] = int(read_error);
			return ToolResult::failure("io_error", "screenshot written but cannot be read back", data);
		}

		data["absolute_path"] = resolved.absolute;
		data["width"] = image->get_width();
		data["height"] = image->get_height();
		data["bytes"] = int64_t(written.size());
		data["camera_restored"] = camera_moved;
		data["agent_boxes"] = agent_boxes;
		if (!agent_box_info.is_empty()) {
			data["agent_box_rects"] = agent_box_info;
		}
		if (!agent_stage_reason.is_empty()) {
			data["agent_stage_reason"] = agent_stage_reason;
		}
		if (include_image) {
			Vector<uint8_t> model_bytes = written;
			if (agent_boxes > 0 && agent_image.is_valid() && !agent_image->is_empty()) {
				model_bytes = agent_image->save_png_to_buffer();
			}
			data["mime"] = "image/png";
			data["encoding"] = "base64";
			data["base64"] = CoreBind::Marshalls::get_singleton()->raw_to_base64(model_bytes);
		}
		return ToolResult::success(data);
	}

	if (action == "select_box") {
		String space = p_ctx.args.has("space") ? String(p_ctx.args["space"]).strip_edges().to_lower() : String("2d");
		if (space != "2d" && space != "3d") {
			Dictionary data;
			data["param"] = "space";
			data["expected"] = "2d or 3d";
			data["got"] = space;
			return ToolResult::failure("unsupported", "editor.view select_box supports only the 2D and 3D editor viewports", data);
		}
		const int viewport_index = p_ctx.args.has("viewport_index") ? int(p_ctx.args["viewport_index"]) : 0;
		double x1 = 0.25;
		double y1 = 0.25;
		double x2 = 0.75;
		double y2 = 0.75;
		const bool in_range = _normalized(p_ctx.args, "x", x1, 0.25) && _normalized(p_ctx.args, "y", y1, 0.25) &&
				_normalized(p_ctx.args, "x2", x2, 0.75) && _normalized(p_ctx.args, "y2", y2, 0.75);
		if (!in_range || x2 <= x1 || y2 <= y1) {
			Dictionary data;
			data["param"] = "x/y/x2/y2";
			data["expected"] = "0..1 normalized with x2 > x and y2 > y";
			return _invalid("box coordinates must be normalized and ordered", data);
		}
		Dictionary data;
		data["space"] = space;
		const bool additive = p_ctx.args.has("additive") ? bool(p_ctx.args["additive"]) : false;
		data["additive"] = additive;
		if (space == "3d") {
			data["viewport_index"] = viewport_index;
		}
		Control *surface = _viewport_surface(space, viewport_index, data);
		if (surface == nullptr) {
			return ToolResult::failure("precondition_failed", "the editor viewport is not available", data);
		}
		const Size2 size = surface->get_size();
		if (size.x <= 0 || size.y <= 0) {
			data["reason"] = "viewport_has_no_size";
			return ToolResult::failure("precondition_failed", "the editor viewport has no size", data);
		}
		const Point2 from(x1 * size.x, y1 * size.y);
		const Point2 to(x2 * size.x, y2 * size.y);
		data["from"] = _point2_json(from);
		data["to"] = _point2_json(to);
		Array normalized;
		normalized.push_back(x1);
		normalized.push_back(y1);
		normalized.push_back(x2);
		normalized.push_back(y2);
		data["normalized"] = normalized;
		if (space == "2d") {
			SubViewport *scene_root = EditorNode::get_singleton() != nullptr ? EditorNode::get_singleton()->get_scene_root() : nullptr;
			if (scene_root != nullptr) {
				const Transform2D canvas_xform = scene_root->get_global_canvas_transform();
				data["world_from"] = _point2_json(canvas_xform.affine_inverse().xform(from));
				data["world_to"] = _point2_json(canvas_xform.affine_inverse().xform(to));
			}
		}
		if (p_ctx.dry_run) {
			data["would_select"] = true;
			data["dry_run"] = true;
			return ToolResult::success(data);
		}

		EditorInterface *editor_interface = EditorInterface::get_singleton();
		EditorSelection *selection = editor_interface != nullptr ? editor_interface->get_selection() : nullptr;
		if (selection == nullptr) {
			data["reason"] = "no_editor_selection";
			return ToolResult::failure("precondition_failed", "the editor selection is not available", data);
		}
		if (!additive) {
			selection->clear();
		}

		Error event_error = _emit_mouse_button(surface, from, true, additive);
		if (event_error != OK) {
			data["reason"] = "input_not_accepted";
			data["error"] = int(event_error);
			return ToolResult::failure("precondition_failed", "the editor viewport did not accept the box press", data);
		}
		for (int i = 1; i <= 4; i++) {
			const Point2 step = from.lerp(to, double(i) / 4.0);
			event_error = _emit_mouse_motion(surface, step, additive);
			if (event_error != OK) {
				data["reason"] = "input_not_accepted";
				data["error"] = int(event_error);
				return ToolResult::failure("precondition_failed", "the editor viewport did not accept the box drag", data);
			}
		}
		event_error = _emit_mouse_button(surface, to, false, additive);
		if (event_error != OK) {
			data["reason"] = "input_not_accepted";
			data["error"] = int(event_error);
			return ToolResult::failure("precondition_failed", "the editor viewport did not accept the box release", data);
		}
		Main::iteration();

		Node *root = editor_interface->get_edited_scene_root();
		const Array selected = _selected_node_paths(root, selection);
		data["selected"] = selected;
		data["selection_count"] = selected.size();
		data["box_selected"] = true;
		return ToolResult::success(data);
	}

	if (action == "rotate") {
		const int viewport_index = p_ctx.args.has("viewport_index") ? int(p_ctx.args["viewport_index"]) : 0;
		String axis_name = p_ctx.args.has("axis") ? String(p_ctx.args["axis"]).strip_edges().to_lower() : String();
		if (axis_name.is_empty()) {
			axis_name = "x";
		}
		int axis = _axis_index(axis_name);
		bool is_plane = false;
		const int plane_normal = axis < 0 ? _plane_normal_index(axis_name, is_plane) : -1;
		if (axis < 0 && !is_plane) {
			Dictionary data;
			data["param"] = "axis";
			data["expected"] = "x, y, z, xy, xz or yz";
			data["got"] = axis_name;
			return _invalid("rotate axis must be x, y, z, xy, xz or yz", data);
		}
		const double requested = p_ctx.args.has("rotation_degrees") ? double(p_ctx.args["rotation_degrees"]) : 15.0;
		if (!Math::is_finite(requested) || Math::abs(requested) < 0.000001 || Math::abs(requested) > 180.0) {
			Dictionary data;
			data["param"] = "rotation_degrees";
			data["expected"] = "non-zero, abs <= 180";
			data["got"] = requested;
			return _invalid("rotation must be non-zero and within 180 degrees", data);
		}

		Node3DEditor *editor3d = Node3DEditor::get_singleton();
		Node3DEditorViewport *viewport = editor3d != nullptr ? editor3d->get_editor_viewport(viewport_index) : nullptr;
		if (editor3d == nullptr || viewport == nullptr) {
			Dictionary data;
			data["viewport_index"] = viewport_index;
			data["reason"] = "viewport_not_available";
			return ToolResult::failure("precondition_failed", "the 3D editor viewport is not available", data);
		}
		LocalVector<Node3D *> targets;
		_collect_top_selected_node3d(targets);
		if (targets.is_empty()) {
			Dictionary data;
			data["reason"] = "node3d_selection_required";
			return ToolResult::failure("precondition_failed", "rotate needs at least one selected Node3D", data);
		}
		const Dictionary view_state = viewport->get_state();
		if (!bool(view_state.get("transform_gizmo", true)) || !editor3d->is_gizmo_visible()) {
			Dictionary data;
			data["reason"] = "transform_gizmo_hidden";
			return ToolResult::failure("precondition_failed", "the 3D transform gizmo is hidden", data);
		}

		editor3d->update_transform_gizmo();
		const Transform3D gizmo = editor3d->get_gizmo_transform();
		const int rotation_axis = is_plane ? plane_normal : axis;
		const Vector3 axis_world = gizmo.basis.get_column(rotation_axis).normalized();
		if (axis_world.length_squared() < 0.000001) {
			return ToolResult::failure("precondition_failed", "cannot measure the 3D rotation axis");
		}
		const bool multi = targets.size() > 1;
		const Vector3 pivot = multi ? gizmo.origin : targets[0]->get_global_transform().origin;
		const Basis rotation(axis_world, Math::deg_to_rad(requested));
		Node *root = EditorInterface::get_singleton() != nullptr ? EditorInterface::get_singleton()->get_edited_scene_root() : nullptr;

		LocalVector<Transform3D> before_list;
		for (Node3D *target : targets) {
			before_list.push_back(target->get_global_transform());
		}

		Dictionary data;
		data["space"] = "3d";
		data["viewport_index"] = viewport_index;
		data["axis"] = axis_name;
		if (is_plane) {
			data["plane"] = true;
		}
		data["rotation_degrees"] = requested;
		Camera3D *camera = viewport->get_camera_3d();
		Control *surface = viewport->get_surface();
		if (camera != nullptr && surface != nullptr) {
			const Size2 size = surface->get_size();
			const double gizmo_scale = size.x > 0 && size.y > 0 ? _gizmo_world_scale(viewport, gizmo, size.height) : 0.0;
			if (gizmo_scale > 0.0) {
				const Vector3 ring_point = _gizmo_ring_point(gizmo, rotation_axis, gizmo_scale * Node3DEditorConstants::GIZMO_CIRCLE_SIZE, 0.0);
				const Vector2 ring_screen = camera->unproject_position(ring_point);
				data["normalized_start"] = _point2_json(Point2(ring_screen.x / size.x, ring_screen.y / size.y));
			}
		}
		data["count"] = targets.size();
		data["pivot"] = _vec3_json(pivot);
		if (multi) {
			data["multi"] = true;
		} else {
			data["rotation_before"] = _vec3_json(targets[0]->get_rotation_degrees());
		}
		data["tool_mode"] = _tool_mode_3d(editor3d);
		if (p_ctx.dry_run) {
			data["would_rotate"] = true;
			data["dry_run"] = true;
			return ToolResult::success(data);
		}
		EditorUndoRedoManager *undo = EditorUndoRedoManager::get_singleton();
		if (undo == nullptr) {
			return ToolResult::failure("precondition_failed", "the editor undo manager is not available");
		}
		undo->create_action("Rotate");
		for (int i = 0; i < int(targets.size()); i++) {
			Transform3D after = before_list[i];
			after.basis = rotation * before_list[i].basis;
			if (multi) {
				after.origin = pivot + rotation.xform(before_list[i].origin - pivot);
			}
			undo->add_do_method(targets[i], "set_global_transform", after);
			undo->add_undo_method(targets[i], "set_global_transform", before_list[i]);
		}
		undo->commit_action();
		Main::iteration();

		bool rotated = false;
		Array entries;
		for (int i = 0; i < int(targets.size()); i++) {
			const Transform3D after_xform = targets[i]->get_global_transform();
			const Basis after_basis = after_xform.basis.orthonormalized();
			const Quaternion relative = Quaternion(after_basis) * Quaternion(before_list[i].basis.orthonormalized()).inverse();
			double angle_delta = Math::rad_to_deg(relative.get_angle());
			if (angle_delta > 180.0) {
				angle_delta -= 360.0;
			}
			if (relative.get_axis().dot(axis_world) < 0.0) {
				angle_delta = -Math::abs(angle_delta);
			}
			rotated = rotated || Math::abs(angle_delta) > 0.01;
			if (multi) {
				Dictionary entry;
				entry["path"] = _node_path(root, targets[i]);
				entry["rotation_before"] = _vec3_json(before_list[i].basis.get_euler() * (180.0 / Math::PI));
				entry["rotation_after"] = _vec3_json(targets[i]->get_rotation_degrees());
				entry["angle_delta"] = angle_delta;
				entries.push_back(entry);
			} else {
				data["rotation_after"] = _vec3_json(targets[i]->get_rotation_degrees());
				data["angle_delta"] = angle_delta;
			}
		}
		if (multi) {
			data["nodes"] = entries;
		}
		data["rotated"] = rotated;
		return ToolResult::success(data);
	}

	if (action == "scale") {
		const int viewport_index = p_ctx.args.has("viewport_index") ? int(p_ctx.args["viewport_index"]) : 0;
		String axis_name = p_ctx.args.has("axis") ? String(p_ctx.args["axis"]).strip_edges().to_lower() : String();
		if (axis_name.is_empty()) {
			axis_name = "x";
		}
		int axis = _axis_index(axis_name);
		bool is_plane = false;
		if (axis < 0) {
			_plane_normal_index(axis_name, is_plane);
		}
		if (axis < 0 && !is_plane) {
			Dictionary data;
			data["param"] = "axis";
			data["expected"] = "x, y, z, xy, xz or yz";
			data["got"] = axis_name;
			return _invalid("scale axis must be x, y, z, xy, xz or yz", data);
		}
		const double factor = p_ctx.args.has("scale_factor") ? double(p_ctx.args["scale_factor"]) : 1.25;
		if (!Math::is_finite(factor) || factor <= 0.0 || factor > 100.0 || Math::abs(factor - 1.0) < 0.000001) {
			Dictionary data;
			data["param"] = "scale_factor";
			data["expected"] = "> 0, <= 100, not 1";
			data["got"] = factor;
			return _invalid("scale factor must be positive, at most 100 and not 1", data);
		}

		Node3DEditor *editor3d = Node3DEditor::get_singleton();
		Node3DEditorViewport *viewport = editor3d != nullptr ? editor3d->get_editor_viewport(viewport_index) : nullptr;
		Control *surface = viewport != nullptr ? viewport->get_surface() : nullptr;
		if (editor3d == nullptr || viewport == nullptr || surface == nullptr) {
			Dictionary data;
			data["viewport_index"] = viewport_index;
			data["reason"] = "viewport_not_available";
			return ToolResult::failure("precondition_failed", "the 3D editor viewport is not available", data);
		}
		Camera3D *camera = viewport->get_camera_3d();
		LocalVector<Node3D *> targets;
		_collect_top_selected_node3d(targets);
		if (camera == nullptr || targets.is_empty()) {
			Dictionary data;
			data["reason"] = "node3d_selection_required";
			return ToolResult::failure("precondition_failed", "scale needs at least one selected Node3D", data);
		}
		const Size2 size = surface->get_size();
		if (size.x <= 0 || size.y <= 0) {
			Dictionary data;
			data["reason"] = "viewport_has_no_size";
			return ToolResult::failure("precondition_failed", "the 3D editor viewport has no size", data);
		}
		const Dictionary view_state = viewport->get_state();
		if (!bool(view_state.get("transform_gizmo", true)) || !editor3d->is_gizmo_visible()) {
			Dictionary data;
			data["reason"] = "transform_gizmo_hidden";
			return ToolResult::failure("precondition_failed", "the 3D transform gizmo is hidden", data);
		}

		const bool multi = targets.size() > 1;
		if (is_plane || multi) {
			Node *root = EditorInterface::get_singleton() != nullptr ? EditorInterface::get_singleton()->get_edited_scene_root() : nullptr;
			LocalVector<Vector3> before_list;
			for (Node3D *target : targets) {
				const Vector3 before = target->get_scale();
				before_list.push_back(before);
			}
			Dictionary data;
			data["space"] = "3d";
			data["viewport_index"] = viewport_index;
			data["axis"] = axis_name;
			if (is_plane) {
				data["plane"] = true;
			}
			data["direct"] = true;
			data["scale_factor"] = factor;
			data["count"] = targets.size();
			if (multi) {
				data["multi"] = true;
			} else {
				data["scale_before"] = _vec3_json(before_list[0]);
			}
			data["tool_mode"] = _tool_mode_3d(editor3d);
			if (p_ctx.dry_run) {
				data["would_scale"] = true;
				data["dry_run"] = true;
				return ToolResult::success(data);
			}
			EditorUndoRedoManager *undo = EditorUndoRedoManager::get_singleton();
			if (undo == nullptr) {
				return ToolResult::failure("precondition_failed", "the editor undo manager is not available");
			}
			undo->create_action("Scale");
			for (int i = 0; i < int(targets.size()); i++) {
				Vector3 after = before_list[i];
				if (is_plane) {
					if (axis_name.contains("x")) {
						after.x *= factor;
					}
					if (axis_name.contains("y")) {
						after.y *= factor;
					}
					if (axis_name.contains("z")) {
						after.z *= factor;
					}
				} else {
					after[axis] *= factor;
				}
				undo->add_do_method(targets[i], "set_scale", after);
				undo->add_undo_method(targets[i], "set_scale", before_list[i]);
			}
			undo->commit_action();
			Main::iteration();

			bool scaled = false;
			Array entries;
			for (int i = 0; i < int(targets.size()); i++) {
				const Vector3 applied = targets[i]->get_scale();
				scaled = scaled || applied.distance_to(before_list[i]) > 0.0001;
				if (multi) {
					Dictionary entry;
					entry["path"] = _node_path(root, targets[i]);
					entry["scale_before"] = _vec3_json(before_list[i]);
					entry["scale_after"] = _vec3_json(applied);
					entry["delta"] = _vec3_json(applied - before_list[i]);
					entries.push_back(entry);
				} else {
					data["scale_after"] = _vec3_json(applied);
					data["delta"] = _vec3_json(applied - before_list[i]);
				}
			}
			if (multi) {
				data["nodes"] = entries;
			}
			data["scaled"] = scaled;
			return ToolResult::success(data);
		}
		Node3D *selected = targets[0];

		editor3d->update_transform_gizmo();
		const Transform3D gizmo = editor3d->get_gizmo_transform();
		const double gizmo_scale = _gizmo_world_scale(viewport, gizmo, size.height);
		if (gizmo_scale <= 0.0) {
			return ToolResult::failure("precondition_failed", "cannot measure the 3D transform gizmo");
		}
		const Vector3 axis_world = gizmo.basis.get_column(axis).normalized();
		const double radius_world = gizmo_scale * (Node3DEditorConstants::GIZMO_SCALE_OFFSET + Node3DEditorConstants::GIZMO_SCALE_SIZE * 0.5);
		const Vector3 grabber = gizmo.origin + axis_world * radius_world;
		const Vector3 target = grabber + axis_world * radius_world * (factor - 1.0);
		const Vector2 start = camera->unproject_position(grabber);
		const Vector2 end = camera->unproject_position(target);
		if (start.x < 0 || start.y < 0 || start.x > size.x || start.y > size.y) {
			Dictionary data;
			data["reason"] = "gizmo_outside_viewport";
			data["start"] = _point2_json(start);
			data["end"] = _point2_json(end);
			data["viewport_size"] = _point2_json(size);
			return ToolResult::failure("precondition_failed", "the 3D scale gizmo is outside the viewport", data);
		}

		Dictionary data;
		data["space"] = "3d";
		data["viewport_index"] = viewport_index;
		data["axis"] = axis_name;
		data["scale_factor"] = factor;
		data["start"] = _point2_json(start);
		data["end"] = _point2_json(end);
		data["normalized_start"] = _point2_json(Point2(start.x / size.x, start.y / size.y));
		data["normalized_end"] = _point2_json(Point2(end.x / size.x, end.y / size.y));
		const String previous_mode = _tool_mode_3d(editor3d);
		data["tool_mode_before"] = previous_mode;
		const Vector3 before = selected->get_scale();
		data["scale_before"] = _vec3_json(before);
		if (p_ctx.dry_run) {
			data["would_scale"] = true;
			data["would_switch_tool_mode"] = previous_mode != "scale";
			data["dry_run"] = true;
			return ToolResult::success(data);
		}
		if (previous_mode != "scale" && !_set_tool_mode_3d("scale")) {
			Dictionary failure;
			failure["reason"] = "tool_mode_unavailable";
			failure["tool_mode_before"] = previous_mode;
			return ToolResult::failure("precondition_failed", "cannot switch the 3D editor to scale mode", failure);
		}
		if (previous_mode != "scale") {
			Main::iteration();
			editor3d->update_transform_gizmo();
		}
		auto restore_tool_mode = [&]() {
			if (previous_mode != "scale") {
				_set_tool_mode_3d(previous_mode);
			}
			data["tool_mode_after"] = _tool_mode_3d(editor3d);
		};

		const Error press_error = _emit_mouse_button(surface, start, true);
		if (press_error != OK) {
			restore_tool_mode();
			data["reason"] = "input_not_accepted";
			data["error"] = int(press_error);
			return ToolResult::failure("precondition_failed", "the 3D viewport did not accept the scale press", data);
		}
		const Point2 delta = end - start;
		for (int i = 1; i <= 4; i++) {
			const Point2 motion = start + delta * (double(i) / 4.0);
			const Error motion_error = _emit_mouse_motion(surface, motion);
			if (motion_error != OK) {
				restore_tool_mode();
				data["reason"] = "input_not_accepted";
				data["error"] = int(motion_error);
				return ToolResult::failure("precondition_failed", "the 3D viewport did not accept the scale motion", data);
			}
		}
		const Error release_error = _emit_mouse_button(surface, end, false);
		if (release_error != OK) {
			restore_tool_mode();
			data["reason"] = "input_not_accepted";
			data["error"] = int(release_error);
			return ToolResult::failure("precondition_failed", "the 3D viewport did not accept the scale release", data);
		}
		Main::iteration();
		const Vector3 after = selected->get_scale();
		data["scale_after"] = _vec3_json(after);
		data["delta"] = _vec3_json(after - before);
		data["scaled"] = after.distance_to(before) > 0.0001;
		restore_tool_mode();
		return ToolResult::success(data);
	}

	if (action == "translate") {
		const int viewport_index = p_ctx.args.has("viewport_index") ? int(p_ctx.args["viewport_index"]) : 0;
		String axis_name = p_ctx.args.has("axis") ? String(p_ctx.args["axis"]).strip_edges().to_lower() : String();
		if (axis_name.is_empty()) {
			axis_name = "x";
		}
		int axis = _axis_index(axis_name);
		bool is_plane = false;
		const int plane_normal = axis < 0 ? _plane_normal_index(axis_name, is_plane) : -1;
		if (axis < 0 && !is_plane) {
			Dictionary data;
			data["param"] = "axis";
			data["expected"] = "x, y, z, xy, xz or yz";
			data["got"] = axis_name;
			return _invalid("translate axis must be x, y, z, xy, xz or yz", data);
		}
		const double distance = p_ctx.args.has("translate_distance") ? double(p_ctx.args["translate_distance"]) : 1.0;
		if (!Math::is_finite(distance) || Math::abs(distance) < 0.000001 || Math::abs(distance) > 1000.0) {
			Dictionary data;
			data["param"] = "translate_distance";
			data["expected"] = "non-zero, abs <= 1000";
			data["got"] = distance;
			return _invalid("translate distance must be non-zero and within 1000 units", data);
		}

		Node3DEditor *editor3d = Node3DEditor::get_singleton();
		Node3DEditorViewport *viewport = editor3d != nullptr ? editor3d->get_editor_viewport(viewport_index) : nullptr;
		Control *surface = viewport != nullptr ? viewport->get_surface() : nullptr;
		if (editor3d == nullptr || viewport == nullptr || surface == nullptr) {
			Dictionary data;
			data["viewport_index"] = viewport_index;
			data["reason"] = "viewport_not_available";
			return ToolResult::failure("precondition_failed", "the 3D editor viewport is not available", data);
		}
		Camera3D *camera = viewport->get_camera_3d();
		LocalVector<Node3D *> targets;
		_collect_top_selected_node3d(targets);
		if (camera == nullptr || targets.is_empty()) {
			Dictionary data;
			data["reason"] = "node3d_selection_required";
			return ToolResult::failure("precondition_failed", "translate needs at least one selected Node3D", data);
		}
		const Size2 size = surface->get_size();
		if (size.x <= 0 || size.y <= 0) {
			Dictionary data;
			data["reason"] = "viewport_has_no_size";
			return ToolResult::failure("precondition_failed", "the 3D editor viewport has no size", data);
		}
		const Dictionary view_state = viewport->get_state();
		if (!bool(view_state.get("transform_gizmo", true)) || !editor3d->is_gizmo_visible()) {
			Dictionary data;
			data["reason"] = "transform_gizmo_hidden";
			return ToolResult::failure("precondition_failed", "the 3D transform gizmo is hidden", data);
		}

		const bool multi = targets.size() > 1;
		if (is_plane || multi) {
			editor3d->update_transform_gizmo();
			const Transform3D gizmo = editor3d->get_gizmo_transform();
			Vector3 offset;
			if (is_plane) {
				const Vector3 ivec2 = gizmo.basis.get_column((plane_normal + 1) % 3).normalized();
				const Vector3 ivec3 = gizmo.basis.get_column((plane_normal + 2) % 3).normalized();
				offset = (ivec2 + ivec3).normalized() * distance;
			} else {
				offset = gizmo.basis.get_column(axis).normalized() * distance;
			}
			Node *root = EditorInterface::get_singleton() != nullptr ? EditorInterface::get_singleton()->get_edited_scene_root() : nullptr;
			LocalVector<Transform3D> before_list;
			for (Node3D *target : targets) {
				before_list.push_back(target->get_global_transform());
			}
			Dictionary data;
			data["space"] = "3d";
			data["viewport_index"] = viewport_index;
			data["axis"] = axis_name;
			if (is_plane) {
				data["plane"] = true;
			}
			data["direct"] = true;
			data["distance"] = distance;
			data["count"] = targets.size();
			if (multi) {
				data["multi"] = true;
			} else {
				data["before"] = _vec3_json(before_list[0].origin);
			}
			data["tool_mode"] = _tool_mode_3d(editor3d);
			if (p_ctx.dry_run) {
				data["would_translate"] = true;
				data["dry_run"] = true;
				return ToolResult::success(data);
			}
			EditorUndoRedoManager *undo = EditorUndoRedoManager::get_singleton();
			if (undo == nullptr) {
				return ToolResult::failure("precondition_failed", "the editor undo manager is not available");
			}
			undo->create_action("Translate");
			for (int i = 0; i < int(targets.size()); i++) {
				Transform3D after = before_list[i];
				after.origin += offset;
				undo->add_do_method(targets[i], "set_global_transform", after);
				undo->add_undo_method(targets[i], "set_global_transform", before_list[i]);
			}
			undo->commit_action();
			Main::iteration();

			bool translated = false;
			Array entries;
			for (int i = 0; i < int(targets.size()); i++) {
				const Vector3 applied = targets[i]->get_global_transform().origin;
				translated = translated || applied.distance_to(before_list[i].origin) > 0.0001;
				if (multi) {
					Dictionary entry;
					entry["path"] = _node_path(root, targets[i]);
					entry["before"] = _vec3_json(before_list[i].origin);
					entry["after"] = _vec3_json(applied);
					entry["delta"] = _vec3_json(applied - before_list[i].origin);
					entries.push_back(entry);
				} else {
					data["after"] = _vec3_json(applied);
					data["delta"] = _vec3_json(applied - before_list[i].origin);
				}
			}
			if (multi) {
				data["nodes"] = entries;
			}
			data["translated"] = translated;
			return ToolResult::success(data);
		}
		Node3D *selected = targets[0];

		editor3d->update_transform_gizmo();
		const Transform3D gizmo = editor3d->get_gizmo_transform();
		const double gizmo_scale = _gizmo_world_scale(viewport, gizmo, size.height);
		if (gizmo_scale <= 0.0) {
			return ToolResult::failure("precondition_failed", "cannot measure the 3D transform gizmo");
		}
		const Vector3 axis_world = gizmo.basis.get_column(axis).normalized();
		const Vector3 grabber = gizmo.origin + axis_world * gizmo_scale * (Node3DEditorConstants::GIZMO_ARROW_OFFSET + Node3DEditorConstants::GIZMO_ARROW_SIZE * 0.5);
		const Vector3 target = grabber + axis_world * distance;
		const Vector2 start = camera->unproject_position(grabber);
		const Vector2 end = camera->unproject_position(target);
		if (start.x < 0 || start.y < 0 || start.x > size.x || start.y > size.y) {
			Dictionary data;
			data["reason"] = "gizmo_outside_viewport";
			data["start"] = _point2_json(start);
			data["end"] = _point2_json(end);
			data["viewport_size"] = _point2_json(size);
			return ToolResult::failure("precondition_failed", "the 3D transform gizmo is outside the viewport", data);
		}

		Dictionary data;
		data["space"] = "3d";
		data["viewport_index"] = viewport_index;
		data["axis"] = axis_name;
		data["distance"] = distance;
		data["start"] = _point2_json(start);
		data["end"] = _point2_json(end);
		data["normalized_start"] = _point2_json(Point2(start.x / size.x, start.y / size.y));
		data["normalized_end"] = _point2_json(Point2(end.x / size.x, end.y / size.y));
		const String previous_mode = _tool_mode_3d(editor3d);
		data["tool_mode_before"] = previous_mode;
		const Vector3 before = selected->get_global_transform().origin;
		data["before"] = _vec3_json(before);
		if (p_ctx.dry_run) {
			data["would_translate"] = true;
			data["would_switch_tool_mode"] = previous_mode != "move";
			data["dry_run"] = true;
			return ToolResult::success(data);
		}
		if (previous_mode != "move" && !_set_tool_mode_3d("move")) {
			Dictionary failure;
			failure["reason"] = "tool_mode_unavailable";
			failure["tool_mode_before"] = previous_mode;
			return ToolResult::failure("precondition_failed", "cannot switch the 3D editor to move mode", failure);
		}
		if (previous_mode != "move") {
			Main::iteration();
			editor3d->update_transform_gizmo();
		}
		auto restore_tool_mode = [&]() {
			if (previous_mode != "move") {
				_set_tool_mode_3d(previous_mode);
			}
			data["tool_mode_after"] = _tool_mode_3d(editor3d);
		};

		const Error press_error = _emit_mouse_button(surface, start, true);
		if (press_error != OK) {
			restore_tool_mode();
			data["reason"] = "input_not_accepted";
			data["error"] = int(press_error);
			return ToolResult::failure("precondition_failed", "the 3D viewport did not accept the gizmo press", data);
		}
		const Point2 delta = end - start;
		for (int i = 1; i <= 4; i++) {
			const Point2 motion = start + delta * (double(i) / 4.0);
			const Error motion_error = _emit_mouse_motion(surface, motion);
			if (motion_error != OK) {
				restore_tool_mode();
				data["reason"] = "input_not_accepted";
				data["error"] = int(motion_error);
				return ToolResult::failure("precondition_failed", "the 3D viewport did not accept the gizmo motion", data);
			}
		}
		const Error release_error = _emit_mouse_button(surface, end, false);
		if (release_error != OK) {
			restore_tool_mode();
			data["reason"] = "input_not_accepted";
			data["error"] = int(release_error);
			return ToolResult::failure("precondition_failed", "the 3D viewport did not accept the gizmo release", data);
		}
		Main::iteration();
		const Vector3 after = selected->get_global_transform().origin;
		data["after"] = _vec3_json(after);
		data["delta"] = _vec3_json(after - before);
		data["translated"] = after.distance_to(before) > 0.0001;
		restore_tool_mode();
		return ToolResult::success(data);
	}

	if (action == "zoom") {
		String space = p_ctx.args.has("space") ? String(p_ctx.args["space"]).strip_edges().to_lower() : String();
		if (space.is_empty()) {
			space = "2d";
		}
		if (space != "2d") {
			Dictionary data;
			data["param"] = "space";
			data["expected"] = "2d";
			data["got"] = space;
			return ToolResult::failure("unsupported", "editor.view zoom currently supports only the 2D viewport", data);
		}
		int steps = 1;
		if (p_ctx.args.has("steps")) {
			steps = int(p_ctx.args["steps"]);
		}
		if (steps == 0) {
			Dictionary data;
			data["param"] = "steps";
			data["expected"] = "non-zero -16..16";
			return _invalid("zoom steps must be non-zero", data);
		}
		double x = 0.5;
		double y = 0.5;
		if (!_normalized(p_ctx.args, "x", x, 0.5) || !_normalized(p_ctx.args, "y", y, 0.5)) {
			Dictionary data;
			data["param"] = "x/y";
			data["expected"] = "0..1 normalized";
			return _invalid("zoom coordinates must be normalized", data);
		}
		Dictionary data;
		data["space"] = "2d";
		data["steps"] = steps;
		CanvasItemEditor *canvas = CanvasItemEditor::get_singleton();
		Control *surface = _viewport_surface("2d", 0, data);
		if (surface == nullptr || canvas == nullptr) {
			return ToolResult::failure("precondition_failed", "the 2D editor viewport is not available", data);
		}
		const Size2 size = surface->get_size();
		if (size.x <= 0 || size.y <= 0) {
			data["reason"] = "viewport_has_no_size";
			return ToolResult::failure("precondition_failed", "the 2D editor viewport has no size", data);
		}
		const Point2 point(x * size.x, y * size.y);
		data["point"] = _point2_json(point);
		data["zoom_before"] = canvas->get_zoom();
		if (p_ctx.dry_run) {
			data["would_zoom"] = true;
			data["dry_run"] = true;
			return ToolResult::success(data);
		}
		const bool up = steps > 0;
		const int count = Math::abs(steps);
		for (int i = 0; i < count; i++) {
			const Error event_error = _emit_wheel(surface, point, up);
			if (event_error != OK) {
				data["reason"] = "input_not_accepted";
				data["error"] = int(event_error);
				return ToolResult::failure("precondition_failed", "the 2D viewport did not accept the zoom wheel", data);
			}
		}
		Main::iteration();
		data["zoom_after"] = canvas->get_zoom();
		data["zoomed"] = !Math::is_equal_approx(double(data["zoom_before"]), double(data["zoom_after"]));
		return ToolResult::success(data);
	}

	if (action == "drag") {
		String space = p_ctx.args.has("space") ? String(p_ctx.args["space"]).strip_edges().to_lower() : String("2d");
		if (space != "2d" && space != "3d") {
			Dictionary data;
			data["param"] = "space";
			data["expected"] = "2d or 3d";
			data["got"] = space;
			return ToolResult::failure("unsupported", "editor.view drag supports the 2D and 3D editor viewports", data);
		}
		int viewport_index = 0;
		if (p_ctx.args.has("viewport_index")) {
			if (p_ctx.args["viewport_index"].get_type() != Variant::INT) {
				return _invalid("viewport_index must be an int", Dictionary());
			}
			const int64_t requested_index = p_ctx.args["viewport_index"];
			if (requested_index < 0 || requested_index > 3) {
				return _invalid("viewport_index must be between 0 and 3", Dictionary());
			}
			viewport_index = int(requested_index);
		}
		double x1 = 0.5;
		double y1 = 0.5;
		double x2 = 0.75;
		double y2 = 0.75;
		const bool in_range = _normalized(p_ctx.args, "x", x1, 0.5) && _normalized(p_ctx.args, "y", y1, 0.5) &&
				_normalized(p_ctx.args, "x2", x2, 0.75) && _normalized(p_ctx.args, "y2", y2, 0.75);
		if (!in_range || (x1 == x2 && y1 == y2)) {
			Dictionary data;
			data["param"] = "x/y/x2/y2";
			data["expected"] = "0..1 normalized with different start and end";
			return _invalid("drag coordinates must be normalized and non-zero", data);
		}
		Dictionary data;
		data["space"] = space;
		data["viewport_index"] = viewport_index;
		Control *surface = _viewport_surface(space, viewport_index, data);
		if (surface == nullptr) {
			return ToolResult::failure("precondition_failed", "the editor viewport is not available", data);
		}
		const Size2 size = surface->get_size();
		if (size.x <= 0 || size.y <= 0) {
			data["reason"] = "viewport_has_no_size";
			return ToolResult::failure("precondition_failed", "the editor viewport has no size", data);
		}
		const Point2 from(x1 * size.x, y1 * size.y);
		const Point2 to(x2 * size.x, y2 * size.y);
		data["from"] = _point2_json(from);
		data["to"] = _point2_json(to);
		Array normalized;
		normalized.push_back(x1);
		normalized.push_back(y1);
		normalized.push_back(x2);
		normalized.push_back(y2);
		data["normalized"] = normalized;

		const bool deterministic = p_ctx.args.has("deterministic") ? bool(p_ctx.args["deterministic"]) : false;
		data["deterministic"] = deterministic;
		if (space == "3d" && deterministic) {
			Node3DEditor *editor3d = Node3DEditor::get_singleton();
			Node3DEditorViewport *viewport = editor3d != nullptr ? editor3d->get_editor_viewport(viewport_index) : nullptr;
			Camera3D *camera = viewport != nullptr ? viewport->get_camera_3d() : nullptr;
			LocalVector<Node3D *> targets;
			_collect_top_selected_node3d(targets);
			if (editor3d == nullptr || viewport == nullptr || camera == nullptr || targets.is_empty()) {
				data["reason"] = "node3d_selection_required";
				return ToolResult::failure("precondition_failed", "deterministic 3D drag needs a selected Node3D and a live 3D viewport", data);
			}
			editor3d->update_transform_gizmo();
			const Transform3D gizmo = editor3d->get_gizmo_transform();
			const double gizmo_scale = _gizmo_world_scale(viewport, gizmo, size.height);
			if (gizmo_scale <= 0.0) {
				data["reason"] = "gizmo_unmeasurable";
				return ToolResult::failure("precondition_failed", "cannot measure the 3D transform gizmo", data);
			}
			String gizmo_kind = p_ctx.args.has("gizmo") ? String(p_ctx.args["gizmo"]).strip_edges().to_lower() : String("translate");
			if (gizmo_kind != "translate" && gizmo_kind != "rotate" && gizmo_kind != "scale") {
				Dictionary invalid;
				invalid["param"] = "gizmo";
				invalid["expected"] = "translate, rotate or scale";
				invalid["got"] = gizmo_kind;
				return _invalid("deterministic gizmo must be translate, rotate or scale", invalid);
			}
			int best_axis = -1;
			double best_px = 1e9;
			Vector2 best_screen;
			Array candidates;
			if (gizmo_kind == "rotate") {
				for (int axis_index = 0; axis_index < 3; axis_index++) {
					double axis_best_px = 1e9;
					Vector2 axis_best_screen;
					for (int step = 0; step < 72; step++) {
						const double angle = (Math::PI * 2.0) * double(step) / 72.0;
						const Vector3 ring = _gizmo_ring_point(gizmo, axis_index, gizmo_scale * Node3DEditorConstants::GIZMO_CIRCLE_SIZE, angle);
						const Vector2 screen = camera->unproject_position(ring);
						const double px = screen.distance_to(from);
						if (px < axis_best_px) {
							axis_best_px = px;
							axis_best_screen = screen;
						}
					}
					Dictionary candidate;
					candidate["axis"] = String("xyz").substr(axis_index, 1);
					candidate["screen"] = _point2_json(axis_best_screen);
					candidate["distance_px"] = axis_best_px;
					candidates.push_back(candidate);
					if (axis_best_px < best_px) {
						best_px = axis_best_px;
						best_axis = axis_index;
						best_screen = axis_best_screen;
					}
				}
			} else {
				const double offset = gizmo_kind == "scale"
						? Node3DEditorConstants::GIZMO_SCALE_OFFSET + Node3DEditorConstants::GIZMO_SCALE_SIZE * 0.5
						: Node3DEditorConstants::GIZMO_ARROW_OFFSET + Node3DEditorConstants::GIZMO_ARROW_SIZE * 0.5;
				for (int axis_index = 0; axis_index < 3; axis_index++) {
					const Vector3 axis_world = gizmo.basis.get_column(axis_index).normalized();
					const Vector3 grabber = gizmo.origin + axis_world * gizmo_scale * offset;
					const Vector2 screen = camera->unproject_position(grabber);
					const double px = screen.distance_to(from);
					Dictionary candidate;
					candidate["axis"] = String("xyz").substr(axis_index, 1);
					candidate["screen"] = _point2_json(screen);
					candidate["distance_px"] = px;
					candidates.push_back(candidate);
					if (px < best_px) {
						best_px = px;
						best_axis = axis_index;
						best_screen = screen;
					}
				}
			}
			data["gizmo"] = gizmo_kind;
			data["hit_candidates"] = candidates;
			data["hit_screen"] = _point2_json(best_screen);
			data["hit_distance_px"] = best_px;
			if (best_axis < 0 || best_px > 16.0) {
				data["reason"] = "gizmo_not_hit";
				data["expected"] = gizmo_kind == "rotate"
						? "drag start within 16 px of a rotation ring"
						: gizmo_kind == "scale" ? "drag start within 16 px of a scale handle" : "drag start within 16 px of a translation arrow";
				return ToolResult::failure("precondition_failed", "the 3D drag did not start on the requested transform gizmo", data);
			}
			const String hit_axis = String("xyz").substr(best_axis, 1);
			const Vector3 axis_world = gizmo.basis.get_column(best_axis).normalized();
			const Vector3 grabber = gizmo.origin + axis_world * gizmo_scale *
					(gizmo_kind == "scale"
									? Node3DEditorConstants::GIZMO_SCALE_OFFSET + Node3DEditorConstants::GIZMO_SCALE_SIZE * 0.5
									: Node3DEditorConstants::GIZMO_ARROW_OFFSET + Node3DEditorConstants::GIZMO_ARROW_SIZE * 0.5);
			const Vector2 grabber_screen = camera->unproject_position(grabber);
			const Vector2 plus_screen = camera->unproject_position(grabber + axis_world * gizmo_scale);
			const Vector2 screen_axis = plus_screen - grabber_screen;
			Dictionary sub_args;
			const Array keys = p_ctx.args.keys();
			for (int i = 0; i < keys.size(); i++) {
				sub_args[keys[i]] = p_ctx.args[keys[i]];
			}
			sub_args["axis"] = hit_axis;
			ToolResult applied;
			if (gizmo_kind == "translate") {
				double distance = 0.0;
				const double requested_distance = p_ctx.args.has("drag_distance") ? double(p_ctx.args["drag_distance"]) : 0.0;
				if (Math::abs(requested_distance) > 0.000001) {
					distance = requested_distance;
				} else if (screen_axis.length() > 0.01) {
					distance = (to - from).dot(screen_axis.normalized()) * (gizmo_scale / screen_axis.length());
				}
				if (!Math::is_finite(distance) || Math::abs(distance) < 0.000001) {
					data["reason"] = "zero_drag_distance";
					data["distance"] = distance;
					return ToolResult::failure("invalid_params", "the drag projects to a zero translation distance", data);
				}
				data["distance"] = distance;
				sub_args["action"] = "translate";
				sub_args["translate_distance"] = distance;
				ToolContext sub_ctx = p_ctx;
				sub_ctx.args = sub_args;
				applied = tool_editor_view(sub_ctx);
				applied.data["drag_distance"] = distance;
			} else if (gizmo_kind == "rotate") {
				double degrees = 0.0;
				if (p_ctx.args.has("rotation_degrees") && Math::abs(double(p_ctx.args["rotation_degrees"])) > 0.000001) {
					degrees = double(p_ctx.args["rotation_degrees"]);
				} else {
					const Vector2 center = camera->unproject_position(gizmo.origin);
					const Vector2 a = from - center;
					const Vector2 b = to - center;
					if (a.length() < 0.01 || b.length() < 0.01) {
						data["reason"] = "zero_drag_rotation";
						return ToolResult::failure("invalid_params", "the drag has no usable rotation angle around the gizmo", data);
					}
					degrees = Math::rad_to_deg(Math::angle_difference(a.angle(), b.angle()));
				}
				if (!Math::is_finite(degrees) || Math::abs(degrees) < 0.000001 || Math::abs(degrees) > 180.0) {
					data["reason"] = "zero_drag_rotation";
					data["rotation_degrees"] = degrees;
					return ToolResult::failure("invalid_params", "the drag rotation must be non-zero and within 180 degrees", data);
				}
				data["rotation_degrees"] = degrees;
				sub_args["action"] = "rotate";
				sub_args["rotation_degrees"] = degrees;
				ToolContext sub_ctx = p_ctx;
				sub_ctx.args = sub_args;
				applied = tool_editor_view(sub_ctx);
			} else {
				double factor = p_ctx.args.has("scale_factor") ? double(p_ctx.args["scale_factor"]) : 1.0;
				if (Math::abs(factor - 1.0) < 0.000001) {
					if (screen_axis.length() < 0.01) {
						data["reason"] = "zero_drag_scale";
						return ToolResult::failure("invalid_params", "the drag has no usable scale distance", data);
					}
					const double projected = (to - from).dot(screen_axis.normalized());
					const double world_delta = projected * (gizmo_scale / screen_axis.length());
					factor = 1.0 + world_delta / (gizmo_scale * (Node3DEditorConstants::GIZMO_SCALE_OFFSET + Node3DEditorConstants::GIZMO_SCALE_SIZE * 0.5));
				}
				if (!Math::is_finite(factor) || factor <= 0.0 || factor > 100.0 || Math::abs(factor - 1.0) < 0.000001) {
					data["reason"] = "zero_drag_scale";
					data["scale_factor"] = factor;
					return ToolResult::failure("invalid_params", "the drag scale factor must be positive, at most 100 and not 1", data);
				}
				data["scale_factor"] = factor;
				sub_args["action"] = "scale";
				sub_args["scale_factor"] = factor;
				ToolContext sub_ctx = p_ctx;
				sub_ctx.args = sub_args;
				applied = tool_editor_view(sub_ctx);
			}
			applied.data["gizmo_hit"] = true;
			applied.data["gizmo"] = gizmo_kind;
			applied.data["hit_axis"] = hit_axis;
			applied.data["hit_distance_px"] = best_px;
			applied.data["deterministic_drag"] = true;
			return applied;
		}

		EditorInterface *editor_interface = EditorInterface::get_singleton();
		Node *root = editor_interface != nullptr ? editor_interface->get_edited_scene_root() : nullptr;
		EditorSelection *selection = editor_interface != nullptr ? editor_interface->get_selection() : nullptr;
		Array selected_before = _selected_node_paths(root, selection);
		data["selected_before"] = selected_before;
		if (space == "2d") {
			SubViewport *scene_root = EditorNode::get_singleton() != nullptr ? EditorNode::get_singleton()->get_scene_root() : nullptr;
			if (scene_root == nullptr) {
				data["reason"] = "no_scene_root";
				return ToolResult::failure("precondition_failed", "the 2D scene root is not available", data);
			}
			const Transform2D canvas_xform = scene_root->get_global_canvas_transform();
			data["world_from"] = _point2_json(canvas_xform.affine_inverse().xform(from));
			data["world_to"] = _point2_json(canvas_xform.affine_inverse().xform(to));
		}
		if (p_ctx.dry_run) {
			data["would_drag"] = true;
			data["dry_run"] = true;
			return ToolResult::success(data);
		}

		Error event_error = _emit_mouse_button(surface, from, true);
		if (event_error != OK) {
			data["reason"] = "input_not_accepted";
			data["error"] = int(event_error);
			return ToolResult::failure("precondition_failed", "the editor viewport did not accept the drag press", data);
		}
		for (int i = 1; i <= 4; i++) {
			const Point2 step = from.lerp(to, double(i) / 4.0);
			event_error = _emit_mouse_motion(surface, step);
			if (event_error != OK) {
				data["reason"] = "input_not_accepted";
				data["error"] = int(event_error);
				return ToolResult::failure("precondition_failed", "the editor viewport did not accept the drag motion", data);
			}
		}
		event_error = _emit_mouse_button(surface, to, false);
		if (event_error != OK) {
			data["reason"] = "input_not_accepted";
			data["error"] = int(event_error);
			return ToolResult::failure("precondition_failed", "the editor viewport did not accept the drag release", data);
		}
		Main::iteration();

		const Array selected = _selected_node_paths(root, selection);
		data["selected"] = selected;
		data["selection_count"] = selected.size();
		data["dragged"] = true;
		return ToolResult::success(data);
	}

	if (action == "click") {
		String space = p_ctx.args.has("space") ? String(p_ctx.args["space"]).strip_edges().to_lower() : String("2d");
		if (space != "2d" && space != "3d") {
			Dictionary data;
			data["param"] = "space";
			data["expected"] = "2d or 3d";
			data["got"] = space;
			return ToolResult::failure("unsupported", "editor.view click supports only the 2D and 3D editor viewports", data);
		}
		const double x = p_ctx.args.has("x") ? double(p_ctx.args["x"]) : 0.5;
		const double y = p_ctx.args.has("y") ? double(p_ctx.args["y"]) : 0.5;
		if (x < 0.0 || x > 1.0 || y < 0.0 || y > 1.0) {
			Dictionary data;
			data["param"] = "x/y";
			data["expected"] = "0..1 normalized";
			return _invalid("click coordinates must be normalized to 0..1", data);
		}
		if (space == "3d") {
			const int viewport_index = p_ctx.args.has("viewport_index") ? int(p_ctx.args["viewport_index"]) : 0;
			Node3DEditor *editor3d = Node3DEditor::get_singleton();
			Node3DEditorViewport *viewport = editor3d != nullptr ? editor3d->get_editor_viewport(viewport_index) : nullptr;
			Control *surface = viewport != nullptr ? viewport->get_surface() : nullptr;
			if (surface == nullptr) {
				Dictionary data;
				data["viewport_index"] = viewport_index;
				data["reason"] = "viewport_not_available";
				return ToolResult::failure("precondition_failed", "the 3D editor viewport is not available", data);
			}
			const Size2 size = surface->get_size();
			if (size.x <= 0 || size.y <= 0) {
				Dictionary data;
				data["reason"] = "viewport_has_no_size";
				return ToolResult::failure("precondition_failed", "the 3D editor viewport has no size", data);
			}
			const Point2 point(x * size.x, y * size.y);
			Dictionary data;
			data["space"] = "3d";
			data["viewport_index"] = viewport_index;
			data["point"] = _point2_json(point);
			Array normalized;
			normalized.push_back(x);
			normalized.push_back(y);
			data["normalized"] = normalized;
			const bool additive = p_ctx.args.has("additive") ? bool(p_ctx.args["additive"]) : false;
			data["additive"] = additive;
			if (p_ctx.dry_run) {
				data["would_click"] = true;
				data["dry_run"] = true;
				return ToolResult::success(data);
			}

			EditorInterface *editor_interface = EditorInterface::get_singleton();
			EditorSelection *selection = editor_interface != nullptr ? editor_interface->get_selection() : nullptr;
			LocalVector<ObjectID> retained;
			if (additive && selection != nullptr) {
				for (Node *node : selection->get_top_selected_node_list()) {
					retained.push_back(node->get_instance_id());
				}
			}

			Ref<InputEventMouseButton> press;
			press.instantiate();
			press->set_button_index(MouseButton::LEFT);
			press->set_pressed(true);
			press->set_position(point);
			press->set_global_position(point);
			press->set_button_mask(MouseButtonMask::LEFT);
			const Error press_error = surface->emit_signal("gui_input", press);
			if (press_error != OK) {
				data["reason"] = "input_not_accepted";
				data["error"] = int(press_error);
				return ToolResult::failure("precondition_failed", "the 3D viewport did not accept the click", data);
			}

			Ref<InputEventMouseButton> release;
			release.instantiate();
			release->set_button_index(MouseButton::LEFT);
			release->set_pressed(false);
			release->set_position(point);
			release->set_global_position(point);
			const Error release_error = surface->emit_signal("gui_input", release);
			if (release_error != OK) {
				data["reason"] = "input_not_accepted";
				data["error"] = int(release_error);
				return ToolResult::failure("precondition_failed", "the 3D viewport did not accept the release", data);
			}
			Main::iteration();

			if (additive && selection != nullptr) {
				for (const ObjectID &id : retained) {
					Node *node = Object::cast_to<Node>(ObjectDB::get_instance(id));
					if (node != nullptr && !selection->is_selected(node)) {
						selection->add_node(node);
					}
				}
			}
			data["retained_count"] = int(retained.size());
			Node *root = editor_interface != nullptr ? editor_interface->get_edited_scene_root() : nullptr;
			const Array selected = _selected_node_paths(root, selection);
			data["selected"] = selected;
			data["selection_count"] = selected.size();
			data["clicked"] = true;
			return ToolResult::success(data);
		}
		CanvasItemEditor *canvas = CanvasItemEditor::get_singleton();
		CanvasItemEditorViewport *surface = canvas != nullptr ? canvas->get_viewport_control() : nullptr;
		if (surface == nullptr) {
			return ToolResult::failure("precondition_failed", "the 2D editor viewport is not available");
		}
		const Size2 size = surface->get_size();
		if (size.x <= 0 || size.y <= 0) {
			Dictionary data;
			data["reason"] = "viewport_has_no_size";
			return ToolResult::failure("precondition_failed", "the 2D editor viewport has no size", data);
		}
		const Point2 point(x * size.x, y * size.y);
		Dictionary data;
		data["space"] = "2d";
		data["point"] = _point2_json(point);
		Array normalized;
		normalized.push_back(x);
		normalized.push_back(y);
		data["normalized"] = normalized;
		SubViewport *scene_root = EditorNode::get_singleton() != nullptr ? EditorNode::get_singleton()->get_scene_root() : nullptr;
		if (scene_root == nullptr) {
			data["reason"] = "no_scene_root";
			return ToolResult::failure("precondition_failed", "the 2D scene root is not available", data);
		}
		const Transform2D canvas_xform = scene_root->get_global_canvas_transform();
		data["world_point"] = _point2_json(canvas_xform.affine_inverse().xform(point));
		const bool additive = p_ctx.args.has("additive") ? bool(p_ctx.args["additive"]) : false;
		data["additive"] = additive;
		if (p_ctx.dry_run) {
			data["would_click"] = true;
			data["dry_run"] = true;
			return ToolResult::success(data);
		}

		EditorInterface *editor_interface = EditorInterface::get_singleton();
		EditorSelection *selection = editor_interface != nullptr ? editor_interface->get_selection() : nullptr;
		LocalVector<ObjectID> retained;
		if (additive && selection != nullptr) {
			for (Node *node : selection->get_top_selected_node_list()) {
				retained.push_back(node->get_instance_id());
			}
		}

		Ref<InputEventMouseButton> press;
		press.instantiate();
		press->set_button_index(MouseButton::LEFT);
		press->set_pressed(true);
		press->set_position(point);
		press->set_global_position(point);
		press->set_button_mask(MouseButtonMask::LEFT);
		const Error press_error = surface->emit_signal("gui_input", press);
		if (press_error != OK) {
			data["reason"] = "input_not_accepted";
			data["error"] = int(press_error);
			return ToolResult::failure("precondition_failed", "the 2D viewport did not accept the click", data);
		}

		Ref<InputEventMouseButton> release;
		release.instantiate();
		release->set_button_index(MouseButton::LEFT);
		release->set_pressed(false);
		release->set_position(point);
		release->set_global_position(point);
		const Error release_error = surface->emit_signal("gui_input", release);
		if (release_error != OK) {
			data["reason"] = "input_not_accepted";
			data["error"] = int(release_error);
			return ToolResult::failure("precondition_failed", "the 2D viewport did not accept the release", data);
		}
		Main::iteration();

		if (additive && selection != nullptr) {
			for (const ObjectID &id : retained) {
				Node *node = Object::cast_to<Node>(ObjectDB::get_instance(id));
				if (node != nullptr && !selection->is_selected(node)) {
					selection->add_node(node);
				}
			}
		}
		data["retained_count"] = int(retained.size());
		Node *root = editor_interface != nullptr ? editor_interface->get_edited_scene_root() : nullptr;
		const Array selected = _selected_node_paths(root, selection);
		data["selected"] = selected;
		data["selection_count"] = selected.size();
		data["clicked"] = true;
		return ToolResult::success(data);
	}

	// focus
	const String space = _screen_key(_current_main_screen());
	if (space == "3d") {
		Node3DEditorViewport *viewport = Node3DEditor::get_singleton() != nullptr ? Node3DEditor::get_singleton()->get_editor_viewport(0) : nullptr;
		if (viewport == nullptr) {
			return ToolResult::failure("precondition_failed", "the 3D viewport is not available");
		}
		if (!p_ctx.dry_run) {
			viewport->focus_selection();
		}
		Dictionary data;
		data["space"] = "3d";
		data["camera"] = _camera_3d(0);
		data["dry_run"] = p_ctx.dry_run;
		return ToolResult::success(data);
	}
	if (space == "2d") {
		CanvasItemEditor *editor = CanvasItemEditor::get_singleton();
		if (editor == nullptr) {
			return ToolResult::failure("precondition_failed", "the 2D editor is not available");
		}
		if (!p_ctx.dry_run) {
			editor->focus_selection();
		}
		Dictionary data;
		data["space"] = "2d";
		data["zoom"] = editor->get_zoom();
		data["dry_run"] = p_ctx.dry_run;
		return ToolResult::success(data);
	}
	Dictionary data;
	data["space"] = space;
	data["fix"] = "switch to the 2D or 3D main screen first";
	return ToolResult::failure("precondition_failed", "focus needs the 2D or 3D main screen", data);
#else
	return ToolResult::failure("unsupported", "editor.view is only available in an editor build");
#endif
}

} // namespace agent
