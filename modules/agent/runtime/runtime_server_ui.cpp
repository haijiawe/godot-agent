/**************************************************************************/
/*  runtime_server_ui.cpp                                                 */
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

#include "runtime/runtime_server_internal.h"

// Control-tree helpers plus the runtime.ui and runtime.pick methods.

namespace agent {

String _control_text(Control *p_control) {
	const Variant value = p_control->get("text");
	if (value.get_type() == Variant::STRING || value.get_type() == Variant::STRING_NAME) {
		return String(value);
	}
	return String();
}

bool _control_disabled(Control *p_control) {
	BaseButton *button = Object::cast_to<BaseButton>(p_control);
	return button != nullptr && button->is_disabled();
}

Rect2 _control_rect(Control *p_control) {
	return p_control->get_global_transform_with_canvas().xform(Rect2(Vector2(), p_control->get_size()));
}

ScrollContainer *_find_scroll_container(Control *p_control) {
	Node *node = p_control;
	while (node != nullptr) {
		ScrollContainer *container = Object::cast_to<ScrollContainer>(node);
		if (container != nullptr) {
			return container;
		}
		node = node->get_parent();
	}
	return nullptr;
}

Dictionary _control_info(Control *p_control) {
	const Rect2 rect = _control_rect(p_control);
	Dictionary item;
	item["path"] = String(p_control->get_path());
	item["name"] = String(p_control->get_name());
	item["class"] = String(p_control->get_class());
	item["text"] = _control_text(p_control);
	item["visible"] = p_control->is_visible();
	item["visible_in_tree"] = p_control->is_visible_in_tree();
	item["disabled"] = _control_disabled(p_control);
	item["mouse_filter"] = int(p_control->get_mouse_filter());
	item["focus_mode"] = int(p_control->get_focus_mode());
	item["rect"] = Array{ rect.position.x, rect.position.y, rect.size.x, rect.size.y };
	item["center"] = Array{ rect.get_center().x, rect.get_center().y };
	const int font_size = p_control->get_theme_font_size("font_size");
	if (font_size > 0) {
		item["font_size"] = font_size;
	}
	const Color font_color = p_control->get_theme_color("font_color");
	item["font_color"] = Array{ font_color.r, font_color.g, font_color.b, font_color.a };
	return item;
}

void _collect_controls(Node *p_node, int p_depth, int p_max_depth, const String &p_name, const String &p_text,
		const String &p_type, bool p_visible_only, Array &r_controls, int p_limit, bool &r_truncated) {
	if (p_node == nullptr || r_truncated) {
		return;
	}
	if (Control *control = Object::cast_to<Control>(p_node)) {
		bool match = true;
		if (!p_name.is_empty() && String(control->get_name()).to_lower().find(p_name.to_lower()) < 0) {
			match = false;
		}
		if (match && !p_text.is_empty() && _control_text(control).to_lower().find(p_text.to_lower()) < 0) {
			match = false;
		}
		if (match && !p_type.is_empty() && !control->is_class(p_type)) {
			match = false;
		}
		if (match && p_visible_only && !control->is_visible_in_tree()) {
			match = false;
		}
		if (match) {
			if (r_controls.size() >= p_limit) {
				r_truncated = true;
				return;
			}
			r_controls.push_back(_control_info(control));
		}
	}
	if (p_depth >= p_max_depth) {
		return;
	}
	for (int i = 0; i < p_node->get_child_count(); i++) {
		_collect_controls(p_node->get_child(i), p_depth + 1, p_max_depth, p_name, p_text, p_type, p_visible_only,
				r_controls, p_limit, r_truncated);
		if (r_truncated) {
			return;
		}
	}
}

bool GameEndpoint::_handle_ui(const Dictionary &p_params, bool p_dry_run, Dictionary &r_data, String &r_code, String &r_message) {
	SceneTree *tree = SceneTree::get_singleton();
	if (tree == nullptr || tree->get_root() == nullptr) {
		r_code = "unsupported";
		r_message = "runtime.ui needs a running SceneTree";
		return false;
	}
	const String action = p_params.has("action") ? String(p_params["action"]).strip_edges().to_lower() : String("query");
	if (action == "query") {
		const String root_path = p_params.has("path") && !String(p_params["path"]).strip_edges().is_empty()
				? String(p_params["path"]).strip_edges()
				: String("/root");
		Node *root = tree->get_root();
		if (root_path != "/root") {
			root = tree->get_root()->get_node_or_null(NodePath(root_path));
		}
		if (root == nullptr) {
			r_code = "not_found";
			r_message = "runtime.ui query root was not found";
			r_data["root"] = root_path;
			return false;
		}
		const int depth = CLAMP(p_params.has("depth") ? int(p_params["depth"]) : 8, 0, 16);
		const int limit = CLAMP(p_params.has("limit") ? int(p_params["limit"]) : 50, 1, 500);
		const String name = p_params.has("name") ? String(p_params["name"]).strip_edges() : String();
		const String text = p_params.has("text") ? String(p_params["text"]).strip_edges() : String();
		const String type = p_params.has("type") ? String(p_params["type"]).strip_edges() : String();
		const bool visible_only = p_params.has("visible_only") ? bool(p_params["visible_only"]) : true;
		Array controls;
		bool truncated = false;
		_collect_controls(root, 0, depth, name, text, type, visible_only, controls, limit, truncated);
		r_data["action"] = action;
		r_data["root"] = root_path;
		r_data["depth"] = depth;
		r_data["limit"] = limit;
		r_data["visible_only"] = visible_only;
		r_data["controls"] = controls;
		r_data["count"] = controls.size();
		r_data["truncated"] = truncated;
		const Size2 viewport_size = tree->get_root()->get_visible_rect().size;
		const Size2i window_size = tree->get_root()->get_size();
		r_data["viewport_width"] = viewport_size.x;
		r_data["viewport_height"] = viewport_size.y;
		r_data["window_width"] = window_size.x;
		r_data["window_height"] = window_size.y;
		return true;
	}
	if (action != "click" && action != "focus" && action != "type" && action != "scroll") {
		r_code = "invalid_params";
		r_message = "runtime.ui action must be query, click, focus, type or scroll";
		Array allowed;
		allowed.push_back("query");
		allowed.push_back("click");
		allowed.push_back("focus");
		allowed.push_back("type");
		allowed.push_back("scroll");
		r_data["allowed"] = allowed;
		return false;
	}
	const String path = p_params.has("path") ? String(p_params["path"]).strip_edges() : String();
	if (path.is_empty()) {
		r_code = "precondition_failed";
		r_message = "runtime.ui target action needs a Control path";
		return false;
	}
	Node *node = tree->get_root()->get_node_or_null(NodePath(path));
	if (node == nullptr) {
		r_code = "not_found";
		r_message = "runtime.ui target was not found";
		r_data["path"] = path;
		return false;
	}
	Control *control = Object::cast_to<Control>(node);
	if (control == nullptr) {
		r_code = "invalid_params";
		r_message = "runtime.ui target is not a Control";
		r_data["path"] = path;
		r_data["class"] = String(node->get_class());
		return false;
	}
	r_data = _control_info(control);
	r_data["action"] = action;
	r_data["dry_run"] = p_dry_run;

	if (action == "focus") {
		if (!control->is_visible_in_tree()) {
			r_code = "precondition_failed";
			r_message = "Control is not visible in the tree";
			r_data["reason"] = "hidden";
			return false;
		}
		if (control->get_focus_mode() == Control::FOCUS_NONE) {
			r_code = "precondition_failed";
			r_message = "Control cannot receive keyboard focus";
			r_data["reason"] = "focus_mode_none";
			return false;
		}
		r_data["has_focus_before"] = control->has_focus();
		if (p_dry_run) {
			r_data["would_focus"] = true;
			r_data["focused"] = false;
			return true;
		}
		control->grab_focus();
		r_data["has_focus_after"] = control->has_focus();
		r_data["focused"] = control->has_focus();
		if (!control->has_focus()) {
			r_code = "precondition_failed";
			r_message = "Control did not accept focus";
			r_data["reason"] = "focus_rejected";
			return false;
		}
		return true;
	}

	if (action == "type") {
		LineEdit *line_edit = Object::cast_to<LineEdit>(control);
		TextEdit *text_edit = Object::cast_to<TextEdit>(control);
		if (line_edit == nullptr && text_edit == nullptr) {
			r_code = "invalid_params";
			r_message = "runtime.ui type target must be a LineEdit or TextEdit";
			r_data["class"] = String(control->get_class());
			return false;
		}
		const String text = p_params.has("text") ? String(p_params["text"]) : String();
		const bool clear = p_params.has("clear") ? bool(p_params["clear"]) : false;
		const bool submit = p_params.has("submit") ? bool(p_params["submit"]) : false;
		if (text.is_empty() && !clear) {
			r_code = "invalid_params";
			r_message = "runtime.ui type needs non-empty text or clear=true";
			return false;
		}
		if (!control->is_visible_in_tree()) {
			r_code = "precondition_failed";
			r_message = "Control is not visible in the tree";
			r_data["reason"] = "hidden";
			return false;
		}
		const bool editable = line_edit != nullptr ? line_edit->is_editable() : text_edit->is_editable();
		if (!editable) {
			r_code = "precondition_failed";
			r_message = "Control is not editable";
			r_data["reason"] = "not_editable";
			return false;
		}
		if (submit && line_edit == nullptr) {
			r_code = "invalid_params";
			r_message = "TextEdit has no text_submitted signal; submit is only available for LineEdit";
			return false;
		}
		const String text_before = line_edit != nullptr ? line_edit->get_text() : text_edit->get_text();
		r_data["text_before"] = text_before;
		r_data["clear"] = clear;
		r_data["submit"] = submit;
		r_data["inserted"] = text;
		if (p_dry_run) {
			r_data["would_type"] = true;
			r_data["typed"] = false;
			r_data["text_after"] = text_before;
			return true;
		}
		if (line_edit != nullptr) {
			if (clear) {
				line_edit->clear();
			}
			line_edit->grab_focus();
			if (!text.is_empty()) {
				line_edit->insert_text_at_caret(text);
			}
			if (submit) {
				line_edit->emit_signal(SNAME("text_submitted"), line_edit->get_text());
			}
			r_data["text_after"] = line_edit->get_text();
			r_data["caret"] = line_edit->get_caret_column();
			r_data["focused"] = line_edit->has_focus();
		} else {
			if (clear) {
				text_edit->set_text(String());
			}
			text_edit->grab_focus();
			if (!text.is_empty()) {
				text_edit->insert_text_at_caret(text);
			}
			r_data["text_after"] = text_edit->get_text();
			r_data["caret"] = text_edit->get_caret_column();
			r_data["focused"] = text_edit->has_focus();
		}
		r_data["typed"] = true;
		r_data["submitted"] = submit;
		r_data["changed"] = r_data["text_before"] != r_data["text_after"];
		return true;
	}

	if (action == "scroll") {
		ScrollContainer *container = Object::cast_to<ScrollContainer>(control);
		if (container == nullptr) {
			container = _find_scroll_container(control);
		}
		if (container == nullptr) {
			r_code = "invalid_params";
			r_message = "runtime.ui scroll target is not a ScrollContainer and has no ScrollContainer ancestor";
			return false;
		}
		const String child_path = p_params.has("child") ? String(p_params["child"]).strip_edges() : String();
		Control *child = nullptr;
		if (!child_path.is_empty()) {
			Node *child_node = tree->get_root()->get_node_or_null(NodePath(child_path));
			if (child_node == nullptr) {
				r_code = "not_found";
				r_message = "runtime.ui scroll child was not found";
				r_data["child"] = child_path;
				return false;
			}
			child = Object::cast_to<Control>(child_node);
			if (child == nullptr) {
				r_code = "invalid_params";
				r_message = "runtime.ui scroll child is not a Control";
				r_data["child"] = child_path;
				return false;
			}
			if (child == container || !container->is_ancestor_of(child)) {
				r_code = "invalid_params";
				r_message = "runtime.ui scroll child must be a descendant of the resolved container";
				r_data["child"] = child_path;
				r_data["container"] = String(container->get_path());
				return false;
			}
		}
		// Spec defaults use -1 as "not supplied"; tool-layer schema filling always
		// inserts the keys, so only non-negative values may override the scroll.
		const double delta_x = p_params.has("delta_x") ? double(p_params["delta_x"]) : 0.0;
		const double delta_y = p_params.has("delta_y") ? double(p_params["delta_y"]) : 0.0;
		const double absolute_x = p_params.has("absolute_x") ? double(p_params["absolute_x"]) : -1.0;
		const double absolute_y = p_params.has("absolute_y") ? double(p_params["absolute_y"]) : -1.0;
		const bool has_delta_x = !Math::is_zero_approx(delta_x);
		const bool has_delta_y = !Math::is_zero_approx(delta_y);
		const bool has_absolute_x = absolute_x >= 0.0;
		const bool has_absolute_y = absolute_y >= 0.0;
		const bool has_delta = has_delta_x || has_delta_y;
		const bool has_absolute = has_absolute_x || has_absolute_y;
		HScrollBar *h_bar = container->get_h_scroll_bar();
		VScrollBar *v_bar = container->get_v_scroll_bar();
		const int max_h = MAX(0, int(h_bar->get_max() - h_bar->get_page()));
		const int max_v = MAX(0, int(v_bar->get_max() - v_bar->get_page()));
		const int before_h = container->get_h_scroll();
		const int before_v = container->get_v_scroll();
		r_data["container"] = String(container->get_path());
		r_data["scroll_before"] = Array{ before_h, before_v };
		r_data["scroll_max"] = Array{ max_h, max_v };
		if (p_dry_run) {
			r_data["would_scroll"] = true;
			r_data["scrolled"] = false;
			return true;
		}
		if (child != nullptr) {
			container->ensure_control_visible(child);
		} else if (control != container) {
			container->ensure_control_visible(control);
		}
		if (has_delta || has_absolute) {
			int next_h = container->get_h_scroll();
			int next_v = container->get_v_scroll();
			if (has_absolute_x) {
				next_h = int(absolute_x);
			}
			if (has_absolute_y) {
				next_v = int(absolute_y);
			}
			if (has_delta_x) {
				next_h += int(delta_x);
			}
			if (has_delta_y) {
				next_v += int(delta_y);
			}
			container->set_h_scroll(CLAMP(next_h, 0, max_h));
			container->set_v_scroll(CLAMP(next_v, 0, max_v));
		}
		const int after_h = container->get_h_scroll();
		const int after_v = container->get_v_scroll();
		r_data["scroll_after"] = Array{ after_h, after_v };
		r_data["scrolled"] = before_h != after_h || before_v != after_v;
		return true;
	}

	if (!control->is_visible_in_tree()) {
		r_code = "not_clickable";
		r_message = "Control is not visible in the tree";
		r_data["reason"] = "hidden";
		return false;
	}
	if (control->get_mouse_filter() == Control::MOUSE_FILTER_IGNORE) {
		r_code = "not_clickable";
		r_message = "Control ignores mouse input";
		r_data["reason"] = "mouse_filter_ignore";
		return false;
	}
	if (_control_disabled(control)) {
		r_code = "not_clickable";
		r_message = "Control is disabled";
		r_data["reason"] = "disabled";
		return false;
	}
	if (control->get_size().x <= 0.0f || control->get_size().y <= 0.0f) {
		r_code = "not_clickable";
		r_message = "Control has an empty rect";
		r_data["reason"] = "zero_size";
		return false;
	}
	Viewport *viewport = control->get_viewport();
	if (viewport == nullptr) {
		r_code = "unsupported";
		r_message = "Control has no Viewport";
		r_data["reason"] = "no_viewport";
		return false;
	}
	const Rect2 rect = _control_rect(control);
	const Vector2 center = rect.get_center();
	Size2 viewport_size = viewport->get_visible_rect().size;
	if (viewport_size.x <= 0.0f || viewport_size.y <= 0.0f) {
		viewport_size = Size2(1, 1);
	}
	const bool headless = _is_headless();
	if (!headless && (center.x < 0.0f || center.y < 0.0f || center.x > viewport_size.x || center.y > viewport_size.y)) {
		r_code = "not_clickable";
		r_message = "Control center is outside its viewport";
		r_data["reason"] = "outside_viewport";
		return false;
	}
	const String button_text = p_params.has("button") ? String(p_params["button"]).strip_edges().to_lower() : String("left");
	MouseButton button = MouseButton::LEFT;
	if (!_mouse_button_from_string(button_text, button) || button == MouseButton::WHEEL_UP || button == MouseButton::WHEEL_DOWN) {
		r_code = "invalid_params";
		r_message = "runtime.ui click button must be left, right or middle";
		r_data["button"] = button_text;
		return false;
	}
	const MouseButtonMask bit = _mask_for_button(button);
	if (bit == MouseButtonMask::NONE) {
		r_code = "invalid_params";
		r_message = "runtime.ui click button cannot be mapped to a mouse mask";
		r_data["button"] = button_text;
		return false;
	}
	r_data["button"] = int(button);
	r_data["position"] = Array{ center.x, center.y };
	r_data["viewport"] = String(viewport->get_path());
	r_data["viewport_width"] = viewport_size.x;
	r_data["viewport_height"] = viewport_size.y;
	r_data["dry_run"] = p_dry_run;
	if (p_dry_run) {
		r_data["would_click"] = true;
		r_data["clicked"] = false;
		return true;
	}
	Input *input = Input::get_singleton();
	if (input == nullptr) {
		r_code = "unsupported";
		r_message = "Input singleton is unavailable";
		return false;
	}
	PointerState &state = _pointer_state(viewport);
	if (headless && !state.headless_entered) {
		viewport->notify_mouse_entered();
		state.headless_entered = true;
	}
	control->notification(Control::NOTIFICATION_MOUSE_ENTER);
	const Vector2 previous = state.last_position;
	Ref<InputEventMouseMotion> motion;
	motion.instantiate();
	motion->set_position(center);
	motion->set_global_position(center);
	motion->set_relative(center - previous);
	motion->set_relative_screen_position(center - previous);
	motion->set_button_mask(state.mask);
	_send_gui_event(viewport, motion);
	state.last_position = center;

	state.mask.set_flag(bit);
	Ref<InputEventMouseButton> press;
	press.instantiate();
	press->set_button_index(button);
	press->set_pressed(true);
	press->set_position(center);
	press->set_global_position(center);
	press->set_button_mask(state.mask);
	_send_gui_event(viewport, press);

	state.mask.clear_flag(bit);
	Ref<InputEventMouseButton> release;
	release.instantiate();
	release->set_button_index(button);
	release->set_pressed(false);
	release->set_position(center);
	release->set_global_position(center);
	release->set_button_mask(state.mask);
	_send_gui_event(viewport, release);
	r_data["clicked"] = true;
	r_data["would_click"] = false;
	return true;
}

bool GameEndpoint::_handle_pick(const Dictionary &p_params, Dictionary &r_data, String &r_code, String &r_message) {
	Viewport *viewport = _resolve_viewport(p_params, "runtime.pick", r_data, r_code, r_message);
	if (viewport == nullptr) {
		return false;
	}
	SceneTree *tree = SceneTree::get_singleton();
	Camera3D *camera = viewport->get_camera_3d();
	if (camera == nullptr) {
		r_code = "precondition_failed";
		r_message = "runtime.pick needs a current Camera3D";
		return false;
	}
	Size2 viewport_size = viewport->get_visible_rect().size;
	if (viewport_size.x <= 0.0f || viewport_size.y <= 0.0f) {
		viewport_size = Size2(1, 1);
	}
	Array position_values = Array{ 0.5, 0.5 };
	if (p_params.has("position")) {
		if (p_params["position"].get_type() != Variant::ARRAY) {
			r_code = "invalid_params";
			r_message = "runtime.pick position must be a normalized [x, y] array";
			return false;
		}
		position_values = p_params["position"];
	}
	Vector2 screen_position;
	if (!_read_position(position_values, viewport_size, screen_position)) {
		r_code = "invalid_params";
		r_message = "runtime.pick position must be a normalized [x, y] array";
		return false;
	}
	const double max_distance_value = p_params.has("max_distance") ? double(p_params["max_distance"]) : 10000.0;
	const float max_distance = CLAMP(float(max_distance_value), 1.0f, 100000.0f);
	const int64_t mask_value = p_params.has("collision_mask") ? int64_t(p_params["collision_mask"]) : 0xFFFFFFFFLL;
	const uint32_t collision_mask = uint32_t(CLAMP(mask_value, 0, 0xFFFFFFFFLL));
	TypedArray<RID> exclude;
	if (p_params.has("exclude") && p_params["exclude"].get_type() == Variant::ARRAY) {
		const Array exclude_paths = p_params["exclude"];
		for (int i = 0; i < exclude_paths.size(); i++) {
			const String path = String(exclude_paths[i]).strip_edges();
			Node *node = tree->get_root()->get_node_or_null(NodePath(path));
			CollisionObject3D *object = Object::cast_to<CollisionObject3D>(node);
			if (object == nullptr) {
				r_code = "not_found";
				r_message = "runtime.pick exclude is not a CollisionObject3D";
				r_data["exclude"] = path;
				return false;
			}
			exclude.push_back(object->get_rid());
		}
	}
	const Vector3 from = camera->project_ray_origin(screen_position);
	const Vector3 to = from + camera->project_ray_normal(screen_position) * max_distance;
	Ref<World3D> world = viewport->find_world_3d();
	if (world.is_null()) {
		r_code = "unsupported";
		r_message = "runtime.pick needs a World3D";
		return false;
	}
	PhysicsDirectSpaceState3D *space = world->get_direct_space_state();
	if (space == nullptr) {
		r_code = "unsupported";
		r_message = "runtime.pick has no physics space";
		return false;
	}
	Ref<PhysicsRayQueryParameters3D> query = PhysicsRayQueryParameters3D::create(from, to, collision_mask, exclude);
	query->set_collide_with_bodies(p_params.has("collide_with_bodies") ? bool(p_params["collide_with_bodies"]) : true);
	query->set_collide_with_areas(p_params.has("collide_with_areas") ? bool(p_params["collide_with_areas"]) : false);
	PS3DT::RayResult result;
	const bool hit = space->intersect_ray(query->get_parameters(), result);
	r_data["camera_path"] = String(camera->get_path());
	r_data["viewport"] = String(viewport->get_path());
	r_data["position"] = Array{ screen_position.x, screen_position.y };
	r_data["viewport_width"] = viewport_size.x;
	r_data["viewport_height"] = viewport_size.y;
	r_data["collision_mask"] = int64_t(collision_mask);
	r_data["max_distance"] = max_distance;
	r_data["hit"] = hit;
	if (hit) {
		Object *collider = result.get_collider();
		Node *collider_node = Object::cast_to<Node>(collider);
		r_data["collider_path"] = collider_node != nullptr ? String(collider_node->get_path()) : String();
		r_data["collider_class"] = collider != nullptr ? String(collider->get_class()) : String();
		r_data["collider_id"] = int64_t(result.collider_id);
		r_data["point"] = Array{ result.position.x, result.position.y, result.position.z };
		r_data["normal"] = Array{ result.normal.x, result.normal.y, result.normal.z };
		r_data["distance"] = from.distance_to(result.position);
		r_data["shape"] = result.shape;
		r_data["face_index"] = result.face_index;
	} else {
		r_data["collider_path"] = "";
		r_data["collider_class"] = "";
	}
	return true;
}

void GameEndpoint::_m_runtime_ui(const String &p_method, const Dictionary &p_params, Dictionary &r_response) {
	(void)p_method;
	Dictionary data;
	String code = "ok";
	String message;
	const bool dry_run = p_params.has("dry_run") ? bool(p_params["dry_run"]) : false;
	if (_handle_ui(p_params, dry_run, data, code, message)) {
		r_response["ok"] = true;
		r_response["data"] = data;
	} else {
		r_response["ok"] = false;
		r_response["code"] = code;
		r_response["message"] = message;
		r_response["data"] = data;
	}
}

void GameEndpoint::_m_runtime_pick(const String &p_method, const Dictionary &p_params, Dictionary &r_response) {
	(void)p_method;
	Dictionary data;
	String code = "ok";
	String message;
	if (_handle_pick(p_params, data, code, message)) {
		r_response["ok"] = true;
		r_response["data"] = data;
	} else {
		r_response["ok"] = false;
		r_response["code"] = code;
		r_response["message"] = message;
		r_response["data"] = data;
	}
}

} // namespace agent
