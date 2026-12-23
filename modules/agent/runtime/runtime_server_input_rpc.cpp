/**************************************************************************/
/*  runtime_server_input_rpc.cpp                                          */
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

// runtime.input: action / key / joypad / mouse / drag / touch injection.

namespace agent {

void GameEndpoint::_m_runtime_input(const String &p_method, const Dictionary &p_params, Dictionary &r_response) {
	(void)p_method;
	const String kind = p_params.has("kind") ? String(p_params["kind"]).strip_edges().to_lower() : String("action");
	const bool pressed = p_params.has("pressed") ? bool(p_params["pressed"]) : true;
	const int hold_ms = CLAMP(p_params.has("hold_ms") ? int(p_params["hold_ms"]) : 0, 0, 10000);
	const bool mouse_kind = kind == "mouse_button" || kind == "mouse_wheel" || kind == "mouse_motion" || kind == "drag" || kind == "touch" || kind == "touch_drag";
	const bool viewport_kind = mouse_kind || kind == "key" || kind == "keys" || kind == "joypad_button" || kind == "joypad_motion";
	InputTarget input_target;
	bool input_target_ok = true;
	if (viewport_kind) {
		Dictionary viewport_data;
		String viewport_code;
		String viewport_message;
		if (!_resolve_input_target(p_params, "runtime.input", input_target, viewport_data, viewport_code, viewport_message)) {
			r_response["ok"] = false;
			r_response["code"] = viewport_code;
			r_response["message"] = viewport_message;
			r_response["data"] = viewport_data;
			input_target_ok = false;
		}
	} else if (p_params.has("viewport") && !String(p_params["viewport"]).strip_edges().is_empty()) {
		r_response["ok"] = false;
		r_response["code"] = "invalid_params";
		r_response["message"] = "viewport applies to mouse, key and joypad input; action is global";
		Dictionary viewport_data;
		viewport_data["viewport"] = String(p_params["viewport"]);
		r_response["data"] = viewport_data;
		input_target_ok = false;
	}
	Input *input = Input::get_singleton();
	if (!input_target_ok) {
		// The r_response is already shaped by the viewport validation above.
	} else if (input == nullptr) {
		r_response["ok"] = false;
		r_response["code"] = "unsupported";
		r_response["message"] = "Input singleton is unavailable";
	} else if (kind == "action") {
		const String action = p_params.has("action") ? String(p_params["action"]).strip_edges() : String();
		InputMap *input_map = InputMap::get_singleton();
		if (action.is_empty() || input_map == nullptr || !input_map->has_action(StringName(action))) {
			Array available;
			if (input_map != nullptr) {
				const TypedArray<StringName> actions = input_map->get_actions();
				for (int i = 0; i < actions.size(); i++) {
					available.push_back(String(actions[i]));
				}
				available.sort();
			}
			r_response["ok"] = false;
			r_response["code"] = "not_found";
			r_response["message"] = "input action is not defined in InputMap";
			Dictionary data;
			data["available"] = available;
			r_response["data"] = data;
		} else {
			const int strength_percent = p_params.has("strength_percent") ? CLAMP(int(p_params["strength_percent"]), 0, 100) : 100;
			if (pressed) {
				input->action_press(StringName(action), float(strength_percent) / 100.0f);
				pressed_actions.insert(StringName(action));
			} else {
				input->action_release(StringName(action));
				pressed_actions.erase(StringName(action));
			}
			Dictionary data = _state();
			data["kind"] = kind;
			data["action"] = action;
			r_response["ok"] = true;
			r_response["data"] = data;
		}
	} else if (kind == "key" || kind == "keys") {
		Vector<Key> keys;
		Array key_names;
		Array keys_param;
		if (p_params.has("keys") && p_params["keys"].get_type() == Variant::ARRAY) {
			keys_param = p_params["keys"];
		}
		if (keys_param.size() > 0) {
			for (int i = 0; i < keys_param.size(); i++) {
				const String code = String(keys_param[i]).strip_edges();
				const Key key = find_keycode(code);
				if (code.is_empty() || key == Key::NONE) {
					keys.clear();
					break;
				}
				keys.push_back(key);
				key_names.push_back(code);
			}
		} else {
			const String code = p_params.has("keycode") ? String(p_params["keycode"]).strip_edges() : String();
			const Key key = find_keycode(code);
			if (!code.is_empty() && key != Key::NONE) {
				keys.push_back(key);
				key_names.push_back(code);
			}
		}
		if (keys.is_empty()) {
			r_response["ok"] = false;
			r_response["code"] = "invalid_params";
			r_response["message"] = "key input needs a valid keycode or keys such as A, Space or Shift";
			Dictionary data;
			data["keycode"] = p_params.has("keycode") ? String(p_params["keycode"]) : String();
			data["keys"] = p_params.has("keys") ? Variant(p_params["keys"]) : Variant(Array());
			r_response["data"] = data;
		} else {
			const bool previous_accumulated = input->is_using_accumulated_input();
			if (previous_accumulated) {
				input->set_use_accumulated_input(false);
			}
			for (int i = 0; i < keys.size(); i++) {
				Ref<InputEventKey> event;
				event.instantiate();
				event->set_keycode(keys[i]);
				event->set_physical_keycode(keys[i]);
				event->set_key_label(keys[i]);
				event->set_pressed(pressed);
				event->set_echo(false);
				_send_input_event(input_target.viewport, event);
			}
			if (previous_accumulated) {
				input->set_use_accumulated_input(true);
			}
			bool release_scheduled = false;
			if (pressed && hold_ms > 0) {
				TimedRelease release;
				release.due_ms = Time::get_singleton()->get_ticks_msec() + uint64_t(hold_ms);
				for (Key key : keys) {
					release.keys.push_back(int(key));
				}
				release.viewport_id = input_target.viewport->get_instance_id();
				timed_releases.push_back(release);
				release_scheduled = true;
			}
			Dictionary data = _state();
			data["kind"] = kind;
			data["keycode"] = key_names.size() > 0 ? String(key_names[0]) : String();
			data["keys"] = key_names;
			data["pressed"] = pressed;
			data["hold_ms"] = hold_ms;
			data["release_scheduled"] = release_scheduled;
			_fill_input_target(data, input_target);
			r_response["ok"] = true;
			r_response["data"] = data;
		}
	} else if (kind == "joypad_button") {
		const String button_text = p_params.has("joy_button") ? String(p_params["joy_button"]).strip_edges().to_lower() : String("a");
		JoyButton joy_button = JoyButton::INVALID;
		if (!_joy_button_from_string(button_text, joy_button)) {
			r_response["ok"] = false;
			r_response["code"] = "invalid_params";
			r_response["message"] = "joypad_button must be a known button such as a, b, start or dpad_up";
			Dictionary data;
			data["joy_button"] = button_text;
			r_response["data"] = data;
		} else {
			Ref<InputEventJoypadButton> event;
			event.instantiate();
			event->set_button_index(joy_button);
			event->set_pressed(pressed);
			event->set_pressure(pressed ? 1.0f : 0.0f);
			_send_input_event(input_target.viewport, event);
			bool release_scheduled = false;
			if (pressed && hold_ms > 0) {
				TimedRelease release;
				release.due_ms = Time::get_singleton()->get_ticks_msec() + uint64_t(hold_ms);
				release.joypad = true;
				release.joy_button = int(joy_button);
				release.viewport_id = input_target.viewport->get_instance_id();
				timed_releases.push_back(release);
				release_scheduled = true;
			}
			Dictionary data = _state();
			data["kind"] = kind;
			data["joy_button"] = button_text;
			data["button_index"] = int(joy_button);
			data["pressed"] = pressed;
			data["hold_ms"] = hold_ms;
			data["release_scheduled"] = release_scheduled;
			_fill_input_target(data, input_target);
			r_response["ok"] = true;
			r_response["data"] = data;
		}
	} else if (kind == "joypad_motion") {
		const String axis_text = p_params.has("joy_axis") ? String(p_params["joy_axis"]).strip_edges().to_lower() : String("left_x");
		JoyAxis axis = JoyAxis::INVALID;
		if (!_joy_axis_from_string(axis_text, axis)) {
			r_response["ok"] = false;
			r_response["code"] = "invalid_params";
			r_response["message"] = "joypad_motion must be a known axis such as left_x, right_y or trigger_left";
			Dictionary data;
			data["joy_axis"] = axis_text;
			r_response["data"] = data;
		} else {
			const double value = CLAMP(p_params.has("axis_value") ? double(p_params["axis_value"]) : 0.0, -1.0, 1.0);
			Ref<InputEventJoypadMotion> event;
			event.instantiate();
			event->set_axis(axis);
			event->set_axis_value(float(value));
			_send_input_event(input_target.viewport, event);
			Dictionary data = _state();
			data["kind"] = kind;
			data["joy_axis"] = axis_text;
			data["axis"] = int(axis);
			data["axis_value"] = value;
			_fill_input_target(data, input_target);
			r_response["ok"] = true;
			r_response["data"] = data;
		}
	} else if (kind == "mouse_button" || kind == "mouse_wheel") {
		bool valid = true;
		MouseButton button = MouseButton::LEFT;
		if (kind == "mouse_wheel") {
			button = pressed ? MouseButton::WHEEL_UP : MouseButton::WHEEL_DOWN;
		} else {
			const String button_text = p_params.has("button") ? String(p_params["button"]) : String("left");
			if (!_mouse_button_from_string(button_text, button)) {
				valid = false;
				r_response["ok"] = false;
				r_response["code"] = "invalid_params";
				r_response["message"] = "mouse button must be left, right, middle, wheel_up or wheel_down";
				Dictionary data;
				data["button"] = button_text;
				r_response["data"] = data;
			}
		}
		if (valid) {
			Viewport *viewport = input_target.viewport;
			Vector2 coordinate_position = input_target.coordinate_size * 0.5f;
			if (p_params.has("position") && p_params["position"].get_type() == Variant::ARRAY) {
				const Array values = p_params["position"];
				if (!_read_position(values, input_target.coordinate_size, coordinate_position)) {
					valid = false;
					r_response["ok"] = false;
					r_response["code"] = "invalid_params";
					r_response["message"] = "position must be a normalized [x, y] array";
				}
			}
			Vector2 position;
			String map_message;
			if (valid && !_map_input_position(input_target, coordinate_position, position, map_message)) {
				valid = false;
				r_response["ok"] = false;
				r_response["code"] = "invalid_params";
				r_response["message"] = map_message;
			}
			if (valid) {
				PointerState &state = _pointer_state(viewport);
				const MouseButtonMask bit = _mask_for_button(button);
				if (kind == "mouse_button") {
					if (pressed) {
						state.mask.set_flag(bit);
					} else {
						state.mask.clear_flag(bit);
					}
				}
				Ref<InputEventMouseButton> event;
				event.instantiate();
				event->set_button_index(button);
				event->set_pressed(kind == "mouse_wheel" ? true : pressed);
				event->set_position(position);
				event->set_global_position(position);
				event->set_factor(float(p_params.has("factor") ? double(p_params["factor"]) : 1.0));
				event->set_button_mask(state.mask);
				_send_input_event(viewport, event);
				state.last_position = position;
				Dictionary data = _state();
				data["kind"] = kind;
				data["button"] = int(button);
				data["position"] = Array{ position.x, position.y };
				_fill_input_target(data, input_target);
				r_response["ok"] = true;
				r_response["data"] = data;
			}
		}
	} else if (kind == "mouse_motion") {
		Viewport *viewport = input_target.viewport;
		PointerState &state = _pointer_state(viewport);
		bool valid = true;
		Vector2 position = state.last_position;
		if (p_params.has("position") && p_params["position"].get_type() == Variant::ARRAY) {
			const Array values = p_params["position"];
			Vector2 coordinate_position;
			if (!_read_position(values, input_target.coordinate_size, coordinate_position)) {
				valid = false;
				r_response["ok"] = false;
				r_response["code"] = "invalid_params";
				r_response["message"] = "position must be a normalized [x, y] array";
			} else {
				String map_message;
				if (!_map_input_position(input_target, coordinate_position, position, map_message)) {
					valid = false;
					r_response["ok"] = false;
					r_response["code"] = "invalid_params";
					r_response["message"] = map_message;
				}
			}
		}
		if (valid) {
			Vector2 relative = position - state.last_position;
			if (p_params.has("relative") && p_params["relative"].get_type() == Variant::ARRAY) {
				const Array values = p_params["relative"];
				if (!_read_relative(values, relative)) {
					valid = false;
					r_response["ok"] = false;
					r_response["code"] = "invalid_params";
					r_response["message"] = "relative must be an [x, y] array";
				}
			}
			if (valid) {
				Ref<InputEventMouseMotion> event;
				event.instantiate();
				event->set_position(position);
				event->set_global_position(position);
				event->set_relative(relative);
				event->set_relative_screen_position(relative);
				event->set_button_mask(state.mask);
				_send_input_event(viewport, event);
				state.last_position = position;
				Dictionary data = _state();
				data["kind"] = kind;
				data["position"] = Array{ position.x, position.y };
				data["relative"] = Array{ relative.x, relative.y };
				_fill_input_target(data, input_target);
				r_response["ok"] = true;
				r_response["data"] = data;
			}
		}
	} else if (kind == "drag") {
		Viewport *viewport = input_target.viewport;
		PointerState &state = _pointer_state(viewport);
		const String button_text = p_params.has("button") ? String(p_params["button"]).strip_edges().to_lower() : String("left");
		MouseButton button = MouseButton::LEFT;
		bool valid = _mouse_button_from_string(button_text, button);
		if (valid && (button == MouseButton::WHEEL_UP || button == MouseButton::WHEEL_DOWN)) {
			valid = false;
		}
		Vector2 from;
		Vector2 to;
		Vector<Vector2> path_points;
		bool use_path = false;
		if (valid && p_params.has("path") && p_params["path"].get_type() == Variant::ARRAY &&
				Array(p_params["path"]).size() > 0) {
			_parse_drag_path(p_params, input_target, valid, from, to, path_points, use_path, r_response);
		}
		if (valid && !use_path) {
			Vector2 coordinate_from;
			if (!p_params.has("from") || p_params["from"].get_type() != Variant::ARRAY ||
					!_read_position(p_params["from"], input_target.coordinate_size, coordinate_from)) {
				valid = false;
			} else {
				String map_message;
				if (!_map_input_position(input_target, coordinate_from, from, map_message)) {
					valid = false;
					r_response["ok"] = false;
					r_response["code"] = "invalid_params";
					r_response["message"] = map_message;
				}
			}
		}
		if (valid && !use_path) {
			Vector2 coordinate_to;
			if (!p_params.has("to") || p_params["to"].get_type() != Variant::ARRAY ||
					!_read_position(p_params["to"], input_target.coordinate_size, coordinate_to)) {
				valid = false;
			} else {
				String map_message;
				if (!_map_input_position(input_target, coordinate_to, to, map_message)) {
					valid = false;
					r_response["ok"] = false;
					r_response["code"] = "invalid_params";
					r_response["message"] = map_message;
				}
			}
		}
		const int steps = CLAMP(p_params.has("steps") ? int(p_params["steps"]) : 8, 1, 64);
		const MouseButtonMask bit = _mask_for_button(button);
		if (!valid || bit == MouseButtonMask::NONE) {
			r_response["ok"] = false;
			r_response["code"] = "invalid_params";
			r_response["message"] = "drag needs a path of at least two normalized [x, y] points, or normalized from/to, and a left, right or middle button";
			Dictionary data;
			data["button"] = button_text;
			data["steps"] = steps;
			data["use_path"] = use_path;
			r_response["data"] = data;
		} else if (state.mask.has_flag(bit)) {
			r_response["ok"] = false;
			r_response["code"] = "precondition_failed";
			r_response["message"] = "mouse button is already pressed; release it before starting a drag";
			Dictionary data = _state();
			data["button"] = int(button);
			_fill_input_target(data, input_target);
			r_response["data"] = data;
		} else {
			Vector2 previous = state.last_position;
			const bool headless = _is_headless();
			if (headless && !state.headless_entered) {
				viewport->notify_mouse_entered();
				state.headless_entered = true;
			}
			const bool previous_accumulated = input->is_using_accumulated_input();
			if (previous_accumulated) {
				input->set_use_accumulated_input(false);
			}
			Ref<InputEventMouseMotion> approach;
			approach.instantiate();
			approach->set_position(from);
			approach->set_global_position(from);
			approach->set_relative(from - previous);
			approach->set_relative_screen_position(from - previous);
			approach->set_button_mask(state.mask);
			_send_input_event(viewport, approach);
			state.last_position = from;

			state.mask.set_flag(bit);
			Ref<InputEventMouseButton> press;
			press.instantiate();
			press->set_button_index(button);
			press->set_pressed(true);
			press->set_position(from);
			press->set_global_position(from);
			press->set_button_mask(state.mask);
			_send_input_event(viewport, press);

			int motion_events = 1;
			if (use_path) {
				for (int i = 1; i < path_points.size(); i++) {
					const Vector2 position = path_points[i];
					const Vector2 relative = position - state.last_position;
					Ref<InputEventMouseMotion> motion;
					motion.instantiate();
					motion->set_position(position);
					motion->set_global_position(position);
					motion->set_relative(relative);
					motion->set_relative_screen_position(relative);
					motion->set_button_mask(state.mask);
					_send_input_event(viewport, motion);
					state.last_position = position;
					motion_events++;
				}
			} else {
				for (int i = 1; i <= steps; i++) {
					const Vector2 position = from.lerp(to, float(i) / float(steps));
					const Vector2 relative = position - state.last_position;
					Ref<InputEventMouseMotion> motion;
					motion.instantiate();
					motion->set_position(position);
					motion->set_global_position(position);
					motion->set_relative(relative);
					motion->set_relative_screen_position(relative);
					motion->set_button_mask(state.mask);
					_send_input_event(viewport, motion);
					state.last_position = position;
					motion_events++;
				}
			}

			state.mask.clear_flag(bit);
			Ref<InputEventMouseButton> release;
			release.instantiate();
			release->set_button_index(button);
			release->set_pressed(false);
			release->set_position(to);
			release->set_global_position(to);
			release->set_button_mask(state.mask);
			_send_input_event(viewport, release);
			state.last_position = to;
			if (previous_accumulated) {
				input->set_use_accumulated_input(true);
			}

			Dictionary data = _state();
			data["kind"] = kind;
			data["button"] = int(button);
			data["from"] = Array{ from.x, from.y };
			data["to"] = Array{ to.x, to.y };
			data["steps"] = steps;
			data["use_path"] = use_path;
			if (use_path) {
				Array points;
				for (int i = 0; i < path_points.size(); i++) {
					const Vector2 &point = path_points[i];
					points.push_back(Array{ point.x, point.y });
				}
				data["path"] = points;
			}
			data["motion_events"] = motion_events;
			data["pressed"] = true;
			data["released"] = true;
			_fill_input_target(data, input_target);
			r_response["ok"] = true;
			r_response["data"] = data;
		}
	} else if (kind == "touch") {
		Viewport *viewport = input_target.viewport;
		const int index = CLAMP(p_params.has("index") ? int(p_params["index"]) : 0, 0, 9);
		const bool canceled = p_params.has("canceled") ? bool(p_params["canceled"]) : false;
		const bool double_tap = p_params.has("double_tap") ? bool(p_params["double_tap"]) : false;
		Vector2 coordinate_position = input_target.coordinate_size * 0.5f;
		bool valid = true;
		if (!p_params.has("position") || p_params["position"].get_type() != Variant::ARRAY ||
				!_read_position(p_params["position"], input_target.coordinate_size, coordinate_position)) {
			valid = false;
		}
		Vector2 position;
		String map_message;
		if (valid && !_map_input_position(input_target, coordinate_position, position, map_message)) {
			valid = false;
			r_response["ok"] = false;
			r_response["code"] = "invalid_params";
			r_response["message"] = map_message;
		}
		if (!valid) {
			if (r_response.get("code", Variant()).get_type() == Variant::NIL) {
				r_response["ok"] = false;
				r_response["code"] = "invalid_params";
				r_response["message"] = "touch needs a normalized position [x, y]";
			}
			Dictionary data;
			data["index"] = index;
			r_response["data"] = data;
		} else {
			Ref<InputEventScreenTouch> event;
			event.instantiate();
			event->set_index(index);
			event->set_position(position);
			event->set_pressed(pressed);
			event->set_canceled(canceled);
			event->set_double_tap(double_tap);
			_send_input_event(viewport, event);
			Dictionary data = _state();
			data["kind"] = kind;
			data["index"] = index;
			data["position"] = Array{ position.x, position.y };
			data["pressed"] = pressed;
			data["canceled"] = canceled;
			data["double_tap"] = double_tap;
			_fill_input_target(data, input_target);
			r_response["ok"] = true;
			r_response["data"] = data;
		}
	} else if (kind == "touch_drag") {
		Viewport *viewport = input_target.viewport;
		const int index = CLAMP(p_params.has("index") ? int(p_params["index"]) : 0, 0, 9);
		const int steps = CLAMP(p_params.has("steps") ? int(p_params["steps"]) : 8, 1, 64);
		Vector2 from;
		Vector2 to;
		Vector<Vector2> path_points;
		bool use_path = false;
		bool valid = true;
		if (p_params.has("path") && p_params["path"].get_type() == Variant::ARRAY && Array(p_params["path"]).size() > 0) {
			_parse_drag_path(p_params, input_target, valid, from, to, path_points, use_path, r_response);
		}
		if (valid && !use_path) {
			Vector2 coordinate_from;
			Vector2 coordinate_to;
			if (!p_params.has("from") || p_params["from"].get_type() != Variant::ARRAY ||
					!_read_position(p_params["from"], input_target.coordinate_size, coordinate_from) ||
					!p_params.has("to") || p_params["to"].get_type() != Variant::ARRAY ||
					!_read_position(p_params["to"], input_target.coordinate_size, coordinate_to)) {
				valid = false;
			} else {
				String map_message;
				if (!_map_input_position(input_target, coordinate_from, from, map_message) ||
						!_map_input_position(input_target, coordinate_to, to, map_message)) {
					valid = false;
					r_response["ok"] = false;
					r_response["code"] = "invalid_params";
					r_response["message"] = map_message;
				}
			}
		}
		if (!valid) {
			if (r_response.get("code", Variant()).get_type() == Variant::NIL) {
				r_response["ok"] = false;
				r_response["code"] = "invalid_params";
				r_response["message"] = "touch_drag needs a path of at least two normalized [x, y] points, or normalized from/to";
			}
			Dictionary data;
			data["index"] = index;
			data["steps"] = steps;
			data["use_path"] = use_path;
			r_response["data"] = data;
		} else {
			const bool previous_accumulated = input->is_using_accumulated_input();
			if (previous_accumulated) {
				input->set_use_accumulated_input(false);
			}
			Ref<InputEventScreenTouch> press;
			press.instantiate();
			press->set_index(index);
			press->set_position(from);
			press->set_pressed(true);
			_send_input_event(viewport, press);
			int drag_events = 1;
			if (use_path) {
				for (int i = 1; i < path_points.size(); i++) {
					const Vector2 position = path_points[i];
					const Vector2 relative = position - (i == 1 ? from : path_points[i - 1]);
					Ref<InputEventScreenDrag> drag;
					drag.instantiate();
					drag->set_index(index);
					drag->set_position(position);
					drag->set_relative(relative);
					drag->set_velocity(relative * 60.0f);
					_send_input_event(viewport, drag);
					drag_events++;
				}
			} else {
				Vector2 previous = from;
				for (int i = 1; i <= steps; i++) {
					const Vector2 position = from.lerp(to, float(i) / float(steps));
					const Vector2 relative = position - previous;
					Ref<InputEventScreenDrag> drag;
					drag.instantiate();
					drag->set_index(index);
					drag->set_position(position);
					drag->set_relative(relative);
					drag->set_velocity(relative * 60.0f);
					_send_input_event(viewport, drag);
					previous = position;
					drag_events++;
				}
			}
			Ref<InputEventScreenTouch> release;
			release.instantiate();
			release->set_index(index);
			release->set_position(to);
			release->set_pressed(false);
			_send_input_event(viewport, release);
			if (previous_accumulated) {
				input->set_use_accumulated_input(true);
			}
			Dictionary data = _state();
			data["kind"] = kind;
			data["index"] = index;
			data["from"] = Array{ from.x, from.y };
			data["to"] = Array{ to.x, to.y };
			data["steps"] = steps;
			data["use_path"] = use_path;
			if (use_path) {
				Array points;
				for (int i = 0; i < path_points.size(); i++) {
					points.push_back(Array{ path_points[i].x, path_points[i].y });
				}
				data["path"] = points;
			}
			data["drag_events"] = drag_events;
			data["pressed"] = true;
			data["released"] = true;
			_fill_input_target(data, input_target);
			r_response["ok"] = true;
			r_response["data"] = data;
		}
	} else {
		r_response["ok"] = false;
		r_response["code"] = "invalid_params";
		r_response["message"] = "input kind must be action, key, keys, joypad_button, joypad_motion, mouse_button, mouse_motion, mouse_wheel, drag, touch or touch_drag";
		Dictionary data;
		Array allowed;
		allowed.push_back("action");
		allowed.push_back("key");
		allowed.push_back("keys");
		allowed.push_back("joypad_button");
		allowed.push_back("joypad_motion");
		allowed.push_back("mouse_button");
		allowed.push_back("mouse_motion");
		allowed.push_back("mouse_wheel");
		allowed.push_back("drag");
		allowed.push_back("touch");
		allowed.push_back("touch_drag");
		data["allowed"] = allowed;
		r_response["data"] = data;
	}
}

} // namespace agent
