/**************************************************************************/
/*  runtime_server_input.cpp                                              */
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

// Input helpers and viewport/coordinate resolution shared by runtime.input, runtime.ui,
// runtime.pick and _capture.

namespace agent {

bool _mouse_button_from_string(const String &p_text, MouseButton &r_button) {
	const String text = p_text.strip_edges().to_lower();
	if (text == "left") {
		r_button = MouseButton::LEFT;
		return true;
	}
	if (text == "right") {
		r_button = MouseButton::RIGHT;
		return true;
	}
	if (text == "middle") {
		r_button = MouseButton::MIDDLE;
		return true;
	}
	if (text == "wheel_up") {
		r_button = MouseButton::WHEEL_UP;
		return true;
	}
	if (text == "wheel_down") {
		r_button = MouseButton::WHEEL_DOWN;
		return true;
	}
	return false;
}

bool _read_vec2_numbers(const Array &p_array, Vector2 &r_out) {
	if (p_array.size() != 2) {
		return false;
	}
	double components[2] = { 0.0, 0.0 };
	for (int i = 0; i < 2; i++) {
		const Variant value = p_array[i];
		if (value.get_type() == Variant::FLOAT) {
			components[i] = double(value);
		} else if (value.get_type() == Variant::INT) {
			components[i] = double(int64_t(value));
		} else {
			return false;
		}
		if (!Math::is_finite(components[i])) {
			return false;
		}
	}
	r_out = Vector2(components[0], components[1]);
	return true;
}

bool _read_position(const Array &p_array, const Size2 &p_viewport, Vector2 &r_out) {
	Vector2 normalized;
	if (!_read_vec2_numbers(p_array, normalized)) {
		return false;
	}
	r_out = Vector2(CLAMP(normalized.x, 0.0, 1.0) * p_viewport.x, CLAMP(normalized.y, 0.0, 1.0) * p_viewport.y);
	return true;
}

bool _read_relative(const Array &p_array, Vector2 &r_out) {
	return _read_vec2_numbers(p_array, r_out);
}

bool _is_headless() {
	const DisplayServer *display = DisplayServer::get_singleton();
	return display != nullptr && display->get_name() == "headless";
}

SubViewport *_single_subviewport_child(SubViewportContainer *p_container, int &r_matches) {
	r_matches = 0;
	SubViewport *child = nullptr;
	for (int i = 0; i < p_container->get_child_count(); i++) {
		SubViewport *candidate = Object::cast_to<SubViewport>(p_container->get_child(i));
		if (candidate != nullptr) {
			r_matches++;
			if (child == nullptr) {
				child = candidate;
			}
		}
	}
	return child;
}

MouseButtonMask _mask_for_button(MouseButton p_button) {
	switch (p_button) {
		case MouseButton::LEFT:
			return MouseButtonMask::LEFT;
		case MouseButton::RIGHT:
			return MouseButtonMask::RIGHT;
		case MouseButton::MIDDLE:
			return MouseButtonMask::MIDDLE;
		default:
			return MouseButtonMask::NONE;
	}
}

bool _joy_button_from_string(const String &p_text, JoyButton &r_button) {
	const String text = p_text.strip_edges().to_lower();
	if (text.is_valid_int()) {
		const int value = text.to_int();
		if (value >= 0 && value < int(JoyButton::MAX)) {
			r_button = JoyButton(value);
			return true;
		}
		return false;
	}
	static const char *const names[] = {
		"a", "b", "x", "y", "back", "guide", "start", "left_stick", "right_stick",
		"left_shoulder", "right_shoulder", "dpad_up", "dpad_down", "dpad_left", "dpad_right",
		"misc1", "paddle1", "paddle2", "paddle3", "paddle4", "touchpad", "misc2", "misc3", "misc4", "misc5", "misc6"
	};
	static const JoyButton values[] = {
		JoyButton::A, JoyButton::B, JoyButton::X, JoyButton::Y, JoyButton::BACK, JoyButton::GUIDE,
		JoyButton::START, JoyButton::LEFT_STICK, JoyButton::RIGHT_STICK, JoyButton::LEFT_SHOULDER,
		JoyButton::RIGHT_SHOULDER, JoyButton::DPAD_UP, JoyButton::DPAD_DOWN, JoyButton::DPAD_LEFT,
		JoyButton::DPAD_RIGHT, JoyButton::MISC1, JoyButton::PADDLE1, JoyButton::PADDLE2,
		JoyButton::PADDLE3, JoyButton::PADDLE4, JoyButton::TOUCHPAD, JoyButton::MISC2,
		JoyButton::MISC3, JoyButton::MISC4, JoyButton::MISC5, JoyButton::MISC6
	};
	for (int i = 0; i < int(sizeof(names) / sizeof(names[0])); i++) {
		if (text == names[i]) {
			r_button = values[i];
			return true;
		}
	}
	return false;
}

bool _joy_axis_from_string(const String &p_text, JoyAxis &r_axis) {
	const String text = p_text.strip_edges().to_lower();
	if (text.is_valid_int()) {
		const int value = text.to_int();
		if (value >= 0 && value < int(JoyAxis::MAX)) {
			r_axis = JoyAxis(value);
			return true;
		}
		return false;
	}
	if (text == "left_x") {
		r_axis = JoyAxis::LEFT_X;
		return true;
	}
	if (text == "left_y") {
		r_axis = JoyAxis::LEFT_Y;
		return true;
	}
	if (text == "right_x") {
		r_axis = JoyAxis::RIGHT_X;
		return true;
	}
	if (text == "right_y") {
		r_axis = JoyAxis::RIGHT_Y;
		return true;
	}
	if (text == "trigger_left" || text == "left_trigger") {
		r_axis = JoyAxis::TRIGGER_LEFT;
		return true;
	}
	if (text == "trigger_right" || text == "right_trigger") {
		r_axis = JoyAxis::TRIGGER_RIGHT;
		return true;
	}
	return false;
}

Viewport *GameEndpoint::_resolve_viewport(const Dictionary &p_params, const String &p_tool, Dictionary &r_data, String &r_code, String &r_message, SubViewportContainer **r_container) {
	if (r_container != nullptr) {
		*r_container = nullptr;
	}
	SceneTree *tree = SceneTree::get_singleton();
	Viewport *root = tree != nullptr ? tree->get_root() : nullptr;
	if (root == nullptr) {
		r_code = "unsupported";
		r_message = p_tool + " needs a running SceneTree";
		return nullptr;
	}
	const String path = p_params.has("viewport") ? String(p_params["viewport"]).strip_edges() : String();
	if (path.is_empty()) {
		return root;
	}
	Node *node = root->get_node_or_null(NodePath(path));
	Viewport *viewport = Object::cast_to<Viewport>(node);
	if (viewport != nullptr) {
		return viewport;
	}
	SubViewportContainer *container = Object::cast_to<SubViewportContainer>(node);
	if (container != nullptr) {
		int matches = 0;
		SubViewport *child = _single_subviewport_child(container, matches);
		if (matches == 0) {
			r_code = "not_found";
			r_message = p_tool + " SubViewportContainer has no SubViewport child";
			r_data["container"] = path;
			return nullptr;
		}
		if (matches > 1) {
			r_code = "invalid_params";
			r_message = p_tool + " SubViewportContainer has multiple SubViewport children; target one SubViewport directly";
			r_data["container"] = path;
			r_data["matches"] = matches;
			return nullptr;
		}
		if (r_container != nullptr) {
			*r_container = container;
		}
		r_data["container"] = path;
		return child;
	}
	r_code = "not_found";
	r_message = p_tool + " viewport is not a Viewport or SubViewportContainer";
	r_data["viewport"] = path;
	return nullptr;
}

bool GameEndpoint::_resolve_input_target(const Dictionary &p_params, const String &p_tool, InputTarget &r_target, Dictionary &r_data, String &r_code, String &r_message) {
	SubViewportContainer *container = nullptr;
	Viewport *viewport = _resolve_viewport(p_params, p_tool, r_data, r_code, r_message, &container);
	if (viewport == nullptr) {
		return false;
	}
	r_target.viewport = viewport;
	r_target.container = container;
	r_target.coordinate_size = container != nullptr ? container->get_size() : viewport->get_visible_rect().size;
	if (r_target.coordinate_size.x <= 0.0f || r_target.coordinate_size.y <= 0.0f) {
		r_target.coordinate_size = viewport->get_visible_rect().size;
	}
	if (r_target.coordinate_size.x <= 0.0f || r_target.coordinate_size.y <= 0.0f) {
		r_target.coordinate_size = Size2(1, 1);
	}
	return true;
}

bool GameEndpoint::_map_input_position(const InputTarget &p_target, const Vector2 &p_position, Vector2 &r_viewport_position, String &r_message) {
	r_viewport_position = p_position;
	if (p_target.container == nullptr) {
		return true;
	}
	if (p_target.container->is_stretch_enabled()) {
		const int shrink = MAX(1, p_target.container->get_stretch_shrink());
		r_viewport_position /= float(shrink);
		return true;
	}
	const Size2 viewport_size = p_target.viewport->get_visible_rect().size;
	if (p_position.x < 0.0f || p_position.y < 0.0f || p_position.x > viewport_size.x || p_position.y > viewport_size.y) {
		r_message = "position is outside the SubViewport displayed by the container";
		return false;
	}
	return true;
}

void GameEndpoint::_fill_input_target(Dictionary &r_data, const InputTarget &p_target) {
	const Size2 viewport_size = p_target.viewport->get_visible_rect().size;
	r_data["viewport"] = String(p_target.viewport->get_path());
	r_data["input_space"] = p_target.container != nullptr ? String("container") : String("viewport");
	r_data["viewport_width"] = viewport_size.x;
	r_data["viewport_height"] = viewport_size.y;
	r_data["coordinate_width"] = p_target.coordinate_size.x;
	r_data["coordinate_height"] = p_target.coordinate_size.y;
	if (p_target.container != nullptr) {
		r_data["container"] = String(p_target.container->get_path());
	}
}

void GameEndpoint::_parse_drag_path(const Dictionary &p_params, const InputTarget &p_target, bool &r_valid, Vector2 &r_from,
		Vector2 &r_to, Vector<Vector2> &r_path_points, bool &r_use_path, Dictionary &r_response) {
	const Array values = p_params["path"];
	if (values.size() < 2) {
		r_valid = false;
		return;
	}
	r_use_path = true;
	for (int i = 0; i < values.size(); i++) {
		Vector2 coordinate_point;
		if (!_read_position(values[i], p_target.coordinate_size, coordinate_point)) {
			r_valid = false;
			break;
		}
		Vector2 point;
		String map_message;
		if (!_map_input_position(p_target, coordinate_point, point, map_message)) {
			r_valid = false;
			r_response["ok"] = false;
			r_response["code"] = "invalid_params";
			r_response["message"] = map_message;
			break;
		}
		r_path_points.push_back(point);
	}
	if (r_valid && r_path_points.size() >= 2) {
		r_from = r_path_points[0];
		r_to = r_path_points[r_path_points.size() - 1];
	}
}

GameEndpoint::PointerState &GameEndpoint::_pointer_state(Viewport *p_viewport) {
	static PointerState fallback;
	if (p_viewport == nullptr) {
		return fallback;
	}
	const String key = String(p_viewport->get_path());
	HashMap<String, PointerState>::Iterator it = pointer_states.find(key);
	if (!it) {
		pointer_states.insert(key, PointerState());
		it = pointer_states.find(key);
	}
	return it->value;
}

void GameEndpoint::_send_input_event(Viewport *p_viewport, const Ref<InputEvent> &p_event) {
	SceneTree *tree = SceneTree::get_singleton();
	Viewport *root = tree != nullptr ? tree->get_root() : nullptr;
	if (p_viewport != nullptr && p_viewport != root) {
		if (p_viewport->is_inside_tree()) {
			p_viewport->push_input(p_event, true);
		}
		return;
	}
	Input *input = Input::get_singleton();
	if (input != nullptr) {
		input->parse_input_event(p_event);
	}
}

// UI clicks are already expressed in viewport coordinates. In headless mode a
// stretch mode can produce a singular final transform (the hidden window is
// 0x0 while the viewport still reports its configured size), and the normal
// Input::parse_input_event path would silently fail inside affine_invert().
// Push the event locally instead, which skips that inverse and still goes
// through the real GUI hit-test/button pipeline.
//
// In a real window the root viewport can be stretched (for example a 960x540
// viewport shown in a 1152x648 window). Input::parse_input_event expects
// window coordinates, while runtime.ui reports viewport coordinates, so map
// the point through the final transform before handing it to Input. Skipping
// this makes clicks miss by exactly the stretch factor (AGENTS §7.76).
void GameEndpoint::_send_gui_event(Viewport *p_viewport, const Ref<InputEvent> &p_event) {
	SceneTree *tree = SceneTree::get_singleton();
	Viewport *root = tree != nullptr ? tree->get_root() : nullptr;
	if (p_viewport != nullptr && p_viewport == root) {
		const Transform2D to_window = p_viewport->get_final_transform();
		if (Math::is_zero_approx(to_window.determinant())) {
			if (p_viewport->is_inside_tree()) {
				p_viewport->push_input(p_event, true);
			}
			return;
		}
		InputEventMouse *mouse = Object::cast_to<InputEventMouse>(p_event.ptr());
		if (mouse != nullptr) {
			mouse->set_position(to_window.xform(mouse->get_position()));
			mouse->set_global_position(to_window.xform(mouse->get_global_position()));
			InputEventMouseMotion *motion = Object::cast_to<InputEventMouseMotion>(mouse);
			if (motion != nullptr) {
				motion->set_relative(to_window.basis_xform(motion->get_relative()));
				motion->set_relative_screen_position(to_window.basis_xform(motion->get_relative_screen_position()));
			}
		}
	}
	_send_input_event(p_viewport, p_event);
}

} // namespace agent
