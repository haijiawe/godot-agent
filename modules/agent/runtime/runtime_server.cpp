#include "runtime/runtime_server.h"

#include "agent_host.h"

#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/core_bind.h"
#include "core/input/input.h"
#include "core/input/input_event.h"
#include "core/input/input_map.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/image.h"
#include "core/io/json.h"
#include "core/io/resource_loader.h"
#include "core/math/math_funcs.h"
#include "core/object/script_language.h"
#include "core/object/worker_thread_pool.h"
#include "core/os/keyboard.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "core/templates/hash_set.h"
#include "core/templates/local_vector.h"
#include "core/variant/callable.h"
#include "core/object/callable_mp.h"
#include "main/performance.h"
#include "resource/resource_value.h"
#include "scene/2d/audio_stream_player_2d.h"
#include "scene/3d/audio_stream_player_3d.h"
#include "scene/3d/camera_3d.h"
#include "scene/3d/physics/collision_object_3d.h"
#include "scene/animation/animation_node_state_machine.h"
#include "scene/animation/animation_player.h"
#include "scene/animation/animation_tree.h"
#include "scene/audio/audio_stream_player.h"
#include "scene/gui/base_button.h"
#include "core/object/class_db.h"
#include "scene/gui/control.h"
#include "scene/gui/line_edit.h"
#include "scene/gui/scroll_bar.h"
#include "scene/gui/scroll_container.h"
#include "scene/gui/subviewport_container.h"
#include "scene/gui/text_edit.h"
#include "scene/main/multiplayer_api.h"
#include "scene/main/multiplayer_peer.h"
#include "scene/main/node.h"
#include "scene/main/scene_tree.h"
#include "scene/main/viewport.h"
#include "scene/main/window.h"
#include "scene/resources/3d/world_3d.h"
#include "scene/resources/audio/audio_stream.h"
#include "servers/audio/audio_server.h"
#include "servers/display/display_server.h"
#include "servers/physics_3d/direct_states/physics_direct_space_state_3d.h"
#include "servers/physics_3d/queries/physics_ray_query_parameters_3d.h"
#include "servers/rendering/rendering_server.h"
#include "servers/xr/xr_interface.h"
#include "servers/xr/xr_server.h"

#include <cstdio>
#include <cstring>

namespace agent {

static constexpr int PROFILE_HISTORY_LIMIT = 240;

GameLog *GameLog::singleton = nullptr;

GameLog *GameLog::ensure_installed() {
	if (singleton == nullptr) {
		singleton = memnew(GameLog);
		OS::get_singleton()->add_logger(singleton);
	}
	return singleton;
}

void GameLog::logv(const char *p_format, va_list p_list, bool p_err) {
	char buffer[4096];
	va_list copy;
	va_copy(copy, p_list);
	const int written = vsnprintf(buffer, sizeof(buffer), p_format, copy);
	va_end(copy);
	if (written <= 0) {
		return;
	}
	String text = String::utf8(buffer, MIN(written, int(sizeof(buffer)) - 1)).strip_edges(false, true);
	MutexLock<Mutex> locker(mutex);
	lines.push_back(text);
	if (lines.size() > 500) {
		lines.remove_at(0);
		truncated = true;
	}
}

Array GameLog::tail() const {
	MutexLock<Mutex> locker(mutex);
	Array out;
	for (int i = 0; i < lines.size(); i++) {
		out.push_back(lines[i]);
	}
	return out;
}

namespace {

constexpr int64_t MAX_RUNTIME_REQUEST_BYTES = 4 * 1024 * 1024;
constexpr int64_t MAX_RUNTIME_OUTGOING_BYTES = 64 * 1024 * 1024;
constexpr int64_t OUTGOING_COMPACT_THRESHOLD = 64 * 1024;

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

bool _read_position(const Array &p_array, const Size2 &p_viewport, Vector2 &r_out) {
	if (p_array.size() != 2) {
		return false;
	}
	double x = 0.0;
	double y = 0.0;
	for (int i = 0; i < 2; i++) {
		const Variant value = p_array[i];
		double number = 0.0;
		if (value.get_type() == Variant::FLOAT) {
			number = double(value);
		} else if (value.get_type() == Variant::INT) {
			number = double(int64_t(value));
		} else {
			return false;
		}
		if (!Math::is_finite(number)) {
			return false;
		}
		if (i == 0) {
			x = number;
		} else {
			y = number;
		}
	}
	r_out = Vector2(CLAMP(x, 0.0, 1.0) * p_viewport.x, CLAMP(y, 0.0, 1.0) * p_viewport.y);
	return true;
}

bool _read_relative(const Array &p_array, Vector2 &r_out) {
	if (p_array.size() != 2) {
		return false;
	}
	double x = 0.0;
	double y = 0.0;
	for (int i = 0; i < 2; i++) {
		const Variant value = p_array[i];
		double number = 0.0;
		if (value.get_type() == Variant::FLOAT) {
			number = double(value);
		} else if (value.get_type() == Variant::INT) {
			number = double(int64_t(value));
		} else {
			return false;
		}
		if (!Math::is_finite(number)) {
			return false;
		}
		if (i == 0) {
			x = number;
		} else {
			y = number;
		}
	}
	r_out = Vector2(x, y);
	return true;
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

static bool _audio_player_state(Node *p_node, Dictionary &r_state) {
	AudioStreamPlayer *player = Object::cast_to<AudioStreamPlayer>(p_node);
	AudioStreamPlayer2D *player_2d = Object::cast_to<AudioStreamPlayer2D>(p_node);
	AudioStreamPlayer3D *player_3d = Object::cast_to<AudioStreamPlayer3D>(p_node);
	if (player == nullptr && player_2d == nullptr && player_3d == nullptr) {
		return false;
	}
	Ref<AudioStream> stream;
	if (player != nullptr) {
		stream = player->get_stream();
	} else if (player_2d != nullptr) {
		stream = player_2d->get_stream();
	} else {
		stream = player_3d->get_stream();
	}
	r_state["path"] = String(p_node->get_path());
	r_state["name"] = String(p_node->get_name());
	r_state["class"] = String(p_node->get_class());
	r_state["playing"] = player != nullptr ? player->is_playing() : (player_2d != nullptr ? player_2d->is_playing() : player_3d->is_playing());
	r_state["stream"] = stream.is_valid() ? String(stream->get_path()) : String();
	r_state["has_stream"] = stream.is_valid();
	r_state["stream_class"] = stream.is_valid() ? String(stream->get_class()) : String();
	r_state["volume_db"] = player != nullptr ? player->get_volume_db() : (player_2d != nullptr ? player_2d->get_volume_db() : player_3d->get_volume_db());
	r_state["pitch_scale"] = player != nullptr ? player->get_pitch_scale() : (player_2d != nullptr ? player_2d->get_pitch_scale() : player_3d->get_pitch_scale());
	r_state["bus"] = player != nullptr ? String(player->get_bus()) : (player_2d != nullptr ? String(player_2d->get_bus()) : String(player_3d->get_bus()));
	r_state["position"] = player != nullptr ? player->get_playback_position() : (player_2d != nullptr ? player_2d->get_playback_position() : player_3d->get_playback_position());
	return true;
}

static void _collect_audio_players(Node *p_node, Array &r_players, int &r_scanned) {
	if (p_node == nullptr || r_players.size() >= 64 || r_scanned >= 4096) {
		return;
	}
	r_scanned++;
	Dictionary state;
	if (_audio_player_state(p_node, state)) {
		r_players.push_back(state);
	}
	for (int i = 0; i < p_node->get_child_count(); i++) {
		_collect_audio_players(p_node->get_child(i), r_players, r_scanned);
		if (r_players.size() >= 64 || r_scanned >= 4096) {
			return;
		}
	}
}

static String _audio_value_preview(const Variant &p_value) {
	String preview;
	if (p_value.get_type() == Variant::FLOAT) {
		preview = String::num(double(p_value), 6);
		if (preview.contains(".")) {
			while (preview.ends_with("0")) {
				preview = preview.substr(0, preview.length() - 1);
			}
			if (preview.ends_with(".")) {
				preview = preview.substr(0, preview.length() - 1);
			}
		}
	} else {
		preview = String(p_value);
	}
	if (preview.length() > 256) {
		preview = preview.substr(0, 256) + "...";
	}
	return preview;
}

static bool _is_audio_effect_parameter(const PropertyInfo &p_info) {
	if (p_info.type == Variant::NIL) {
		return false;
	}
	if (!(p_info.usage & PROPERTY_USAGE_EDITOR) || (p_info.usage & PROPERTY_USAGE_READ_ONLY)) {
		return false;
	}
	const String name = String(p_info.name);
	return name != "script" && !name.begins_with("resource_");
}

static Array _audio_effect_parameters(const Ref<AudioEffect> &p_effect) {
	Array parameters;
	if (p_effect.is_null()) {
		return parameters;
	}
	List<PropertyInfo> properties;
	p_effect->get_property_list(&properties);
	for (List<PropertyInfo>::Element *E = properties.front(); E != nullptr; E = E->next()) {
		const PropertyInfo &pinfo = E->get();
		if (!_is_audio_effect_parameter(pinfo)) {
			continue;
		}
		Dictionary item;
		item["name"] = String(pinfo.name);
		item["type"] = Variant::get_type_name(pinfo.type);
		item["hint"] = int(pinfo.hint);
		item["hint_string"] = pinfo.hint_string;
		item["value"] = _audio_value_preview(p_effect->get(pinfo.name));
		parameters.push_back(item);
		if (parameters.size() >= 128) {
			break;
		}
	}
	return parameters;
}

static Dictionary _audio_effect_summary(AudioServer *p_server, int p_bus, int p_effect) {
	Dictionary effect_state;
	const Ref<AudioEffect> effect = p_server->get_bus_effect(p_bus, p_effect);
	effect_state["index"] = p_effect;
	effect_state["class"] = effect.is_valid() ? String(effect->get_class()) : String();
	String effect_name = effect.is_valid() ? String(effect->get_name()) : String();
	if (effect_name.is_empty()) {
		effect_name = String(effect_state["class"]);
	}
	effect_state["name"] = effect_name;
	effect_state["enabled"] = p_server->is_bus_effect_enabled(p_bus, p_effect);
	return effect_state;
}

static Dictionary _audio_effect_state(AudioServer *p_server, int p_bus, int p_effect) {
	Dictionary effect_state = _audio_effect_summary(p_server, p_bus, p_effect);
	const Ref<AudioEffect> effect = p_server->get_bus_effect(p_bus, p_effect);
	effect_state["parameters"] = _audio_effect_parameters(effect);
	return effect_state;
}

static bool _find_audio_effect_parameter(const Ref<AudioEffect> &p_effect, const String &p_name, PropertyInfo &r_info) {
	if (p_effect.is_null() || p_name.is_empty()) {
		return false;
	}
	List<PropertyInfo> properties;
	p_effect->get_property_list(&properties);
	for (List<PropertyInfo>::Element *E = properties.front(); E != nullptr; E = E->next()) {
		const PropertyInfo &pinfo = E->get();
		if (_is_audio_effect_parameter(pinfo) && String(pinfo.name) == p_name) {
			r_info = pinfo;
			return true;
		}
	}
	return false;
}

static bool _coerce_audio_effect_value(const PropertyInfo &p_info, const Variant &p_raw, Variant &r_value, String &r_error) {
	switch (p_info.type) {
		case Variant::FLOAT: {
			if (p_raw.get_type() == Variant::FLOAT || p_raw.get_type() == Variant::INT) {
				r_value = double(p_raw);
				return true;
			}
			if (p_raw.get_type() == Variant::STRING) {
				const String text = String(p_raw).strip_edges();
				if (text.is_valid_float()) {
					r_value = text.to_float();
					return true;
				}
			}
			r_error = "value must be a number for a float parameter";
			return false;
		}
		case Variant::INT: {
			if (p_raw.get_type() == Variant::INT) {
				r_value = int(p_raw);
				return true;
			}
			if (p_raw.get_type() == Variant::FLOAT) {
				r_value = int(p_raw);
				return true;
			}
			if (p_raw.get_type() == Variant::STRING) {
				const String text = String(p_raw).strip_edges();
				if (text.is_valid_int()) {
					r_value = text.to_int();
					return true;
				}
			}
			r_error = "value must be an integer for an int parameter";
			return false;
		}
		case Variant::BOOL: {
			if (p_raw.get_type() == Variant::BOOL) {
				r_value = bool(p_raw);
				return true;
			}
			if (p_raw.get_type() == Variant::INT) {
				r_value = int(p_raw) != 0;
				return true;
			}
			if (p_raw.get_type() == Variant::STRING) {
				const String text = String(p_raw).strip_edges().to_lower();
				if (text == "true" || text == "1") {
					r_value = true;
					return true;
				}
				if (text == "false" || text == "0") {
					r_value = false;
					return true;
				}
			}
			r_error = "value must be true/false or 1/0 for a bool parameter";
			return false;
		}
		case Variant::STRING: {
			r_value = String(p_raw);
			return true;
		}
		case Variant::STRING_NAME: {
			r_value = StringName(String(p_raw));
			return true;
		}
		default: {
			if (p_raw.get_type() == p_info.type) {
				r_value = p_raw;
				return true;
			}
			r_error = "parameter type " + Variant::get_type_name(p_info.type) + " needs a matching value";
			return false;
		}
	}
}

static bool _audio_effect_value_matches(const Variant &p_current, const Variant &p_expected) {
	const bool current_numeric = p_current.get_type() == Variant::FLOAT || p_current.get_type() == Variant::INT;
	const bool expected_numeric = p_expected.get_type() == Variant::FLOAT || p_expected.get_type() == Variant::INT;
	if (current_numeric && expected_numeric) {
		return Math::is_equal_approx(double(p_current), double(p_expected));
	}
	return p_current.get_type() == p_expected.get_type() && p_current == p_expected;
}

static bool _apply_audio_effect_parameters(const Ref<AudioEffect> &p_effect, const Dictionary &p_parameters, String &r_error) {
	r_error = String();
	if (p_effect.is_null()) {
		r_error = "effect is missing";
		return false;
	}
	if (p_parameters.is_empty()) {
		r_error = "parameters must not be empty";
		return false;
	}
	if (p_parameters.size() > 64) {
		r_error = "too many effect parameters";
		return false;
	}
	Dictionary backups;
	for (const KeyValue<Variant, Variant> &kv : p_parameters) {
		if (kv.key.get_type() != Variant::STRING && kv.key.get_type() != Variant::STRING_NAME) {
			r_error = "effect parameter names must be strings";
			return false;
		}
		const String name = String(kv.key);
		PropertyInfo info;
		if (!_find_audio_effect_parameter(p_effect, name, info)) {
			r_error = "effect parameter does not exist: " + name;
			return false;
		}
		Variant coerced;
		if (!_coerce_audio_effect_value(info, kv.value, coerced, r_error)) {
			r_error = name + ": " + r_error;
			return false;
		}
		backups[name] = p_effect->get(info.name);
		p_effect->set(info.name, coerced);
		if (!_audio_effect_value_matches(p_effect->get(info.name), coerced)) {
			r_error = name + ": value was not accepted by the effect";
			for (const KeyValue<Variant, Variant> &backup : backups) {
				p_effect->set(StringName(String(backup.key)), backup.value);
			}
			return false;
		}
	}
	return true;
}

static Array _audio_bus_names(AudioServer *p_server) {
	Array names;
	for (int i = 0; i < p_server->get_bus_count(); i++) {
		names.push_back(p_server->get_bus_name(i));
	}
	return names;
}

static bool _audio_send_would_cycle(AudioServer *p_server, int p_from, const StringName &p_send) {
	if (p_send == p_server->get_bus_name(p_from)) {
		return true;
	}
	StringName current = p_send;
	for (int guard = 0; guard <= p_server->get_bus_count(); guard++) {
		const int index = p_server->get_bus_index(current);
		if (index < 0) {
			return false;
		}
		if (index == p_from) {
			return true;
		}
		current = p_server->get_bus_send(index);
	}
	return true;
}

static Dictionary _audio_bus_state(AudioServer *p_server, int p_index) {
	Dictionary bus;
	bus["index"] = p_index;
	bus["name"] = p_server->get_bus_name(p_index);
	bus["volume_db"] = p_server->get_bus_volume_db(p_index);
	bus["mute"] = p_server->is_bus_mute(p_index);
	bus["solo"] = p_server->is_bus_solo(p_index);
	bus["bypass"] = p_server->is_bus_bypassing_effects(p_index);
	bus["send"] = String(p_server->get_bus_send(p_index));
	Array effects;
	for (int i = 0; i < p_server->get_bus_effect_count(p_index); i++) {
		effects.push_back(_audio_effect_summary(p_server, p_index, i));
	}
	bus["effects"] = effects;
	bus["effect_count"] = effects.size();
	const int channels = p_server->get_bus_channels(p_index);
	float peak_left = -200.0f;
	float peak_right = -200.0f;
	if (channels > 0) {
		peak_left = p_server->get_bus_peak_volume_left_db(p_index, 0);
		peak_right = channels > 1 ? p_server->get_bus_peak_volume_right_db(p_index, 0) : peak_left;
	}
	bus["peak_left_db"] = peak_left;
	bus["peak_right_db"] = peak_right;
	bus["peak_db"] = MAX(peak_left, peak_right);
	return bus;
}

static int _find_audio_bus(AudioServer *p_server, const String &p_name) {
	const String name = p_name.strip_edges();
	for (int i = 0; i < p_server->get_bus_count(); i++) {
		if (p_server->get_bus_name(i) == name) {
			return i;
		}
	}
	return -1;
}

static bool _audio_apply_bus_fields(AudioServer *p_server, int p_index, const Dictionary &p_params, Dictionary &r_after, String &r_error) {
	if (p_params.has("volume_db")) {
		r_after["volume_db"] = CLAMP(double(p_params["volume_db"]), -80.0, 24.0);
	}
	if (p_params.has("mute")) {
		r_after["mute"] = bool(p_params["mute"]);
	}
	if (p_params.has("solo")) {
		r_after["solo"] = bool(p_params["solo"]);
	}
	if (p_params.has("bypass")) {
		r_after["bypass"] = bool(p_params["bypass"]);
	}
	if (p_params.has("send")) {
		r_after["send"] = String(p_params["send"]).strip_edges();
	}
	if (p_params.has("volume_db")) {
		p_server->set_bus_volume_db(p_index, float(r_after["volume_db"]));
	}
	if (p_params.has("mute")) {
		p_server->set_bus_mute(p_index, bool(r_after["mute"]));
	}
	if (p_params.has("solo")) {
		p_server->set_bus_solo(p_index, bool(r_after["solo"]));
	}
	if (p_params.has("bypass")) {
		p_server->set_bus_bypass_effects(p_index, bool(r_after["bypass"]));
	}
	if (p_params.has("send")) {
		const StringName send_name = StringName(String(r_after["send"]));
		p_server->set_bus_send(p_index, send_name);
		if (p_server->get_bus_send(p_index) != send_name) {
			r_error = "audio bus send could not be applied";
			return false;
		}
	}
	return true;
}

static bool _animation_player_state(Node *p_node, Dictionary &r_state) {
	AnimationPlayer *player = Object::cast_to<AnimationPlayer>(p_node);
	if (player == nullptr) {
		return false;
	}
	LocalVector<StringName> names;
	player->get_animation_list(&names);
	Array animations;
	for (const StringName &name : names) {
		animations.push_back(String(name));
	}
	r_state["path"] = String(p_node->get_path());
	r_state["name"] = String(p_node->get_name());
	r_state["class"] = String(p_node->get_class());
	r_state["current_animation"] = String(player->get_current_animation());
	r_state["playing"] = player->is_playing();
	r_state["position"] = player->get_current_animation_position();
	r_state["length"] = player->get_current_animation_length();
	r_state["speed_scale"] = player->get_speed_scale();
	r_state["default_blend_time"] = player->get_default_blend_time();
	r_state["root_node"] = String(player->get_root_node());
	r_state["animations"] = animations;
	r_state["animation_count"] = animations.size();
	return true;
}

static void _collect_animation_players(Node *p_node, Array &r_players, int &r_scanned) {
	if (p_node == nullptr || r_players.size() >= 64 || r_scanned >= 4096) {
		return;
	}
	r_scanned++;
	Dictionary state;
	if (_animation_player_state(p_node, state)) {
		r_players.push_back(state);
	}
	for (int i = 0; i < p_node->get_child_count(); i++) {
		_collect_animation_players(p_node->get_child(i), r_players, r_scanned);
		if (r_players.size() >= 64 || r_scanned >= 4096) {
			return;
		}
	}
}

static bool _is_tree_parameter(const PropertyInfo &p_info) {
	if (!String(p_info.name).begins_with("parameters/")) {
		return false;
	}
	if (String(p_info.name) == "parameters/playback") {
		return false;
	}
	if (p_info.usage & PROPERTY_USAGE_READ_ONLY) {
		return false;
	}
	if (p_info.usage & PROPERTY_USAGE_INTERNAL) {
		return false;
	}
	if (!(p_info.usage & PROPERTY_USAGE_EDITOR)) {
		return false;
	}
	switch (p_info.type) {
		case Variant::BOOL:
		case Variant::INT:
		case Variant::FLOAT:
		case Variant::STRING:
		case Variant::STRING_NAME:
		case Variant::VECTOR2:
		case Variant::VECTOR2I:
		case Variant::VECTOR3:
		case Variant::VECTOR3I:
		case Variant::COLOR:
		case Variant::NODE_PATH:
		case Variant::ARRAY:
		case Variant::DICTIONARY:
		case Variant::OBJECT:
			return true;
		default:
			return false;
	}
}

static Variant _tree_parameter_json(const Variant &p_value) {
	switch (p_value.get_type()) {
		case Variant::NIL:
		case Variant::BOOL:
		case Variant::INT:
		case Variant::FLOAT:
		case Variant::STRING:
		case Variant::ARRAY:
		case Variant::DICTIONARY:
			return p_value;
		case Variant::STRING_NAME:
		case Variant::NODE_PATH:
			return String(p_value);
		case Variant::VECTOR2: {
			const Vector2 value = p_value;
			return Array{ value.x, value.y };
		}
		case Variant::VECTOR2I: {
			const Vector2i value = p_value;
			return Array{ value.x, value.y };
		}
		case Variant::VECTOR3: {
			const Vector3 value = p_value;
			return Array{ value.x, value.y, value.z };
		}
		case Variant::VECTOR3I: {
			const Vector3i value = p_value;
			return Array{ value.x, value.y, value.z };
		}
		case Variant::COLOR: {
			const Color value = p_value;
			return String("#") + value.to_html(true);
		}
		case Variant::OBJECT: {
			Object *object = p_value;
			return object != nullptr ? Variant(String(object->get_class())) : Variant();
		}
		default:
			return String(p_value);
	}
}

static Dictionary _animation_tree_playback_state(AnimationTree *p_tree) {
	Dictionary out;
	const Ref<AnimationNodeStateMachinePlayback> playback = p_tree->get("parameters/playback");
	if (playback.is_null()) {
		return out;
	}
	out["current"] = String(playback->get_current_node());
	out["playing"] = playback->is_playing();
	out["is_end"] = playback->is_end();
	out["fading_from"] = String(playback->get_fading_from_node());
	out["current_position"] = playback->get_current_play_pos();
	out["current_length"] = playback->get_current_length();
	out["fading_from_position"] = playback->get_fading_from_play_pos();
	out["fading_from_length"] = playback->get_fading_from_length();
	out["fading_time"] = playback->get_fading_time();
	out["fading_pos"] = playback->get_fading_pos();
	Array path;
	const Vector<StringName> travel_path = playback->get_travel_path();
	for (const StringName &state : travel_path) {
		path.push_back(String(state));
	}
	out["travel_path"] = path;
	return out;
}

static bool _animation_tree_state(Node *p_node, Dictionary &r_state) {
	AnimationTree *tree = Object::cast_to<AnimationTree>(p_node);
	if (tree == nullptr) {
		return false;
	}
	r_state["path"] = String(p_node->get_path());
	r_state["name"] = String(p_node->get_name());
	r_state["class"] = String(p_node->get_class());
	r_state["active"] = tree->is_active();
	r_state["animation_player"] = String(tree->get_animation_player());
	r_state["advance_expression_base_node"] = String(tree->get_advance_expression_base_node());
	const Ref<AnimationRootNode> root = tree->get_root_animation_node();
	r_state["root_type"] = root.is_valid() ? root->get_class() : String();

	Ref<AnimationNodeStateMachine> state_machine;
	if (root.is_valid()) {
		state_machine = Ref<AnimationNodeStateMachine>(Object::cast_to<AnimationNodeStateMachine>(root.ptr()));
	}
	if (state_machine.is_valid()) {
		Array states;
		const LocalVector<StringName> names = state_machine->get_node_list();
		for (const StringName &name : names) {
			states.push_back(String(name));
		}
		r_state["states"] = states;
		r_state["state_count"] = states.size();
		r_state["transition_count"] = state_machine->get_transition_count();
		const AnimationNodeStateMachine::StateMachineType type = state_machine->get_state_machine_type();
		r_state["state_machine_type"] = type == AnimationNodeStateMachine::STATE_MACHINE_TYPE_NESTED ? "nested" :
				type == AnimationNodeStateMachine::STATE_MACHINE_TYPE_GROUPED ? "grouped" : "root";
		r_state["playback"] = _animation_tree_playback_state(tree);
	}

	Dictionary parameters;
	bool parameters_truncated = false;
	List<PropertyInfo> properties;
	tree->get_property_list(&properties);
	for (const PropertyInfo &info : properties) {
		if (!_is_tree_parameter(info)) {
			continue;
		}
		if (parameters.size() >= 128) {
			parameters_truncated = true;
			break;
		}
		parameters[String(info.name)] = _tree_parameter_json(tree->get(info.name));
	}
	r_state["parameters"] = parameters;
	r_state["parameter_count"] = parameters.size();
	r_state["parameters_truncated"] = parameters_truncated;
	return true;
}

static void _collect_animation_trees(Node *p_node, Array &r_trees, int &r_scanned) {
	if (p_node == nullptr || r_trees.size() >= 64 || r_scanned >= 4096) {
		return;
	}
	r_scanned++;
	Dictionary state;
	if (_animation_tree_state(p_node, state)) {
		r_trees.push_back(state);
	}
	for (int i = 0; i < p_node->get_child_count(); i++) {
		_collect_animation_trees(p_node->get_child(i), r_trees, r_scanned);
		if (r_trees.size() >= 64 || r_scanned >= 4096) {
			return;
		}
	}
}

static bool _find_tree_parameter(AnimationTree *p_tree, const String &p_name, String &r_full_name, PropertyInfo &r_info) {
	const String requested = p_name.strip_edges();
	r_full_name = requested.begins_with("parameters/") ? requested : "parameters/" + requested;
	List<PropertyInfo> properties;
	p_tree->get_property_list(&properties);
	for (const PropertyInfo &info : properties) {
		if (String(info.name) == r_full_name && _is_tree_parameter(info)) {
			r_info = info;
			return true;
		}
	}
	if (!requested.begins_with("parameters/")) {
		String match;
		int matches = 0;
		for (const PropertyInfo &info : properties) {
			if (!_is_tree_parameter(info)) {
				continue;
			}
			const String name = String(info.name);
			if (name == requested || name.ends_with("/" + requested)) {
				match = name;
				matches++;
			}
		}
		if (matches == 1) {
			r_full_name = match;
			for (const PropertyInfo &info : properties) {
				if (String(info.name) == match) {
					r_info = info;
					return true;
				}
			}
		}
	}
	return false;
}

static Array _tree_parameter_names(AnimationTree *p_tree) {
	Array names;
	List<PropertyInfo> properties;
	p_tree->get_property_list(&properties);
	for (const PropertyInfo &info : properties) {
		if (!_is_tree_parameter(info)) {
			continue;
		}
		names.push_back(String(info.name));
		if (names.size() >= 64) {
			break;
		}
	}
	return names;
}

static bool _tree_value_equal(const Variant &p_left, const Variant &p_right) {
	if (p_left.get_type() == Variant::FLOAT && p_right.get_type() == Variant::FLOAT) {
		return Math::is_equal_approx(double(p_left), double(p_right));
	}
	if (p_left.get_type() == Variant::STRING && p_right.get_type() == Variant::STRING_NAME) {
		return String(p_left) == String(p_right);
	}
	if (p_left.get_type() == Variant::STRING_NAME && p_right.get_type() == Variant::STRING) {
		return String(p_left) == String(p_right);
	}
	return p_left.get_type() == p_right.get_type() && p_left == p_right;
}

static void _dispose_script_instance(Object *p_instance) {	if (p_instance == nullptr || Object::cast_to<RefCounted>(p_instance) != nullptr) {
		return;
	}
	memdelete(p_instance);
}

static Dictionary _script_result_json(const Variant &p_result) {
	Dictionary data;
	switch (p_result.get_type()) {
		case Variant::NIL:
		case Variant::BOOL:
		case Variant::INT:
		case Variant::FLOAT:
		case Variant::STRING:
		case Variant::ARRAY:
		case Variant::DICTIONARY:
			data["result"] = p_result;
			break;
		default:
			data["result"] = String(p_result);
			break;
	}
	data["result_type"] = Variant::get_type_name(p_result.get_type());
	return data;
}

} // namespace

struct SignalWatch {
	ObjectID node_id;
	String path;
	StringName signal;
	bool fired = false;
	int count = 0;
	Array args;
	Callable callable;
};

namespace {

class SignalWatchCallable : public CallableCustom {
	SignalWatch *watch = nullptr;

	static bool compare_equal(const CallableCustom *p_a, const CallableCustom *p_b) {
		return p_a == p_b;
	}

	static bool compare_less(const CallableCustom *p_a, const CallableCustom *p_b) {
		return reinterpret_cast<uintptr_t>(p_a) < reinterpret_cast<uintptr_t>(p_b);
	}

public:
	explicit SignalWatchCallable(SignalWatch *p_watch) :
			watch(p_watch) {}

	uint32_t hash() const override {
		return uint32_t(reinterpret_cast<uintptr_t>(watch));
	}

	String get_as_text() const override {
		return "agent.runtime.signal_watch";
	}

	CompareEqualFunc get_compare_equal_func() const override {
		return compare_equal;
	}

	CompareLessFunc get_compare_less_func() const override {
		return compare_less;
	}

	ObjectID get_object() const override {
		return ObjectID();
	}

	bool is_valid() const override {
		return watch != nullptr;
	}

	void call(const Variant **p_arguments, int p_argcount, Variant &r_return_value, Callable::CallError &r_call_error) const override {
		if (watch == nullptr) {
			r_call_error.error = Callable::CallError::CALL_ERROR_INSTANCE_IS_NULL;
			return;
		}
		watch->fired = true;
		watch->count++;
		watch->args.clear();
		for (int i = 0; i < p_argcount; i++) {
			watch->args.push_back(*p_arguments[i]);
		}
		r_call_error.error = Callable::CallError::CALL_OK;
	}
};

} // namespace

GameEndpoint::GameEndpoint(AgentHost *p_host) :
		host(p_host),
		objects(p_host) {
}

void UpnpDiscovery::run() {
	{
		MutexLock<Mutex> lock(mutex);
		started = true;
	}
	int result = -1;
	int count = 0;
	Ref<RefCounted> discovered;
	Object *raw = ClassDB::instantiate("UPNP");
	RefCounted *ref_counted = Object::cast_to<RefCounted>(raw);
	if (ref_counted != nullptr) {
		discovered = Ref<RefCounted>(ref_counted);
		result = int(discovered->call("discover", 1000));
		count = int(discovered->call("get_device_count"));
	} else if (raw != nullptr) {
		memdelete(raw);
	}
	{
		MutexLock<Mutex> lock(mutex);
		upnp = discovered;
		discover_result = result;
		device_count = count;
		state = 2;
	}
	unreference();
}

void GameEndpoint::_adopt_upnp_result() {
	if (upnp_discovery.is_null()) {
		return;
	}
	Ref<RefCounted> discovered;
	{
		MutexLock<Mutex> lock(upnp_discovery->mutex);
		if (upnp_discovery->state != 2) {
			return;
		}
		discovered = upnp_discovery->upnp;
	}
	if (discovered.is_valid() && upnp_instance != discovered) {
		upnp_instance = discovered;
	}
}

GameEndpoint::~GameEndpoint() {
	_clear_signal_watch();
	objects.clear();
	_release_actions();
	if (peer.is_valid()) {
		peer->disconnect_from_host();
		peer.unref();
	}
	if (server.is_valid()) {
		server->stop();
		server.unref();
	}
}

bool GameEndpoint::start(int p_port, const String &p_token, const String &p_run_id) {
	token = p_token;
	run_id = p_run_id;
	started_ms = Time::get_singleton()->get_ticks_msec();
	incoming.clear();
	outgoing.clear();
	outgoing_offset = 0;
	GameLog::ensure_installed();
	server.instantiate();
	if (server.is_null()) {
		return false;
	}
	const Error err = server->listen(uint16_t(p_port), IPAddress("127.0.0.1"));
	return err == OK;
}

void GameEndpoint::_send(const Dictionary &p_message) {
	if (peer.is_null()) {
		return;
	}
	const String text = JSON::stringify(p_message) + "\n";
	const CharString utf8 = text.utf8();
	const int pending = outgoing.size() - outgoing_offset;
	if (int64_t(pending) + int64_t(utf8.length()) > MAX_RUNTIME_OUTGOING_BYTES) {
		// A client that never drains must not grow the game's memory without
		// bound. Drop the connection; the editor will reconnect on next request.
		outgoing.clear();
		outgoing_offset = 0;
		peer.unref();
		return;
	}
	const int start = outgoing.size();
	outgoing.resize(start + utf8.length());
	memcpy(outgoing.ptrw() + start, utf8.get_data(), utf8.length());
	_flush_outgoing(false);
}

void GameEndpoint::_flush_outgoing(bool p_block) {
	if (peer.is_null()) {
		outgoing.clear();
		outgoing_offset = 0;
		return;
	}
	const uint64_t deadline = Time::get_singleton()->get_ticks_msec() + 1000;
	while (outgoing_offset < outgoing.size()) {
		int sent = 0;
		const Error err = peer->put_partial_data(
				outgoing.ptr() + outgoing_offset,
				outgoing.size() - outgoing_offset, sent);
		if (sent > 0) {
			outgoing_offset += sent;
		}
		if (err == ERR_BUSY || (err == OK && sent == 0)) {
			if (!p_block || Time::get_singleton()->get_ticks_msec() >= deadline) {
				break;
			}
			peer->poll();
			OS::get_singleton()->delay_usec(1000);
			continue;
		}
		if (err != OK) {
			outgoing.clear();
			outgoing_offset = 0;
			peer.unref();
			return;
		}
	}
	if (outgoing_offset >= outgoing.size()) {
		outgoing.clear();
		outgoing_offset = 0;
	} else if (outgoing_offset > OUTGOING_COMPACT_THRESHOLD) {
		outgoing = outgoing.slice(outgoing_offset);
		outgoing_offset = 0;
	}
}

Dictionary GameEndpoint::_capture(const Dictionary &p_params) {
	Dictionary data;
	if (DisplayServer::get_singleton() == nullptr || DisplayServer::get_singleton()->get_name() == "headless") {
		data["code"] = "unsupported";
		data["reason"] = "no_renderer";
		return data;
	}
	SceneTree *tree = SceneTree::get_singleton();
	if (tree == nullptr || tree->get_root() == nullptr) {
		data["code"] = "unsupported";
		data["reason"] = "no_viewport";
		return data;
	}
	Viewport *viewport = tree->get_root();
	Dictionary viewport_data;
	String viewport_code;
	String viewport_message;
	viewport = _resolve_viewport(p_params, "runtime.capture", viewport_data, viewport_code, viewport_message);
	if (viewport == nullptr) {
		data["code"] = viewport_code;
		data["message"] = viewport_message;
		for (const String &key : { String("viewport"), String("container"), String("matches") }) {
			if (viewport_data.has(key)) {
				data[key] = viewport_data[key];
			}
		}
		return data;
	}
	if (viewport_data.has("container")) {
		data["container"] = viewport_data["container"];
	}
	const Ref<ViewportTexture> texture = viewport->get_texture();
	if (texture.is_null()) {
		data["code"] = "unsupported";
		data["reason"] = "no_renderer";
		return data;
	}
	Ref<Image> image = texture->get_image();
	if (image.is_null() || image->is_empty()) {
		data["code"] = "unsupported";
		data["reason"] = "no_renderer";
		return data;
	}
	const int max_width = CLAMP(p_params.has("max_width") ? int(p_params["max_width"]) : 0, 0, 4096);
	if (max_width > 0 && image->get_width() > max_width) {
		const int height = MAX(1, image->get_height() * max_width / image->get_width());
		image->resize(max_width, height, Image::INTERPOLATE_BILINEAR);
	}
	const bool has_sample_x = p_params.has("sample_x") && double(p_params["sample_x"]) >= 0.0;
	const bool has_sample_y = p_params.has("sample_y") && double(p_params["sample_y"]) >= 0.0;
	if (has_sample_x != has_sample_y) {
		data["code"] = "invalid_params";
		data["message"] = "sample_x and sample_y must be provided together";
		return data;
	}
	if (has_sample_x) {
		const double sample_x = double(p_params["sample_x"]);
		const double sample_y = double(p_params["sample_y"]);
		if (sample_x < 0.0 || sample_x > 1.0 || sample_y < 0.0 || sample_y > 1.0) {
			data["code"] = "invalid_params";
			data["message"] = "sample_x and sample_y must be within 0..1";
			return data;
		}
		const int pixel_x = CLAMP(int(sample_x * double(image->get_width() - 1)), 0, image->get_width() - 1);
		const int pixel_y = CLAMP(int(sample_y * double(image->get_height() - 1)), 0, image->get_height() - 1);
		const Color color = image->get_pixel(pixel_x, pixel_y);
		Array rgba;
		rgba.push_back(color.r);
		rgba.push_back(color.g);
		rgba.push_back(color.b);
		rgba.push_back(color.a);
		Dictionary sample;
		sample["x"] = sample_x;
		sample["y"] = sample_y;
		sample["pixel_x"] = pixel_x;
		sample["pixel_y"] = pixel_y;
		data["sample"] = sample;
		data["color"] = "#" + color.to_html(true);
		data["rgba"] = rgba;
	}
	if (p_params.has("stats") && bool(p_params["stats"])) {
		const int width = image->get_width();
		const int height = image->get_height();
		const int total_pixels = width * height;
		const int step = MAX(1, int(Math::ceil(Math::sqrt(double(total_pixels) / 65536.0))));
		int sampled = 0;
		int opaque = 0;
		double luminance_sum = 0.0;
		HashSet<uint32_t> colors;
		bool colors_capped = false;
		for (int y = 0; y < height; y += step) {
			for (int x = 0; x < width; x += step) {
				const Color pixel = image->get_pixel(x, y);
				sampled++;
				if (pixel.a > 0.001) {
					opaque++;
				}
				luminance_sum += pixel.get_luminance();
				const uint32_t key = pixel.to_rgba32();
				if (colors.size() < 1024) {
					colors.insert(key);
				} else if (!colors.has(key)) {
					colors_capped = true;
				}
			}
		}
		Dictionary stats;
		stats["sampled_pixels"] = sampled;
		stats["non_empty_ratio"] = sampled > 0 ? double(opaque) / double(sampled) : 0.0;
		stats["unique_colors"] = colors.size();
		stats["unique_colors_capped"] = colors_capped;
		stats["mean_luminance"] = sampled > 0 ? luminance_sum / double(sampled) : 0.0;
		stats["likely_blank"] = opaque == 0 || (colors.size() <= 1 && !colors_capped);
		data["stats"] = stats;
	}
	String logical;
	if (p_params.has("save_to")) {
		logical = String(p_params["save_to"]).strip_edges();
	}
	if (!logical.is_empty()) {
		logical = logical.simplify_path();
		if (!logical.begins_with("user://agent/") || !logical.ends_with(".png") || logical.contains("..")) {
			data["code"] = "invalid_params";
			data["message"] = "capture save_to must be a .png under user://agent/";
			return data;
		}
	} else {
		logical = "user://agent_runs/" + run_id + "/capture-" +
				String::num_int64(int64_t(Time::get_singleton()->get_ticks_msec())) + ".png";
	}
	const String absolute = ProjectSettings::get_singleton()->globalize_path(logical);
	Ref<DirAccess> da = DirAccess::create(DirAccess::ACCESS_FILESYSTEM);
	if (da.is_valid()) {
		da->make_dir_recursive(absolute.get_base_dir());
	}
	const Error err = image->save_png(absolute);
	if (err != OK) {
		data["code"] = "write_failed";
		data["message"] = "cannot write capture PNG";
		return data;
	}
	data["path"] = logical;
	data["absolute_path"] = absolute;
	data["viewport"] = String(viewport->get_path());
	data["mime"] = "image/png";
	data["width"] = image->get_width();
	data["height"] = image->get_height();
	data["captured_at_ms"] = int64_t(Time::get_singleton()->get_ticks_msec());
	data["frame"] = int64_t(Engine::get_singleton() != nullptr ? Engine::get_singleton()->get_process_frames() : 0);
	return data;
}

void GameEndpoint::_release_actions() {
	Input *input = Input::get_singleton();
	if (input != nullptr) {
		for (const StringName &action : pressed_actions) {
			input->action_release(action);
		}
	}
	if (!pointer_states.is_empty()) {
		SceneTree *tree = SceneTree::get_singleton();
		Viewport *root = tree != nullptr ? tree->get_root() : nullptr;
		Vector<String> keys;
		for (const KeyValue<String, PointerState> &kv : pointer_states) {
			keys.push_back(kv.key);
		}
		for (const String &key : keys) {
			HashMap<String, PointerState>::Iterator it = pointer_states.find(key);
			if (!it) {
				continue;
			}
			PointerState &state = it->value;
			if (state.mask.is_empty()) {
				continue;
			}
			Viewport *viewport = nullptr;
			if (root != nullptr) {
				if (key == String(root->get_path())) {
					viewport = root;
				} else {
					viewport = Object::cast_to<Viewport>(root->get_node_or_null(NodePath(key)));
				}
			}
			const MouseButton buttons[] = { MouseButton::LEFT, MouseButton::RIGHT, MouseButton::MIDDLE };
			for (MouseButton button : buttons) {
				const MouseButtonMask bit = _mask_for_button(button);
				if (!state.mask.has_flag(bit)) {
					continue;
				}
				state.mask.clear_flag(bit);
				Ref<InputEventMouseButton> event;
				event.instantiate();
				event->set_button_index(button);
				event->set_pressed(false);
				event->set_position(state.last_position);
				event->set_global_position(state.last_position);
				event->set_button_mask(state.mask);
				if (viewport != nullptr) {
					_send_input_event(viewport, event);
				} else if (input != nullptr) {
					input->parse_input_event(event);
				}
			}
		}
	}
	pressed_actions.clear();
	pointer_states.clear();
	timed_releases.clear();
}

void GameEndpoint::_release_timed() {
	if (timed_releases.is_empty()) {
		return;
	}
	Input *input = Input::get_singleton();
	if (input == nullptr) {
		timed_releases.clear();
		return;
	}
	const uint64_t now = Time::get_singleton()->get_ticks_msec();
	for (int i = timed_releases.size() - 1; i >= 0; i--) {
		const TimedRelease &release = timed_releases[i];
		if (now < release.due_ms) {
			continue;
		}
		Viewport *viewport = Object::cast_to<Viewport>(ObjectDB::get_instance(release.viewport_id));
		if (release.joypad) {
			Ref<InputEventJoypadButton> event;
			event.instantiate();
			event->set_button_index(JoyButton(release.joy_button));
			event->set_pressed(false);
			event->set_pressure(0.0f);
			_send_input_event(viewport, event);
		} else {
			for (int key : release.keys) {
				Ref<InputEventKey> event;
				event.instantiate();
				event->set_keycode(Key(key));
				event->set_physical_keycode(Key(key));
				event->set_key_label(Key(key));
				event->set_pressed(false);
				event->set_echo(false);
				_send_input_event(viewport, event);
			}
		}
		timed_releases.remove_at(i);
	}
}

Dictionary GameEndpoint::_scene_state() {
	Dictionary data;
	SceneTree *tree = SceneTree::get_singleton();
	data["available"] = tree != nullptr;
	if (tree == nullptr) {
		return data;
	}
	Node *current = tree->get_current_scene();
	data["has_scene"] = current != nullptr;
	data["scene_path"] = current != nullptr ? current->get_scene_file_path() : String();
	data["scene_name"] = current != nullptr ? String(current->get_name()) : String();
	data["paused"] = tree->is_paused();
	Node *root = tree->get_root();
	data["root_children"] = root != nullptr ? root->get_child_count() : 0;
	Engine *engine = Engine::get_singleton();
	data["frame"] = engine != nullptr ? int64_t(engine->get_process_frames()) : 0;
	return data;
}

bool GameEndpoint::_handle_scene(const Dictionary &p_params, Dictionary &r_data, String &r_code, String &r_message) {
	SceneTree *tree = SceneTree::get_singleton();
	if (tree == nullptr) {
		r_code = "unsupported";
		r_message = "runtime.scene needs a running SceneTree";
		return false;
	}
	const String action = p_params.has("action") ? String(p_params["action"]).strip_edges().to_lower() : String("state");
	Dictionary data = _scene_state();
	if (action == "state") {
		r_data = data;
		return true;
	}
	if (action == "pause" || action == "resume") {
		tree->set_pause(action == "pause");
		r_data = _scene_state();
		return true;
	}
	if (action == "change") {
		const String scene_path = p_params.has("scene_path") ? String(p_params["scene_path"]).strip_edges() : String();
		if (!scene_path.begins_with("res://")) {
			r_code = "invalid_params";
			r_message = "runtime.scene action=change needs a res:// scene path";
			data["scene_path"] = scene_path;
			r_data = data;
			return false;
		}
		const String lower = scene_path.to_lower();
		if (!lower.ends_with(".tscn") && !lower.ends_with(".scn")) {
			r_code = "invalid_params";
			r_message = "runtime.scene action=change only accepts .tscn or .scn";
			data["scene_path"] = scene_path;
			r_data = data;
			return false;
		}
		if (!ResourceLoader::exists(scene_path, "PackedScene")) {
			r_code = "not_found";
			r_message = "scene does not exist or is not a PackedScene";
			data["scene_path"] = scene_path;
			r_data = data;
			return false;
		}
		const String previous = String(data.get("scene_path", ""));
		const Error error = tree->change_scene_to_file(scene_path);
		data = _scene_state();
		data["previous_scene_path"] = previous;
		data["requested_scene_path"] = scene_path;
		data["accepted"] = error == OK;
		data["pending"] = error == OK;
		data["change_error"] = int(error);
		r_data = data;
		if (error != OK) {
			r_code = "scene_change_failed";
			r_message = "SceneTree::change_scene_to_file returned error " + String::num_int64(int64_t(error));
			return false;
		}
		return true;
	}
	if (action == "reload") {
		if (tree->get_current_scene() == nullptr) {
			r_code = "precondition_failed";
			r_message = "runtime.scene action=reload needs a current scene";
			r_data = data;
			return false;
		}
		const String previous = String(data.get("scene_path", ""));
		const Error error = tree->reload_current_scene();
		data = _scene_state();
		data["previous_scene_path"] = previous;
		data["accepted"] = error == OK;
		data["pending"] = error == OK;
		data["reload_error"] = int(error);
		r_data = data;
		if (error != OK) {
			r_code = "scene_reload_failed";
			r_message = "SceneTree::reload_current_scene returned error " + String::num_int64(int64_t(error));
			return false;
		}
		return true;
	}
	r_code = "invalid_params";
	r_message = "runtime.scene action must be state, pause, resume, change or reload";
	r_data = data;
	return false;
}

Dictionary GameEndpoint::_state() {
	Dictionary data;
	Engine *engine = Engine::get_singleton();
	data["ready"] = engine != nullptr && engine->get_process_frames() > 0;
	data["frame"] = engine != nullptr ? int64_t(engine->get_process_frames()) : 0;
	data["physics_frame"] = engine != nullptr ? int64_t(engine->get_physics_frames()) : 0;
	data["elapsed_ms"] = game_elapsed_ms;
	data["wall_elapsed_ms"] = int64_t(Time::get_singleton()->get_ticks_msec() - started_ms);
	if (engine != nullptr) {
		data["time_scale"] = engine->get_time_scale();
		data["effective_time_scale"] = engine->get_effective_time_scale();
		data["frozen"] = Math::is_zero_approx(engine->get_effective_time_scale());
	}
	Array pressed;
	for (const StringName &action : pressed_actions) {
		pressed.push_back(String(action));
	}
	pressed.sort();
	data["pressed_actions"] = pressed;
	const int64_t frame = engine != nullptr ? int64_t(engine->get_process_frames()) : 0;
	bool pending = step_pending;
	if (pending) {
		data["step_target_frame"] = step_target_frame;
		if (frame >= step_target_frame) {
			pending = false;
		}
	}
	step_pending = pending;
	data["step_pending"] = pending;
	data["commands"] = host != nullptr ? host->list_game_commands() : Array();
	data["object_handles"] = objects.handle_count();
	return data;
}

Dictionary GameEndpoint::_stats() {
	Dictionary data;
	Performance *performance = Performance::get_singleton();
	if (performance != nullptr) {
		data["fps"] = performance->get_monitor(Performance::TIME_FPS);
		data["process_ms"] = performance->get_monitor(Performance::TIME_PROCESS) * 1000.0;
		data["physics_ms"] = performance->get_monitor(Performance::TIME_PHYSICS_PROCESS) * 1000.0;
		data["navigation_ms"] = performance->get_monitor(Performance::TIME_NAVIGATION_PROCESS) * 1000.0;
		data["memory_static"] = int64_t(performance->get_monitor(Performance::MEMORY_STATIC));
		data["objects"] = int64_t(performance->get_monitor(Performance::OBJECT_COUNT));
		data["resources"] = int64_t(performance->get_monitor(Performance::OBJECT_RESOURCE_COUNT));
		data["nodes"] = int64_t(performance->get_monitor(Performance::OBJECT_NODE_COUNT));
		data["orphan_nodes"] = int64_t(performance->get_monitor(Performance::OBJECT_ORPHAN_NODE_COUNT));
		data["draw_calls"] = int64_t(performance->get_monitor(Performance::RENDER_TOTAL_DRAW_CALLS_IN_FRAME));
		data["primitives"] = int64_t(performance->get_monitor(Performance::RENDER_TOTAL_PRIMITIVES_IN_FRAME));
		data["video_mem"] = int64_t(performance->get_monitor(Performance::RENDER_VIDEO_MEM_USED));
		data["physics_2d_active"] = int64_t(performance->get_monitor(Performance::PHYSICS_2D_ACTIVE_OBJECTS));
		data["physics_3d_active"] = int64_t(performance->get_monitor(Performance::PHYSICS_3D_ACTIVE_OBJECTS));
		data["navigation_regions"] = int64_t(performance->get_monitor(Performance::NAVIGATION_REGION_COUNT));
		data["navigation_agents"] = int64_t(performance->get_monitor(Performance::NAVIGATION_AGENT_COUNT));
		data["navigation_polygons"] = int64_t(performance->get_monitor(Performance::NAVIGATION_POLYGON_COUNT));
	}
	Engine *engine = Engine::get_singleton();
	if (engine != nullptr) {
		data["frames_drawn"] = int64_t(engine->get_frames_drawn());
		data["process_frames"] = int64_t(engine->get_process_frames());
		data["physics_frames"] = int64_t(engine->get_physics_frames());
	}
	SceneTree *tree = SceneTree::get_singleton();
	if (tree != nullptr) {
		Ref<MultiplayerAPI> multiplayer = tree->get_multiplayer();
		if (multiplayer.is_valid()) {
			Dictionary net;
			net["unique_id"] = multiplayer->get_unique_id();
			net["is_server"] = multiplayer->is_server();
			net["has_peer"] = multiplayer->has_multiplayer_peer();
			Array peers;
			const Vector<int> peer_ids = multiplayer->get_peer_ids();
			for (int i = 0; i < peer_ids.size(); i++) {
				peers.push_back(peer_ids[i]);
			}
			net["peers"] = peers;
			net["peer_count"] = peers.size();
			data["multiplayer"] = net;
		}
	}
	XRServer *xr = XRServer::get_singleton();
	if (xr != nullptr) {
		Dictionary xr_data;
		xr_data["interface_count"] = xr->get_interface_count();
		const Ref<XRInterface> primary = xr->get_primary_interface();
		xr_data["primary_interface"] = primary.is_valid() ? String(primary->get_name()) : String();
		xr_data["tracker_count"] = xr->get_trackers(XRServer::TRACKER_ANY).size();
		xr_data["world_scale"] = xr->get_world_scale();
		data["xr"] = xr_data;
	}
	OS *os = OS::get_singleton();
	if (os != nullptr) {
		Dictionary system;
		system["name"] = os->get_name();
		system["version"] = os->get_version();
		system["locale"] = os->get_locale();
		system["processor_count"] = os->get_processor_count();
		system["ticks_msec"] = int64_t(os->get_ticks_msec());
		system["headless"] = DisplayServer::get_singleton() == nullptr ||
				DisplayServer::get_singleton()->get_name() == "headless";
		data["system"] = system;
	}
	DisplayServer *display = DisplayServer::get_singleton();
	if (display != nullptr) {
		Dictionary display_data;
		display_data["name"] = display->get_name();
		display_data["screen_count"] = display->get_screen_count();
		display_data["primary_screen"] = display->get_primary_screen();
		const Size2i screen_size = display->screen_get_size(display->get_primary_screen());
		display_data["screen_width"] = screen_size.x;
		display_data["screen_height"] = screen_size.y;
		const Size2i window_size = display->window_get_size();
		display_data["window_width"] = window_size.x;
		display_data["window_height"] = window_size.y;
		display_data["window_mode"] = int(display->window_get_mode());
		data["display"] = display_data;
	}
	AudioServer *audio = AudioServer::get_singleton();
	if (audio != nullptr) {
		Dictionary audio_data;
		audio_data["driver"] = audio->get_driver_name();
		audio_data["output_device"] = audio->get_output_device();
		audio_data["mix_rate"] = audio->get_mix_rate();
		audio_data["speaker_mode"] = int(audio->get_speaker_mode());
		audio_data["output_latency_ms"] = audio->get_output_latency() * 1000.0;
		data["audio"] = audio_data;
	}
	RenderingServer *rendering = RenderingServer::get_singleton();
	if (rendering != nullptr) {
		Dictionary render_data;
		render_data["driver"] = rendering->get_current_rendering_driver_name();
		render_data["method"] = rendering->get_current_rendering_method();
		render_data["adapter"] = rendering->get_video_adapter_name();
		render_data["vendor"] = rendering->get_video_adapter_vendor();
		render_data["api_version"] = rendering->get_video_adapter_api_version();
		data["rendering"] = render_data;
	}
	return data;
}

Dictionary GameEndpoint::_profile(int p_frames) const {
	Dictionary data;
	const int available = profile_history.size();
	const int count = MIN(MAX(p_frames, 0), available);
	data["samples"] = count;
	data["requested"] = p_frames;
	data["capacity"] = int(PROFILE_HISTORY_LIMIT);
	if (count <= 0) {
		data["metrics"] = Dictionary();
		return data;
	}
	const int start = available - count;
	const Dictionary &first = profile_history[start];
	const Array keys = first.keys();
	Dictionary metrics;
	for (int k = 0; k < keys.size(); k++) {
		const String key = keys[k];
		const Variant first_value = first.get(key, Variant());
		if (first_value.get_type() != Variant::FLOAT && first_value.get_type() != Variant::INT) {
			continue;
		}
		double sum = 0.0;
		double minimum = 0.0;
		double maximum = 0.0;
		double last = 0.0;
		for (int i = 0; i < count; i++) {
			const Variant value = profile_history[start + i].get(key, Variant());
			if (value.get_type() != Variant::FLOAT && value.get_type() != Variant::INT) {
				continue;
			}
			const double number = double(value);
			if (i == 0) {
				minimum = number;
				maximum = number;
			} else {
				minimum = MIN(minimum, number);
				maximum = MAX(maximum, number);
			}
			sum += number;
			last = number;
		}
		Dictionary metric;
		metric["avg"] = sum / double(count);
		metric["min"] = minimum;
		metric["max"] = maximum;
		metric["last"] = last;
		metrics[key] = metric;
	}
	data["metrics"] = metrics;
	return data;
}

Dictionary GameEndpoint::_script_profile_data() const {
	Dictionary data;
	data["active"] = script_profile_active;
	data["started_at_ms"] = script_profile_started_ms;
	data["elapsed_ms"] = script_profile_started_ms > 0
			? int64_t(Time::get_singleton()->get_ticks_msec()) - script_profile_started_ms
			: 0;

	struct Row {
		String language;
		String signature;
		uint64_t call_count = 0;
		uint64_t total_time = 0;
		uint64_t self_time = 0;
		uint64_t internal_time = 0;
	};
	struct RowSort {
		bool operator()(const Row &p_a, const Row &p_b) const {
			return p_a.self_time > p_b.self_time;
		}
	};

	Vector<Row> rows;
	bool truncated = false;
	int languages_with_data = 0;
	const int language_count = ScriptServer::get_language_count();
	for (int i = 0; i < language_count; i++) {
		ScriptLanguage *language = ScriptServer::get_language(i);
		if (language == nullptr) {
			continue;
		}
		constexpr int MAX_ROWS = 8192;
		Vector<ScriptLanguage::ProfilingInfo> info;
		info.resize(MAX_ROWS);
		const int count = language->profiling_get_accumulated_data(info.ptrw(), MAX_ROWS);
		if (count >= MAX_ROWS) {
			truncated = true;
		}
		bool language_has_data = false;
		for (int j = 0; j < count; j++) {
			const ScriptLanguage::ProfilingInfo &entry = info[j];
			if (entry.call_count == 0) {
				continue;
			}
			Row row;
			row.language = language->get_name();
			row.signature = String(entry.signature);
			row.call_count = entry.call_count;
			row.total_time = entry.total_time;
			row.self_time = entry.self_time;
			row.internal_time = entry.internal_time;
			rows.push_back(row);
			language_has_data = true;
		}
		if (language_has_data) {
			languages_with_data++;
		}
	}
	rows.sort_custom<RowSort>();

	Array functions;
	for (int i = 0; i < rows.size(); i++) {
		Dictionary item;
		item["language"] = rows[i].language;
		item["signature"] = rows[i].signature;
		item["call_count"] = rows[i].call_count;
		item["total_time_us"] = rows[i].total_time;
		item["self_time_us"] = rows[i].self_time;
		item["internal_time_us"] = rows[i].internal_time;
		item["total_time_ms"] = double(rows[i].total_time) / 1000.0;
		item["self_time_ms"] = double(rows[i].self_time) / 1000.0;
		functions.push_back(item);
	}
	data["functions"] = functions;
	data["function_count"] = functions.size();
	data["languages_with_data"] = languages_with_data;
	data["truncated"] = truncated;
	return data;
}

bool GameEndpoint::_handle_script_profile(const Dictionary &p_params, Dictionary &r_data,
		String &r_code, String &r_message) {
	const String action = p_params.has("action") ? String(p_params["action"]).strip_edges() : String("read");
	if (action == "start") {
		const bool already_active = script_profile_active;
		if (!script_profile_active) {
			for (int i = 0; i < ScriptServer::get_language_count(); i++) {
				ScriptLanguage *language = ScriptServer::get_language(i);
				if (language != nullptr) {
					language->profiling_set_save_native_calls(true);
					language->profiling_start();
				}
			}
			script_profile_active = true;
			script_profile_started_ms = int64_t(Time::get_singleton()->get_ticks_msec());
		}
		r_data = _script_profile_data();
		r_data["started"] = true;
		r_data["already_active"] = already_active;
		return true;
	}
	if (action == "stop") {
		if (script_profile_active) {
			for (int i = 0; i < ScriptServer::get_language_count(); i++) {
				ScriptLanguage *language = ScriptServer::get_language(i);
				if (language != nullptr) {
					language->profiling_stop();
				}
			}
			script_profile_active = false;
		}
		r_data = _script_profile_data();
		r_data["stopped"] = true;
		return true;
	}
	if (action == "read") {
		r_data = _script_profile_data();
		return true;
	}
	r_code = "invalid_params";
	r_message = "script profile action must be start, stop or read";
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


Node *GameEndpoint::_resolve_rpc_node(const String &p_path, Dictionary &r_data, String &r_code, String &r_message) {
	String path = p_path.strip_edges();
	if (path.is_empty()) {
		r_code = "precondition_failed";
		r_message = "node is required";
		return nullptr;
	}
	SceneTree *tree = SceneTree::get_singleton();
	Node *root = tree != nullptr ? tree->get_root() : nullptr;
	if (root == nullptr) {
		r_code = "runtime_unavailable";
		r_message = "scene tree is not available";
		return nullptr;
	}
	Node *node = path == "/root" ? root : root->get_node_or_null(NodePath(path));
	if (node == nullptr && !path.begins_with("/")) {
		node = root->get_node_or_null(NodePath(path));
	}
	if (node == nullptr) {
		r_data["node"] = path;
		r_code = "not_found";
		r_message = "game node does not exist";
	}
	return node;
}

void GameEndpoint::_clear_signal_watch() {
	if (signal_watch == nullptr) {
		return;
	}
	Object *object = ObjectDB::get_instance(signal_watch->node_id);
	Node *node = Object::cast_to<Node>(object);
	if (node != nullptr && signal_watch->callable.is_valid() && node->is_connected(signal_watch->signal, signal_watch->callable)) {
		node->disconnect(signal_watch->signal, signal_watch->callable);
	}
	signal_watch->callable = Callable();
	memdelete(signal_watch);
	signal_watch = nullptr;
}

bool GameEndpoint::_handle_signal(const Dictionary &p_params, Dictionary &r_data, String &r_code, String &r_message) {
	const String action = p_params.has("action") ? String(p_params["action"]).strip_edges().to_lower() : String("poll");
	if (action == "watch") {
		_clear_signal_watch();
		const String path = p_params.has("path") ? String(p_params["path"]).strip_edges() : String();
		const String signal_name = p_params.has("signal") ? String(p_params["signal"]).strip_edges() : String();
		if (path.is_empty() || signal_name.is_empty()) {
			r_code = "precondition_failed";
			r_message = "runtime.signal watch needs path and signal";
			return false;
		}
		Node *node = _resolve_rpc_node(path, r_data, r_code, r_message);
		if (node == nullptr) {
			return false;
		}
		const StringName name(signal_name);
		if (!node->has_signal(name)) {
			r_data["node"] = path;
			r_data["signal"] = signal_name;
			r_data["fix"] = "check the signal name against Node.get_signal_list()";
			r_code = "not_found";
			r_message = "node has no such signal";
			return false;
		}
		SignalWatch *watch = memnew(SignalWatch);
		watch->node_id = node->get_instance_id();
		watch->path = String(node->get_path());
		watch->signal = name;
		watch->callable = Callable(memnew(SignalWatchCallable(watch)));
		const Error connect_error = node->connect(name, watch->callable, Object::CONNECT_ONE_SHOT);
		if (connect_error != OK) {
			watch->callable = Callable();
			memdelete(watch);
			r_data["node"] = path;
			r_data["signal"] = signal_name;
			r_data["error"] = int(connect_error);
			r_code = "connection_failed";
			r_message = "could not connect to the signal";
			return false;
		}
		signal_watch = watch;
		r_data["action"] = "watch";
		r_data["watching"] = true;
		r_data["node"] = watch->path;
		r_data["signal"] = signal_name;
		return true;
	}
	if (action == "poll") {
		if (signal_watch == nullptr) {
			r_data["action"] = "poll";
			r_data["watching"] = false;
			r_data["fired"] = false;
			return true;
		}
		r_data["action"] = "poll";
		r_data["watching"] = true;
		r_data["fired"] = signal_watch->fired;
		r_data["count"] = signal_watch->count;
		r_data["node"] = signal_watch->path;
		r_data["signal"] = String(signal_watch->signal);
		r_data["node_alive"] = ObjectDB::get_instance(signal_watch->node_id) != nullptr;
		if (signal_watch->fired) {
			r_data["args"] = signal_watch->args;
		}
		return true;
	}
	if (action == "unwatch") {
		_clear_signal_watch();
		r_data["action"] = "unwatch";
		r_data["watching"] = false;
		return true;
	}
	r_data["action"] = action;
	r_data["actions"] = Array{ "watch", "poll", "unwatch" };
	r_code = "invalid_params";
	r_message = "runtime.signal action must be watch, poll or unwatch";
	return false;
}

bool GameEndpoint::_handle_audio(const Dictionary &p_params, bool p_dry_run, Dictionary &r_data, String &r_code, String &r_message) {
	AudioServer *audio_server = AudioServer::get_singleton();
	if (audio_server == nullptr) {
		r_code = "unsupported";
		r_message = "this process has no AudioServer";
		return false;
	}
	const String action = p_params.has("action") ? String(p_params["action"]).strip_edges().to_lower() : String("state");
	if (action == "state") {
		r_data["mix_rate"] = audio_server->get_mix_rate();
		r_data["speaker_mode"] = int(audio_server->get_speaker_mode());
		r_data["bus_count"] = audio_server->get_bus_count();
		Array buses;
		for (int i = 0; i < audio_server->get_bus_count(); i++) {
			buses.push_back(_audio_bus_state(audio_server, i));
		}
		r_data["buses"] = buses;
		Array players;
		int scanned = 0;
		SceneTree *tree = SceneTree::get_singleton();
		_collect_audio_players(tree != nullptr ? tree->get_root() : nullptr, players, scanned);
		r_data["players"] = players;
		r_data["player_count"] = players.size();
		r_data["scanned_nodes"] = scanned;
		return true;
	}
	if (action == "bus") {
		const String bus_name = p_params.has("bus") ? String(p_params["bus"]).strip_edges() : String();
		const String bus_op = p_params.has("bus_op") ? String(p_params["bus_op"]).strip_edges().to_lower() : String("set");
		if (bus_op != "set" && bus_op != "create" && bus_op != "remove" && bus_op != "move") {
			r_data["bus_op"] = bus_op;
			r_data["allowed"] = Array{ "set", "create", "remove", "move" };
			r_code = "invalid_params";
			r_message = "runtime.audio bus_op must be set, create, remove or move";
			return false;
		}
		if (bus_name.is_empty()) {
			r_code = "precondition_failed";
			r_message = "runtime.audio action=bus needs bus";
			return false;
		}
		if (bus_op == "create") {
			if (_find_audio_bus(audio_server, bus_name) >= 0) {
				r_data["bus"] = bus_name;
				r_code = "conflict";
				r_message = "audio bus already exists";
				return false;
			}
			const int bus_count = audio_server->get_bus_count();
			int at_position = -1;
			if (p_params.has("to") && int(p_params["to"]) >= 0) {
				at_position = int(p_params["to"]);
				if (at_position < 1 || at_position > bus_count) {
					r_data["to"] = at_position;
					r_data["bus_count"] = bus_count;
					r_code = "invalid_params";
					r_message = "new audio bus position is out of range";
					return false;
				}
			}
			const String send_name = p_params.has("send") ? String(p_params["send"]).strip_edges() : String("Master");
			if (send_name.is_empty() || _find_audio_bus(audio_server, send_name) < 0) {
				r_data["send"] = send_name;
				r_data["available"] = _audio_bus_names(audio_server);
				r_code = "invalid_params";
				r_message = "new audio bus send does not exist";
				return false;
			}
			if (send_name == bus_name) {
				r_data["send"] = send_name;
				r_code = "conflict";
				r_message = "audio bus cannot send to itself";
				return false;
			}
			Dictionary preview;
			preview["name"] = bus_name;
			preview["send"] = send_name;
			if (p_params.has("volume_db")) {
				preview["volume_db"] = CLAMP(double(p_params["volume_db"]), -80.0, 24.0);
			}
			if (p_params.has("mute")) {
				preview["mute"] = bool(p_params["mute"]);
			}
			if (p_params.has("solo")) {
				preview["solo"] = bool(p_params["solo"]);
			}
			if (p_params.has("bypass")) {
				preview["bypass"] = bool(p_params["bypass"]);
			}
			r_data["bus"] = bus_name;
			r_data["to"] = at_position;
			r_data["before"] = _audio_bus_names(audio_server);
			r_data["after"] = preview;
			if (p_dry_run) {
				r_data["would_apply"] = true;
				r_data["applied"] = false;
				return true;
			}
			audio_server->add_bus(at_position);
			const int index = at_position < 0 ? audio_server->get_bus_count() - 1 : at_position;
			audio_server->set_bus_name(index, bus_name);
			audio_server->set_bus_send(index, StringName(send_name));
			if (String(audio_server->get_bus_name(index)) != bus_name || String(audio_server->get_bus_send(index)) != send_name) {
				audio_server->remove_bus(index);
				r_data["bus"] = bus_name;
				r_code = "internal";
				r_message = "new audio bus could not be named or routed";
				return false;
			}
			String apply_error;
			Dictionary after = _audio_bus_state(audio_server, index);
			if (!_audio_apply_bus_fields(audio_server, index, p_params, after, apply_error)) {
				audio_server->remove_bus(index);
				r_data["bus"] = bus_name;
				r_code = "internal";
				r_message = apply_error;
				return false;
			}
			r_data["index"] = index;
			r_data["state"] = _audio_bus_state(audio_server, index);
			r_data["applied"] = true;
			return true;
		}
		const int index = _find_audio_bus(audio_server, bus_name);
		if (index < 0) {
			r_data["bus"] = bus_name;
			r_data["available"] = _audio_bus_names(audio_server);
			r_code = "not_found";
			r_message = "audio bus does not exist";
			return false;
		}
		if (bus_op == "remove") {
			if (index == 0 || bus_name == "Master") {
				r_data["bus"] = bus_name;
				r_code = "conflict";
				r_message = "Master audio bus cannot be removed";
				return false;
			}
			Array senders;
			for (int i = 0; i < audio_server->get_bus_count(); i++) {
				if (i != index && String(audio_server->get_bus_send(i)) == bus_name) {
					senders.push_back(audio_server->get_bus_name(i));
				}
			}
			if (!senders.is_empty()) {
				r_data["bus"] = bus_name;
				r_data["senders"] = senders;
				r_code = "conflict";
				r_message = "audio bus is still used as a send target";
				return false;
			}
			Dictionary before = _audio_bus_state(audio_server, index);
			r_data["bus"] = bus_name;
			r_data["before"] = before;
			if (p_dry_run) {
				r_data["would_apply"] = true;
				r_data["applied"] = false;
				return true;
			}
			audio_server->remove_bus(index);
			r_data["removed"] = bus_name;
			r_data["bus_count"] = audio_server->get_bus_count();
			r_data["buses"] = _audio_bus_names(audio_server);
			r_data["applied"] = true;
			return true;
		}
		if (bus_op == "move") {
			if (index == 0) {
				r_data["bus"] = bus_name;
				r_code = "conflict";
				r_message = "Master audio bus cannot be moved";
				return false;
			}
			if (!p_params.has("to") || int(p_params["to"]) < 0) {
				r_data["bus"] = bus_name;
				r_code = "precondition_failed";
				r_message = "runtime.audio bus_op=move needs to";
				return false;
			}
			const int to_index = int(p_params["to"]);
			const int bus_count = audio_server->get_bus_count();
			if (to_index < 1 || to_index >= bus_count) {
				r_data["bus"] = bus_name;
				r_data["to"] = to_index;
				r_data["bus_count"] = bus_count;
				r_code = "invalid_params";
				r_message = "audio bus target position is out of range";
				return false;
			}
			Dictionary before = _audio_bus_state(audio_server, index);
			r_data["bus"] = bus_name;
			r_data["from"] = index;
			r_data["to"] = to_index;
			r_data["before"] = before;
			if (p_dry_run) {
				r_data["would_apply"] = true;
				r_data["applied"] = false;
				return true;
			}
			audio_server->move_bus(index, to_index);
			r_data["state"] = _audio_bus_state(audio_server, to_index);
			r_data["applied"] = true;
			return true;
		}
		const bool has_send = p_params.has("send");
		if (has_send) {
			const String send_name = String(p_params["send"]).strip_edges();
			if (send_name.is_empty() || _find_audio_bus(audio_server, send_name) < 0) {
				r_data["bus"] = bus_name;
				r_data["send"] = send_name;
				r_data["available"] = _audio_bus_names(audio_server);
				r_code = "invalid_params";
				r_message = "audio bus send does not exist";
				return false;
			}
			if (_audio_send_would_cycle(audio_server, index, StringName(send_name))) {
				r_data["bus"] = bus_name;
				r_data["send"] = send_name;
				r_code = "conflict";
				r_message = "audio bus send would create a cycle";
				return false;
			}
		}
		Dictionary before = _audio_bus_state(audio_server, index);
		Dictionary after = before.duplicate(true);
		if (p_params.has("volume_db")) {
			after["volume_db"] = CLAMP(double(p_params["volume_db"]), -80.0, 24.0);
		}
		if (p_params.has("mute")) {
			after["mute"] = bool(p_params["mute"]);
		}
		if (p_params.has("solo")) {
			after["solo"] = bool(p_params["solo"]);
		}
		if (p_params.has("bypass")) {
			after["bypass"] = bool(p_params["bypass"]);
		}
		if (has_send) {
			after["send"] = String(p_params["send"]).strip_edges();
		}
		r_data["bus"] = bus_name;
		r_data["before"] = before;
		r_data["after"] = after;
		if (p_dry_run) {
			r_data["would_apply"] = true;
			r_data["applied"] = false;
			return true;
		}
		String apply_error;
		if (!_audio_apply_bus_fields(audio_server, index, p_params, after, apply_error)) {
			r_data["bus"] = bus_name;
			r_code = "internal";
			r_message = apply_error;
			return false;
		}
		r_data["state"] = _audio_bus_state(audio_server, index);
		r_data["applied"] = true;
		return true;
	}
	if (action == "effect") {
		const String bus_name = p_params.has("bus") ? String(p_params["bus"]).strip_edges() : String();
		const int index = _find_audio_bus(audio_server, bus_name);
		if (index < 0) {
			r_data["bus"] = bus_name;
			r_data["available"] = _audio_bus_names(audio_server);
			r_code = "not_found";
			r_message = "audio bus does not exist";
			return false;
		}
		const int effect_count = audio_server->get_bus_effect_count(index);
		const String effect_op = p_params.has("effect_op") ? String(p_params["effect_op"]).strip_edges().to_lower() : String("set");
		if (effect_op != "set" && effect_op != "add" && effect_op != "remove" && effect_op != "move") {
			r_data["bus"] = bus_name;
			r_data["effect_op"] = effect_op;
			r_data["allowed"] = Array{ "set", "add", "remove", "move" };
			r_code = "invalid_params";
			r_message = "runtime.audio effect_op must be set, add, remove or move";
			return false;
		}
		if (effect_op == "add") {
			const String effect_class = p_params.has("effect_class") ? String(p_params["effect_class"]).strip_edges() : String();
			if (effect_class.is_empty()) {
				r_data["bus"] = bus_name;
				r_code = "precondition_failed";
				r_message = "runtime.audio effect_op=add needs effect_class";
				return false;
			}
			const int at_position = p_params.has("at_position") ? int(p_params["at_position"]) : -1;
			if (at_position < -1 || at_position > effect_count) {
				r_data["bus"] = bus_name;
				r_data["at_position"] = at_position;
				r_data["effect_count"] = effect_count;
				r_code = "invalid_params";
				r_message = "audio effect position is out of range";
				return false;
			}
			if (p_params.has("parameters") && p_params["parameters"].get_type() != Variant::DICTIONARY) {
				r_data["bus"] = bus_name;
				r_data["param"] = "parameters";
				r_data["expected"] = "object";
				r_code = "invalid_params";
				r_message = "runtime.audio parameters must be an object";
				return false;
			}
			Object *raw = ClassDB::instantiate(StringName(effect_class));
			AudioEffect *raw_effect = Object::cast_to<AudioEffect>(raw);
			if (raw_effect == nullptr) {
				if (raw != nullptr) {
					memdelete(raw);
				}
				r_data["bus"] = bus_name;
				r_data["effect_class"] = effect_class;
				r_code = "invalid_params";
				r_message = "effect_class is not an instantiable AudioEffect";
				return false;
			}
			Ref<AudioEffect> new_effect(raw_effect);
			if (p_params.has("parameters")) {
				String parameter_error;
				if (!_apply_audio_effect_parameters(new_effect, Dictionary(p_params["parameters"]), parameter_error)) {
					r_data["bus"] = bus_name;
					r_data["effect_class"] = effect_class;
					r_code = "invalid_params";
					r_message = parameter_error;
					return false;
				}
			}
			const int new_index = at_position < 0 || at_position == effect_count ? effect_count : at_position;
			const bool enabled = p_params.has("enabled") ? bool(p_params["enabled"]) : true;
			Dictionary preview;
			preview["index"] = new_index;
			preview["class"] = effect_class;
			preview["name"] = effect_class;
			preview["enabled"] = enabled;
			preview["parameters"] = _audio_effect_parameters(new_effect);
			r_data["bus"] = bus_name;
			r_data["effect"] = new_index;
			r_data["effect_class"] = effect_class;
			r_data["at_position"] = at_position;
			r_data["before"] = _audio_bus_state(audio_server, index);
			r_data["after"] = preview;
			if (p_dry_run) {
				r_data["would_apply"] = true;
				r_data["applied"] = false;
				return true;
			}
			audio_server->add_bus_effect(index, new_effect, at_position == effect_count ? -1 : at_position);
			if (!enabled) {
				audio_server->set_bus_effect_enabled(index, new_index, false);
			}
			r_data["state"] = _audio_effect_state(audio_server, index, new_index);
			r_data["applied"] = true;
			return true;
		}
		const int effect_index = p_params.has("effect") ? int(p_params["effect"]) : -1;
		if (effect_index < 0 || effect_index >= effect_count) {
			Array available;
			for (int i = 0; i < effect_count; i++) {
				available.push_back(i);
			}
			r_data["bus"] = bus_name;
			r_data["effect"] = effect_index;
			r_data["effect_count"] = effect_count;
			r_data["available"] = available;
			r_code = "not_found";
			r_message = "audio bus effect does not exist";
			return false;
		}
		const Ref<AudioEffect> effect = audio_server->get_bus_effect(index, effect_index);
		if (effect.is_null()) {
			r_data["bus"] = bus_name;
			r_data["effect"] = effect_index;
			r_code = "precondition_failed";
			r_message = "audio bus effect is not a valid AudioEffect";
			return false;
		}
		if (effect_op == "remove") {
			Dictionary before = _audio_effect_state(audio_server, index, effect_index);
			r_data["bus"] = bus_name;
			r_data["effect"] = effect_index;
			r_data["before"] = before;
			if (p_dry_run) {
				r_data["would_apply"] = true;
				r_data["applied"] = false;
				return true;
			}
			audio_server->remove_bus_effect(index, effect_index);
			r_data["effect_count"] = audio_server->get_bus_effect_count(index);
			r_data["effects"] = _audio_bus_state(audio_server, index)["effects"];
			r_data["applied"] = true;
			return true;
		}
		if (effect_op == "move") {
			if (!p_params.has("to")) {
				r_data["bus"] = bus_name;
				r_data["effect"] = effect_index;
				r_code = "precondition_failed";
				r_message = "runtime.audio effect_op=move needs to";
				return false;
			}
			const int to_index = int(p_params["to"]);
			if (to_index < 0 || to_index >= effect_count) {
				r_data["bus"] = bus_name;
				r_data["effect"] = effect_index;
				r_data["to"] = to_index;
				r_data["effect_count"] = effect_count;
				r_code = "invalid_params";
				r_message = "audio effect target position is out of range";
				return false;
			}
			Dictionary before = _audio_effect_state(audio_server, index, effect_index);
			r_data["bus"] = bus_name;
			r_data["effect"] = effect_index;
			r_data["from"] = effect_index;
			r_data["to"] = to_index;
			r_data["before"] = before;
			if (p_dry_run) {
				r_data["would_apply"] = true;
				r_data["applied"] = false;
				return true;
			}
			if (to_index != effect_index) {
				const bool enabled = audio_server->is_bus_effect_enabled(index, effect_index);
				audio_server->remove_bus_effect(index, effect_index);
				audio_server->add_bus_effect(index, effect, to_index);
				audio_server->set_bus_effect_enabled(index, to_index, enabled);
			}
			r_data["state"] = _audio_effect_state(audio_server, index, to_index);
			r_data["effects"] = _audio_bus_state(audio_server, index)["effects"];
			r_data["applied"] = true;
			return true;
		}
		const String parameter = p_params.has("parameter") ? String(p_params["parameter"]).strip_edges() : String();
		const bool has_parameter = !parameter.is_empty();
		const bool has_value = p_params.has("value");
		const bool has_parameters = p_params.has("parameters");
		const bool has_enabled = p_params.has("enabled");
		if (has_parameters && (has_parameter || has_value)) {
			r_data["bus"] = bus_name;
			r_data["effect"] = effect_index;
			r_code = "invalid_params";
			r_message = "runtime.audio parameters cannot be combined with parameter or value";
			return false;
		}
		if (has_parameters && p_params["parameters"].get_type() != Variant::DICTIONARY) {
			r_data["bus"] = bus_name;
			r_data["effect"] = effect_index;
			r_data["param"] = "parameters";
			r_data["expected"] = "object";
			r_code = "invalid_params";
			r_message = "runtime.audio parameters must be an object";
			return false;
		}
		if (has_value && !has_parameter) {
			r_data["bus"] = bus_name;
			r_data["effect"] = effect_index;
			r_code = "invalid_params";
			r_message = "runtime.audio value needs parameter";
			return false;
		}
		Dictionary before = _audio_effect_state(audio_server, index, effect_index);
		r_data["bus"] = bus_name;
		r_data["effect"] = effect_index;
		r_data["before"] = before;
		if (!has_parameter && !has_parameters && !has_enabled) {
			r_data["state"] = before;
			r_data["applied"] = false;
			return true;
		}
		if (has_parameters) {
			const Dictionary batch = p_params["parameters"];
			if (batch.is_empty()) {
				r_data["bus"] = bus_name;
				r_data["effect"] = effect_index;
				r_code = "invalid_params";
				r_message = "runtime.audio parameters must not be empty";
				return false;
			}
			Dictionary after = before.duplicate(true);
			for (const KeyValue<Variant, Variant> &kv : batch) {
				if (kv.key.get_type() != Variant::STRING && kv.key.get_type() != Variant::STRING_NAME) {
					r_data["bus"] = bus_name;
					r_data["effect"] = effect_index;
					r_code = "invalid_params";
					r_message = "effect parameter names must be strings";
					return false;
				}
				const String name = String(kv.key);
				PropertyInfo info;
				if (!_find_audio_effect_parameter(effect, name, info)) {
					r_data["bus"] = bus_name;
					r_data["effect"] = effect_index;
					r_data["parameter"] = name;
					r_data["available"] = _audio_effect_parameters(effect);
					r_code = "invalid_params";
					r_message = "audio effect parameter does not exist";
					return false;
				}
				Variant coerced;
				String coercion_error;
				if (!_coerce_audio_effect_value(info, kv.value, coerced, coercion_error)) {
					r_data["bus"] = bus_name;
					r_data["effect"] = effect_index;
					r_data["parameter"] = name;
					r_data["expected_type"] = Variant::get_type_name(info.type);
					r_code = "invalid_params";
					r_message = coercion_error;
					return false;
				}
				Array parameters = after["parameters"];
				for (int i = 0; i < parameters.size(); i++) {
					Dictionary item = parameters[i];
					if (String(item.get("name", "")) == name) {
						item["value"] = _audio_value_preview(coerced);
						parameters[i] = item;
					}
				}
				after["parameters"] = parameters;
			}
			if (has_enabled) {
				after["enabled"] = bool(p_params["enabled"]);
			}
			r_data["after"] = after;
			if (p_dry_run) {
				r_data["state"] = before;
				r_data["would_apply"] = true;
				r_data["applied"] = false;
				return true;
			}
			String apply_error;
			if (!_apply_audio_effect_parameters(effect, batch, apply_error)) {
				r_data["bus"] = bus_name;
				r_data["effect"] = effect_index;
				r_code = "invalid_params";
				r_message = apply_error;
				return false;
			}
			if (has_enabled) {
				audio_server->set_bus_effect_enabled(index, effect_index, bool(p_params["enabled"]));
			}
			r_data["state"] = _audio_effect_state(audio_server, index, effect_index);
			r_data["applied"] = true;
			return true;
		}
		PropertyInfo parameter_info;
		Variant coerced_value;
		if (has_parameter) {
			if (!_find_audio_effect_parameter(effect, parameter, parameter_info)) {
				Array available;
				const Array parameters = _audio_effect_parameters(effect);
				for (int i = 0; i < parameters.size(); i++) {
					Dictionary item = parameters[i];
					available.push_back(item.get("name", ""));
				}
				r_data["parameter"] = parameter;
				r_data["available"] = available;
				r_code = "invalid_params";
				r_message = "audio effect parameter does not exist";
				return false;
			}
			if (has_value) {
				String coercion_error;
				if (!_coerce_audio_effect_value(parameter_info, p_params["value"], coerced_value, coercion_error)) {
					r_data["parameter"] = parameter;
					r_data["value"] = String(p_params["value"]);
					r_data["expected_type"] = Variant::get_type_name(parameter_info.type);
					r_code = "invalid_params";
					r_message = coercion_error;
					return false;
				}
			} else if (!has_enabled) {
				r_data["parameter"] = parameter;
				r_data["type"] = Variant::get_type_name(parameter_info.type);
				r_data["hint"] = int(parameter_info.hint);
				r_data["hint_string"] = parameter_info.hint_string;
				r_data["value"] = _audio_value_preview(effect->get(parameter_info.name));
				r_data["applied"] = false;
				return true;
			}
		}
		Dictionary after = before.duplicate(true);
		if (has_enabled) {
			after["enabled"] = bool(p_params["enabled"]);
		}
		if (has_parameter && has_value) {
			Array parameters = after["parameters"];
			for (int i = 0; i < parameters.size(); i++) {
				Dictionary item = parameters[i];
				if (String(item.get("name", "")) == parameter) {
					item["value"] = _audio_value_preview(coerced_value);
					parameters[i] = item;
				}
			}
			after["parameters"] = parameters;
		}
		r_data["after"] = after;
		if (p_dry_run) {
			r_data["state"] = before;
			r_data["would_apply"] = true;
			r_data["applied"] = false;
			return true;
		}
		if (has_enabled) {
			audio_server->set_bus_effect_enabled(index, effect_index, bool(p_params["enabled"]));
		}
		if (has_parameter && has_value) {
			effect->set(parameter_info.name, coerced_value);
		}
		r_data["state"] = _audio_effect_state(audio_server, index, effect_index);
		r_data["after"] = r_data["state"];
		r_data["applied"] = true;
		return true;
	}
	if (action != "play" && action != "stop") {
		r_data["action"] = action;
		r_data["allowed"] = Array{ "state", "bus", "effect", "play", "stop" };
		r_code = "invalid_params";
		r_message = "runtime.audio has an unknown action";
		return false;
	}
	const String player_path = p_params.has("player") ? String(p_params["player"]).strip_edges() : String();
	Node *node = _resolve_rpc_node(player_path, r_data, r_code, r_message);
	if (node == nullptr) {
		return false;
	}
	Dictionary before;
	if (!_audio_player_state(node, before)) {
		r_data["player"] = player_path;
		r_data["expected"] = "AudioStreamPlayer, AudioStreamPlayer2D or AudioStreamPlayer3D";
		r_code = "invalid_params";
		r_message = "node is not an audio player";
		return false;
	}
	r_data["player"] = player_path;
	r_data["before"] = before;
	if (action == "stop") {
		if (p_dry_run) {
			r_data["would_stop"] = true;
			r_data["applied"] = false;
			return true;
		}
		if (AudioStreamPlayer *player = Object::cast_to<AudioStreamPlayer>(node)) {
			player->stop();
		} else if (AudioStreamPlayer2D *player_2d = Object::cast_to<AudioStreamPlayer2D>(node)) {
			player_2d->stop();
		} else if (AudioStreamPlayer3D *player_3d = Object::cast_to<AudioStreamPlayer3D>(node)) {
			player_3d->stop();
		}
		Dictionary after;
		_audio_player_state(node, after);
		r_data["after"] = after;
		r_data["applied"] = true;
		return true;
	}

	const String stream_path = p_params.has("stream") ? String(p_params["stream"]).strip_edges() : String();
	Ref<AudioStream> stream;
	if (!stream_path.is_empty()) {
		if (!stream_path.begins_with("res://")) {
			r_data["stream"] = stream_path;
			r_data["expected"] = "res:// audio stream";
			r_code = "invalid_params";
			r_message = "runtime.audio stream must be a res:// path";
			return false;
		}
		if (!ResourceLoader::exists(stream_path)) {
			r_data["stream"] = stream_path;
			r_code = "not_found";
			r_message = "audio stream does not exist";
			return false;
		}
		Ref<Resource> loaded = ResourceLoader::load(stream_path, "AudioStream", ResourceLoader::CACHE_MODE_IGNORE);
		stream = Ref<AudioStream>(Object::cast_to<AudioStream>(loaded.ptr()));
		if (stream.is_null()) {
			r_data["stream"] = stream_path;
			r_code = "precondition_failed";
			r_message = "resource is not an AudioStream";
			return false;
		}
	}
	const String player_bus = p_params.has("player_bus") ? String(p_params["player_bus"]).strip_edges() : String();
	if (!player_bus.is_empty() && _find_audio_bus(audio_server, player_bus) < 0) {
		r_data["player_bus"] = player_bus;
		r_code = "not_found";
		r_message = "player audio bus does not exist";
		return false;
	}
	const double from_position = p_params.has("from_position") ? double(p_params["from_position"]) : 0.0;
	r_data["stream"] = stream.is_valid() ? stream_path : String();
	r_data["player_bus"] = player_bus;
	r_data["from_position"] = from_position;
	if (p_dry_run) {
		r_data["would_play"] = true;
		r_data["applied"] = false;
		return true;
	}
	if (stream.is_valid()) {
		if (AudioStreamPlayer *player = Object::cast_to<AudioStreamPlayer>(node)) {
			player->set_stream(stream);
		} else if (AudioStreamPlayer2D *player_2d = Object::cast_to<AudioStreamPlayer2D>(node)) {
			player_2d->set_stream(stream);
		} else if (AudioStreamPlayer3D *player_3d = Object::cast_to<AudioStreamPlayer3D>(node)) {
			player_3d->set_stream(stream);
		}
	}
	if (!player_bus.is_empty()) {
		if (AudioStreamPlayer *player = Object::cast_to<AudioStreamPlayer>(node)) {
			player->set_bus(StringName(player_bus));
		} else if (AudioStreamPlayer2D *player_2d = Object::cast_to<AudioStreamPlayer2D>(node)) {
			player_2d->set_bus(StringName(player_bus));
		} else if (AudioStreamPlayer3D *player_3d = Object::cast_to<AudioStreamPlayer3D>(node)) {
			player_3d->set_bus(StringName(player_bus));
		}
	}
	Dictionary current;
	_audio_player_state(node, current);
	if (!bool(current.get("has_stream", false))) {
		r_code = "precondition_failed";
		r_message = "audio player has no stream; pass stream or assign one first";
		return false;
	}
	if (AudioStreamPlayer *player = Object::cast_to<AudioStreamPlayer>(node)) {
		player->play(from_position);
	} else if (AudioStreamPlayer2D *player_2d = Object::cast_to<AudioStreamPlayer2D>(node)) {
		player_2d->play(from_position);
	} else if (AudioStreamPlayer3D *player_3d = Object::cast_to<AudioStreamPlayer3D>(node)) {
		player_3d->play(from_position);
	}
	Dictionary after;
	_audio_player_state(node, after);
	r_data["after"] = after;
	r_data["playing"] = bool(after.get("playing", false));
	r_data["applied"] = true;
	return true;
}

bool GameEndpoint::_handle_animation_tree(const Dictionary &p_params, bool p_dry_run, Dictionary &r_data, String &r_code, String &r_message) {
	const String action = p_params.has("action") ? String(p_params["action"]).strip_edges().to_lower() : String("tree_state");
	if (action == "tree_state") {
		Array trees;
		int scanned = 0;
		SceneTree *tree = SceneTree::get_singleton();
		_collect_animation_trees(tree != nullptr ? tree->get_root() : nullptr, trees, scanned);
		r_data["trees"] = trees;
		r_data["tree_count"] = trees.size();
		r_data["scanned_nodes"] = scanned;
		return true;
	}
	if (action != "tree_set" && action != "tree_start" && action != "tree_travel" && action != "tree_next" && action != "tree_stop") {
		r_data["action"] = action;
		r_data["allowed"] = Array{ "tree_state", "tree_set", "tree_start", "tree_travel", "tree_next", "tree_stop" };
		r_code = "invalid_params";
		r_message = "runtime.animation has an unknown tree action";
		return false;
	}
	const String tree_path = p_params.has("tree") ? String(p_params["tree"]).strip_edges() : String();
	Node *node = _resolve_rpc_node(tree_path, r_data, r_code, r_message);
	if (node == nullptr) {
		return false;
	}
	AnimationTree *tree = Object::cast_to<AnimationTree>(node);
	if (tree == nullptr) {
		r_data["tree"] = tree_path;
		r_data["expected"] = "AnimationTree";
		r_code = "invalid_params";
		r_message = "node is not an AnimationTree";
		return false;
	}
	Dictionary before;
	_animation_tree_state(node, before);
	r_data["tree"] = tree_path;
	r_data["before"] = before;

	if (action == "tree_set") {
		const bool has_active = p_params.has("active");
		const bool has_parameters = p_params.has("parameters");
		if (!has_active && !has_parameters) {
			r_code = "precondition_failed";
			r_message = "tree_set needs active or parameters";
			return false;
		}
		Dictionary requested;
		if (has_parameters) {
			if (p_params["parameters"].get_type() != Variant::DICTIONARY || Dictionary(p_params["parameters"]).is_empty()) {
				r_code = "invalid_params";
				r_message = "parameters must be a non-empty object";
				return false;
			}
			requested = p_params["parameters"];
		}
		Vector<String> names;
		Vector<Variant> old_values;
		Vector<Variant> new_values;
		bool changed = false;
		for (const KeyValue<Variant, Variant> &kv : requested) {
			if (kv.key.get_type() != Variant::STRING) {
				r_code = "invalid_params";
				r_message = "parameter names must be strings";
				return false;
			}
			const String requested_name = String(kv.key);
			String full_name;
			PropertyInfo info;
			if (!_find_tree_parameter(tree, requested_name, full_name, info)) {
				r_data["parameter"] = requested_name;
				r_data["available"] = _tree_parameter_names(tree);
				r_code = "not_found";
				r_message = "unknown or read-only AnimationTree parameter";
				return false;
			}
			Variant converted;
			String expected;
			String got;
			String coerce_code;
			if (!resource_value::coerce(kv.value, info, host->get_resource_store(), run_id, converted, expected, got, coerce_code)) {
				r_data["parameter"] = full_name;
				r_data["expected"] = expected;
				r_data["got"] = got;
				r_code = coerce_code.is_empty() ? String("invalid_params") : coerce_code;
				r_message = "AnimationTree parameter value is invalid";
				return false;
			}
			const Variant current = tree->get(full_name);
			if (!_tree_value_equal(current, converted)) {
				changed = true;
			}
			names.push_back(full_name);
			old_values.push_back(current);
			new_values.push_back(converted);
		}
		const bool active_before = tree->is_active();
		const bool active = has_active ? bool(p_params["active"]) : active_before;
		if (has_active && active != active_before) {
			changed = true;
		}
		if (p_dry_run) {
			r_data["would_set"] = true;
			r_data["changed"] = changed;
			r_data["active"] = active;
			r_data["applied"] = false;
			return true;
		}
		for (int i = 0; i < names.size(); i++) {
			tree->set(names[i], new_values[i]);
			const Variant current = tree->get(names[i]);
			if (!_tree_value_equal(current, new_values[i])) {
				for (int j = 0; j < i; j++) {
					tree->set(names[j], old_values[j]);
				}
				r_data["parameter"] = names[i];
				r_data["rolled_back"] = true;
				r_code = "internal";
				r_message = "AnimationTree parameter could not be applied";
				return false;
			}
		}
		if (has_active) {
			tree->set_active(active);
			if (tree->is_active() != active) {
				for (int i = 0; i < names.size(); i++) {
					tree->set(names[i], old_values[i]);
				}
				tree->set_active(active_before);
				r_data["rolled_back"] = true;
				r_code = "internal";
				r_message = "AnimationTree active state could not be applied";
				return false;
			}
		}
		Dictionary after;
		_animation_tree_state(node, after);
		r_data["after"] = after;
		r_data["changed"] = changed;
		r_data["applied"] = true;
		return true;
	}

	Ref<AnimationNodeStateMachine> state_machine;
	const Ref<AnimationRootNode> root = tree->get_root_animation_node();
	if (root.is_valid()) {
		state_machine = Ref<AnimationNodeStateMachine>(Object::cast_to<AnimationNodeStateMachine>(root.ptr()));
	}
	if (state_machine.is_null()) {
		r_code = "precondition_failed";
		r_message = "AnimationTree root is not an AnimationNodeStateMachine";
		return false;
	}
	const Ref<AnimationNodeStateMachinePlayback> playback = tree->get("parameters/playback");
	if (playback.is_null()) {
		r_code = "precondition_failed";
		r_message = "AnimationTree state machine playback is unavailable";
		return false;
	}
	if (!tree->is_active()) {
		r_data["parameter"] = "active";
		r_data["fix"] = "call runtime.animation with action=tree_set and active=true first";
		r_code = "precondition_failed";
		r_message = "AnimationTree must be active for state machine control";
		return false;
	}

	const String current_before = String(playback->get_current_node());
	StringName requested_state;
	bool reset = true;
	bool reset_on_teleport = true;
	if (action == "tree_start" || action == "tree_travel") {
		const String state = p_params.has("state") ? String(p_params["state"]).strip_edges() : String();
		if (state.is_empty()) {
			r_code = "precondition_failed";
			r_message = "runtime.animation action=" + action + " needs state";
			return false;
		}
		requested_state = StringName(state);
		if (!state_machine->has_node(requested_state)) {
			r_data["state"] = state;
			Array available;
			const LocalVector<StringName> names = state_machine->get_node_list();
			for (const StringName &name : names) {
				available.push_back(String(name));
			}
			r_data["available"] = available;
			r_code = "not_found";
			r_message = "state was not found in the AnimationTree state machine";
			return false;
		}
		if (action == "tree_start" && p_params.has("reset")) {
			reset = bool(p_params["reset"]);
		}
		if (action == "tree_travel" && p_params.has("reset_on_teleport")) {
			reset_on_teleport = bool(p_params["reset_on_teleport"]);
		}
	}

	if (p_dry_run) {
		r_data["current_before"] = current_before;
		r_data["applied"] = false;
		if (action == "tree_start") {
			r_data["state"] = String(requested_state);
			r_data["reset"] = reset;
			r_data["would_start"] = true;
		} else if (action == "tree_travel") {
			r_data["state"] = String(requested_state);
			r_data["reset_on_teleport"] = reset_on_teleport;
			r_data["would_travel"] = true;
		} else if (action == "tree_next") {
			r_data["would_next"] = true;
		} else {
			r_data["would_stop"] = true;
		}
		return true;
	}

	if (action == "tree_start") {
		playback->start(requested_state, reset);
	} else if (action == "tree_travel") {
		playback->travel(requested_state, reset_on_teleport);
	} else if (action == "tree_next") {
		playback->next();
	} else {
		playback->stop();
	}
	tree->advance(0.0);

	Dictionary after;
	_animation_tree_state(node, after);
	r_data["after"] = after;
	r_data["current_before"] = current_before;
	r_data["applied"] = true;
	if (action == "tree_start") {
		r_data["state"] = String(requested_state);
		r_data["reset"] = reset;
		r_data["started"] = true;
	} else if (action == "tree_travel") {
		r_data["state"] = String(requested_state);
		r_data["reset_on_teleport"] = reset_on_teleport;
		r_data["traveled"] = true;
	} else if (action == "tree_next") {
		r_data["stepped"] = true;
	} else {
		r_data["stopped"] = true;
	}
	return true;
}

bool GameEndpoint::_handle_animation(const Dictionary &p_params, bool p_dry_run, Dictionary &r_data, String &r_code, String &r_message) {
	const String action = p_params.has("action") ? String(p_params["action"]).strip_edges().to_lower() : String("state");
	if (action == "tree_state" || action.begins_with("tree_")) {
		return _handle_animation_tree(p_params, p_dry_run, r_data, r_code, r_message);
	}
	if (action == "state") {
		Array players;
		int scanned = 0;
		SceneTree *tree = SceneTree::get_singleton();
		_collect_animation_players(tree != nullptr ? tree->get_root() : nullptr, players, scanned);
		r_data["players"] = players;
		r_data["player_count"] = players.size();
		r_data["scanned_nodes"] = scanned;
		return true;
	}
	if (action != "play" && action != "seek" && action != "stop" && action != "queue") {
		r_data["action"] = action;
		r_data["allowed"] = Array{ "state", "play", "seek", "stop", "queue" };
		r_code = "invalid_params";
		r_message = "runtime.animation has an unknown action";
		return false;
	}
	const String player_path = p_params.has("player") ? String(p_params["player"]).strip_edges() : String();
	Node *node = _resolve_rpc_node(player_path, r_data, r_code, r_message);
	if (node == nullptr) {
		return false;
	}
	AnimationPlayer *player = Object::cast_to<AnimationPlayer>(node);
	if (player == nullptr) {
		r_data["player"] = player_path;
		r_data["expected"] = "AnimationPlayer";
		r_code = "invalid_params";
		r_message = "node is not an AnimationPlayer";
		return false;
	}
	Dictionary before;
	_animation_player_state(node, before);
	r_data["player"] = player_path;
	r_data["before"] = before;
	const String animation = p_params.has("animation") ? String(p_params["animation"]).strip_edges() : String();
	if ((action == "play" || action == "queue") && animation.is_empty()) {
		r_code = "precondition_failed";
		r_message = "runtime.animation action=" + action + " needs animation";
		return false;
	}
	if ((action == "play" || action == "queue") && !player->has_animation(StringName(animation))) {
		r_data["animation"] = animation;
		r_data["available"] = before.get("animations", Array());
		r_code = "not_found";
		r_message = "animation does not exist";
		return false;
	}
	if (p_dry_run) {
		r_data[String("would_") + action] = true;
		r_data["applied"] = false;
		return true;
	}
	if (action == "play") {
		const double blend = p_params.has("blend") ? double(p_params["blend"]) : 0.0;
		const double speed = p_params.has("speed") ? double(p_params["speed"]) : 1.0;
		const bool from_end = p_params.has("from_end") ? bool(p_params["from_end"]) : false;
		player->play(StringName(animation), blend, speed, from_end);
	} else if (action == "seek") {
		const double position = p_params.has("position") ? double(p_params["position"]) : 0.0;
		player->seek(position, true);
	} else if (action == "stop") {
		player->stop(p_params.has("keep_state") ? bool(p_params["keep_state"]) : false);
	} else if (action == "queue") {
		player->queue(StringName(animation));
	}
	Dictionary after;
	_animation_player_state(node, after);
	r_data["after"] = after;
	r_data["applied"] = true;
	return true;
}

bool GameEndpoint::_handle_multiplayer(const Dictionary &p_params, Dictionary &r_data, String &r_code, String &r_message) {
	SceneTree *tree = SceneTree::get_singleton();
	Ref<MultiplayerAPI> api;
	if (tree != nullptr) {
		api = tree->get_multiplayer();
	}
	if (api.is_null()) {
		r_code = "runtime_unavailable";
		r_message = "multiplayer API is not available";
		return false;
	}
	const String action = p_params.has("action") ? String(p_params["action"]).strip_edges().to_lower() : String("state");
	const String transport = p_params.has("transport") ? String(p_params["transport"]).strip_edges().to_lower() : String("enet");
	if (transport != "enet" && transport != "websocket") {
		r_code = "invalid_params";
		r_message = "transport must be enet or websocket";
		return false;
	}

	auto fill_state = [&]() {
		Ref<MultiplayerPeer> peer = api->get_multiplayer_peer();
		const bool active_peer = peer.is_valid() && peer->get_class() != "OfflineMultiplayerPeer";
		r_data["has_peer"] = active_peer;
		r_data["unique_id"] = api->get_unique_id();
		r_data["is_server"] = api->is_server();
		Array peers;
		const Vector<int> ids = api->get_peer_ids();
		for (int i = 0; i < ids.size(); i++) {
			peers.push_back(ids[i]);
		}
		r_data["peers"] = peers;
		r_data["peer_count"] = peers.size();
		if (active_peer) {
			r_data["peer_class"] = peer->get_class();
			r_data["transport"] = peer->get_class().contains("WebSocket") ? "websocket" : "enet";
			r_data["connection_status"] = int(peer->get_connection_status());
			r_data["connected"] = peer->get_connection_status() == MultiplayerPeer::CONNECTION_CONNECTED;
			r_data["server_relay"] = peer->is_server_relay_supported();
		} else {
			r_data["peer_class"] = "";
			r_data["transport"] = "";
			r_data["connection_status"] = int(MultiplayerPeer::CONNECTION_DISCONNECTED);
			r_data["connected"] = false;
			r_data["server_relay"] = false;
		}
	};

	if (action == "state") {
		fill_state();
		return true;
	}
	if (action == "host") {
		const Ref<MultiplayerPeer> existing = api->get_multiplayer_peer();
		if (existing.is_valid() && existing->get_class() != "OfflineMultiplayerPeer") {
			r_code = "precondition_failed";
			r_message = "multiplayer peer already exists; close it first";
			return false;
		}
		const int port = CLAMP(int(p_params.get("port", 9000)), 1024, 65535);
		const int max_clients = CLAMP(int(p_params.get("max_clients", 8)), 1, 64);
		const char *peer_class = transport == "websocket" ? "WebSocketMultiplayerPeer" : "ENetMultiplayerPeer";
		Object *raw = ClassDB::instantiate(peer_class);
		MultiplayerPeer *casted = Object::cast_to<MultiplayerPeer>(raw);
		if (casted == nullptr) {
			if (raw != nullptr) {
				memdelete(raw);
			}
			r_code = "unsupported";
			r_message = String(peer_class) + " is not available in this build";
			return false;
		}
		Ref<MultiplayerPeer> new_peer(casted);
		Error err = OK;
		if (transport == "websocket") {
			const String bind_address = String(p_params.get("bind_address", "*")).strip_edges();
			err = Error(int(new_peer->call("create_server", port, bind_address)));
		} else {
			err = Error(int(new_peer->call("create_server", port, max_clients)));
		}
		if (err != OK) {
			r_code = "network_failed";
			r_message = String("create_server failed: ") + error_names[err];
			return false;
		}
		api->set_multiplayer_peer(new_peer);
		fill_state();
		r_data["transport"] = transport;
		r_data["host_port"] = port;
		r_data["max_clients"] = transport == "websocket" ? 0 : max_clients;
		r_data["error"] = 0;
		return true;
	}
	if (action == "join") {
		const Ref<MultiplayerPeer> existing = api->get_multiplayer_peer();
		if (existing.is_valid() && existing->get_class() != "OfflineMultiplayerPeer") {
			r_code = "precondition_failed";
			r_message = "multiplayer peer already exists; close it first";
			return false;
		}
		const String address = String(p_params.get("address", "127.0.0.1")).strip_edges();
		if (address.is_empty()) {
			r_code = "precondition_failed";
			r_message = "address is required";
			return false;
		}
		const int port = CLAMP(int(p_params.get("port", 9000)), 1024, 65535);
		String url = p_params.has("url") ? String(p_params["url"]).strip_edges() : String();
		if (transport == "websocket") {
			if (url.is_empty()) {
				url = "ws://" + address + ":" + String::num_int64(port);
			}
			if (!url.begins_with("ws://") && !url.begins_with("wss://")) {
				r_code = "invalid_params";
				r_message = "websocket url must start with ws:// or wss://";
				return false;
			}
		}
		const char *peer_class = transport == "websocket" ? "WebSocketMultiplayerPeer" : "ENetMultiplayerPeer";
		Object *raw = ClassDB::instantiate(peer_class);
		MultiplayerPeer *casted = Object::cast_to<MultiplayerPeer>(raw);
		if (casted == nullptr) {
			if (raw != nullptr) {
				memdelete(raw);
			}
			r_code = "unsupported";
			r_message = String(peer_class) + " is not available in this build";
			return false;
		}
		Ref<MultiplayerPeer> new_peer(casted);
		Error err = OK;
		if (transport == "websocket") {
			err = Error(int(new_peer->call("create_client", url)));
		} else {
			err = Error(int(new_peer->call("create_client", address, port)));
		}
		if (err != OK) {
			r_code = "network_failed";
			r_message = String("create_client failed: ") + error_names[err];
			return false;
		}
		api->set_multiplayer_peer(new_peer);
		fill_state();
		r_data["transport"] = transport;
		r_data["address"] = address;
		r_data["port"] = port;
		if (transport == "websocket") {
			r_data["url"] = url;
		}
		r_data["error"] = 0;
		return true;
	}
	if (action == "close" || action == "disconnect") {
		Ref<MultiplayerPeer> current_peer = api->get_multiplayer_peer();
		if (current_peer.is_valid() && current_peer->get_class() != "OfflineMultiplayerPeer") {
			current_peer->close();
			api->set_multiplayer_peer(Ref<MultiplayerPeer>());
		}
		fill_state();
		r_data["closed"] = true;
		return true;
	}
	if (action == "upnp") {
		if (!ClassDB::class_exists("UPNP")) {
			r_code = "unsupported";
			r_message = "UPNP is not available in this build";
			return false;
		}
		const String upnp_action = p_params.has("upnp_action") ? String(p_params["upnp_action"]).strip_edges().to_lower() : String("status");
		if (upnp_action == "discover") {
			// Off-thread sweep: this returns immediately and the caller polls
			// discover_status. UPNP::discover cannot be bounded by a timeout, so a
			// synchronous call would freeze the game for however long the machine's
			// adapter set takes.
			if (upnp_discovery.is_valid() && upnp_discovery->state == 1) {
				r_data["discovering"] = true;
				r_data["already_running"] = true;
				return true;
			}
			Ref<UpnpDiscovery> discovery = memnew(UpnpDiscovery);
			discovery->reference();
			upnp_discovery = discovery;
			WorkerThreadPool *pool = WorkerThreadPool::get_singleton();
			if (pool != nullptr) {
				upnp_task_id = int64_t(pool->add_task(
						callable_mp(discovery.ptr(), &UpnpDiscovery::run), false, "agent upnp discover"));
			}
			if (upnp_task_id <= 0) {
				upnp_discovery->unreference();
				upnp_discovery.unref();
				r_code = "internal";
				r_message = "UPNP discovery task could not be queued";
				return false;
			}
			r_data["discovering"] = true;
			r_data["blocking"] = false;
			r_data["timeout_ms"] = 1000;
			return true;
		}
		if (upnp_action == "discover_status") {
			if (upnp_discovery.is_null()) {
				r_data["discovering"] = false;
				r_data["discover_state"] = "idle";
				r_data["discover_result"] = -1;
				r_data["device_count"] = upnp_instance.is_valid() ? int(upnp_instance->call("get_device_count")) : 0;
				return true;
			}
			int state = 0;
			int result = -1;
			int count = 0;
			bool task_started = false;
			Ref<RefCounted> discovered;
			{
				MutexLock<Mutex> lock(upnp_discovery->mutex);
				state = upnp_discovery->state;
				task_started = upnp_discovery->started;
				result = upnp_discovery->discover_result;
				count = upnp_discovery->device_count;
				discovered = upnp_discovery->upnp;
			}
			r_data["discovering"] = state == 1;
			r_data["discover_state"] = state == 2 ? "done" : "running";
			r_data["task_started"] = task_started;
			r_data["discover_result"] = result;
			r_data["device_count"] = count;
			r_data["gateway_found"] = false;
			if (discovered.is_valid()) {
				if (upnp_instance != discovered) {
					upnp_instance = discovered;
				}
				const Variant gateway_value = discovered->call("get_gateway");
				Object *gateway = gateway_value.get_type() == Variant::OBJECT ? Object::cast_to<Object>(gateway_value) : nullptr;
				r_data["gateway_found"] = gateway != nullptr;
				if (gateway != nullptr) {
					r_data["gateway_control_url"] = gateway->get("igd_control_url");
					r_data["gateway_local_address"] = gateway->get("igd_our_addr");
					r_data["gateway_status"] = gateway->get("igd_status");
				}
			}
			return true;
		}
		_adopt_upnp_result();
		if (upnp_instance.is_null()) {
			Object *raw = ClassDB::instantiate("UPNP");
			RefCounted *ref_counted = Object::cast_to<RefCounted>(raw);
			if (ref_counted == nullptr) {
				if (raw != nullptr) {
					memdelete(raw);
				}
				r_code = "unsupported";
				r_message = "UPNP could not be instantiated";
				return false;
			}
			upnp_instance = Ref<RefCounted>(ref_counted);
		}
		Ref<RefCounted> upnp = upnp_instance;
		const int device_count = int(upnp->call("get_device_count"));
		r_data["discovered"] = device_count > 0;
		r_data["device_count"] = device_count;
		Object *gateway = nullptr;
		const Variant gateway_value = upnp->call("get_gateway");
		if (gateway_value.get_type() == Variant::OBJECT) {
			gateway = Object::cast_to<Object>(gateway_value);
		}
		r_data["gateway_found"] = gateway != nullptr;
		if (gateway != nullptr) {
			r_data["gateway_control_url"] = gateway->get("igd_control_url");
			r_data["gateway_local_address"] = gateway->get("igd_our_addr");
			r_data["gateway_status"] = gateway->get("igd_status");
		}
		if (upnp_action == "status" || upnp_action == "probe") {
			if (bool(p_params.get("query_external_address", false)) && gateway != nullptr) {
				r_data["external_address"] = String(upnp->call("query_external_address"));
			}
			return true;
		}
		if (gateway == nullptr) {
			r_code = "upnp_unavailable";
			r_message = "no gateway in the current table; run upnp_action=discover first and poll discover_status";
			r_data["hint"] = "discover runs off-thread; poll upnp_action=discover_status until discover_state=done";
			return false;
		}
		const int port = CLAMP(int(p_params.get("port", 9000)), 1, 65535);
		const String protocol = p_params.has("protocol") ? String(p_params["protocol"]).strip_edges().to_upper() : String("UDP");
		if (protocol != "UDP" && protocol != "TCP") {
			r_code = "invalid_params";
			r_message = "protocol must be UDP or TCP";
			return false;
		}
		if (upnp_action == "map") {
			const int internal_port = CLAMP(int(p_params.get("internal_port", port)), 1, 65535);
			const String description = p_params.has("description") ? String(p_params["description"]) : String("godot-agent");
			const int duration = CLAMP(int(p_params.get("duration", 0)), 0, 604800);
			const int mapping_result = int(upnp->call("add_port_mapping", port, internal_port, description, protocol, duration));
			r_data["upnp_action"] = "map";
			r_data["port"] = port;
			r_data["internal_port"] = internal_port;
			r_data["protocol"] = protocol;
			r_data["duration"] = duration;
			r_data["mapping_result"] = mapping_result;
			r_data["mapped"] = mapping_result == 0;
			if (mapping_result != 0) {
				r_code = "upnp_failed";
				r_message = vformat("add_port_mapping failed with UPNP result %d", mapping_result);
				return false;
			}
			if (bool(p_params.get("query_external_address", false))) {
				r_data["external_address"] = String(upnp->call("query_external_address"));
			}
			return true;
		}
		if (upnp_action == "unmap") {
			const int mapping_result = int(upnp->call("delete_port_mapping", port, protocol));
			r_data["upnp_action"] = "unmap";
			r_data["port"] = port;
			r_data["protocol"] = protocol;
			r_data["mapping_result"] = mapping_result;
			r_data["unmapped"] = mapping_result == 0;
			if (mapping_result != 0) {
				r_code = "upnp_failed";
				r_message = vformat("delete_port_mapping failed with UPNP result %d", mapping_result);
				return false;
			}
			return true;
		}
		r_code = "invalid_params";
		r_message = "upnp_action must be status, discover, discover_status, map or unmap";
		return false;
	}
	if (action == "rpc") {
		if (!api->has_multiplayer_peer()) {
			r_code = "precondition_failed";
			r_message = "no multiplayer peer is active";
			return false;
		}
		Dictionary detail;
		String node_error;
		Node *node = _resolve_rpc_node(String(p_params.get("node", "")), detail, r_code, node_error);
		if (node == nullptr) {
			r_data = detail;
			r_message = node_error;
			return false;
		}
		const String method = String(p_params.get("method", "")).strip_edges();
		if (method.is_empty()) {
			r_code = "precondition_failed";
			r_message = "method is required";
			return false;
		}
		const int target = int(p_params.get("target", 0));
		if (target < 0) {
			r_code = "invalid_params";
			r_message = "target must be 0 (broadcast), 1 (server) or a peer id";
			return false;
		}
		Array args;
		if (p_params.get("args", Variant()).get_type() == Variant::ARRAY) {
			args = p_params["args"];
		}
		if (args.size() > 16) {
			r_code = "invalid_params";
			r_message = "rpc supports at most 16 arguments";
			return false;
		}
		Vector<Variant> values;
		Vector<const Variant *> pointers;
		values.resize(args.size());
		pointers.resize(args.size());
		for (int i = 0; i < args.size(); i++) {
			values.write[i] = args[i];
			pointers.write[i] = &values[i];
		}
		const Error err = node->rpcp(target, StringName(method), pointers.size() > 0 ? (const Variant **)pointers.ptr() : nullptr, pointers.size());
		r_data["node"] = String(node->get_path());
		r_data["method"] = method;
		r_data["target"] = target;
		r_data["args"] = args;
		r_data["arg_count"] = args.size();
		if (err != OK) {
			r_code = err == ERR_UNCONFIGURED ? "rpc_unconfigured" : "rpc_failed";
			r_message = "rpc failed: " + String(error_names[err]);
			return false;
		}
		fill_state();
		return true;
	}
	r_code = "invalid_params";
	r_message = "action must be state, host, join, close or rpc";
	return false;
}

bool GameEndpoint::_handle_xr(const Dictionary &p_params, Dictionary &r_data, String &r_code, String &r_message) {
	XRServer *xr = XRServer::get_singleton();
	if (xr == nullptr) {
		r_code = "runtime_unavailable";
		r_message = "XRServer is not available";
		return false;
	}
	const String action = p_params.has("action") ? String(p_params["action"]).strip_edges().to_lower() : String("state");

	auto describe_interface = [](const Ref<XRInterface> &p_interface) {
		Dictionary item;
		if (p_interface.is_null()) {
			return item;
		}
		item["name"] = String(p_interface->get_name());
		item["initialized"] = p_interface->is_initialized();
		item["primary"] = p_interface->is_primary();
		item["capabilities"] = int64_t(p_interface->get_capabilities());
		return item;
	};
	auto fill_state = [&]() {
		Array interfaces;
		for (int i = 0; i < xr->get_interface_count(); i++) {
			interfaces.push_back(describe_interface(xr->get_interface(i)));
		}
		const Ref<XRInterface> primary = xr->get_primary_interface();
		r_data["interface_count"] = xr->get_interface_count();
		r_data["interfaces"] = interfaces;
		r_data["primary_interface"] = primary.is_valid() ? String(primary->get_name()) : String();
		r_data["initialized"] = primary.is_valid() && primary->is_initialized();
		r_data["world_scale"] = xr->get_world_scale();
		r_data["tracker_count"] = xr->get_trackers(XRServer::TRACKER_ANY).size();
	};
	auto pick_interface = [&](const String &p_name) -> Ref<XRInterface> {
		if (!p_name.is_empty()) {
			return xr->find_interface(p_name);
		}
		Ref<XRInterface> primary = xr->get_primary_interface();
		if (primary.is_valid()) {
			return primary;
		}
		return xr->get_interface_count() > 0 ? xr->get_interface(0) : Ref<XRInterface>();
	};

	if (action == "state") {
		fill_state();
		return true;
	}
	if (action == "initialize") {
		const Ref<XRInterface> interface = pick_interface(String(p_params.get("interface", "")).strip_edges());
		if (interface.is_null()) {
			r_code = "unsupported";
			r_message = "no XR interface is registered in this build";
			return false;
		}
		r_data["interface"] = String(interface->get_name());
		if (interface->is_initialized()) {
			fill_state();
			r_data["already_initialized"] = true;
			return true;
		}
		if (!interface->initialize()) {
			r_code = "xr_unavailable";
			r_message = "XR interface failed to initialize (no headset/runtime?)";
			return false;
		}
		fill_state();
		r_data["already_initialized"] = false;
		return true;
	}
	if (action == "uninitialize") {
		const Ref<XRInterface> interface = pick_interface(String(p_params.get("interface", "")).strip_edges());
		if (interface.is_null()) {
			r_code = "unsupported";
			r_message = "no XR interface is registered in this build";
			return false;
		}
		r_data["interface"] = String(interface->get_name());
		if (interface->is_initialized()) {
			interface->uninitialize();
		}
		fill_state();
		return true;
	}
	if (action == "set_world_scale") {
		const double scale = CLAMP(double(p_params.get("world_scale", 1.0)), 0.01, 100.0);
		xr->set_world_scale(scale);
		fill_state();
		return true;
	}
	r_code = "invalid_params";
	r_message = "action must be state, initialize, uninitialize or set_world_scale";
	return false;
}

void GameEndpoint::_handle_request(const Dictionary &p_request) {
	Dictionary response;
	if (p_request.has("id")) {
		response["id"] = p_request["id"];
	}
	const String request_token = p_request.has("token") ? String(p_request["token"]) : String();
	if (request_token != token) {
		response["ok"] = false;
		response["code"] = "unauthorized";
		response["message"] = "runtime token mismatch";
		_send(response);
		return;
	}
	const String method = p_request.has("method") ? String(p_request["method"]) : String();
	const Dictionary params = p_request.get("params", Dictionary());
	if (method == "runtime.ready" || method == "runtime.state") {
		response["ok"] = true;
		response["data"] = _state();
	} else if (method == "runtime.stats") {
		response["ok"] = true;
		response["data"] = _stats();
	} else if (method == "runtime.multiplayer" || method == "runtime.xr") {
		Dictionary data;
		String code = "ok";
		String message;
		const bool handled = method == "runtime.multiplayer" ? _handle_multiplayer(params, data, code, message) : _handle_xr(params, data, code, message);
		if (handled) {
			response["ok"] = true;
			response["data"] = data;
		} else {
			response["ok"] = false;
			response["code"] = code;
			response["message"] = message;
			response["data"] = data;
		}
	} else if (method == "runtime.profile") {
		const int frames = CLAMP(int(params.get("frames", 60)), 1, int(PROFILE_HISTORY_LIMIT));
		response["ok"] = true;
		response["data"] = _profile(frames);
	} else if (method == "runtime.profile.script") {
		Dictionary data;
		String code = "ok";
		String message;
		if (_handle_script_profile(params, data, code, message)) {
			response["ok"] = true;
			response["data"] = data;
		} else {
			response["ok"] = false;
			response["code"] = code;
			response["message"] = message;
			response["data"] = data;
		}
	} else if (method == "runtime.logs") {
		Dictionary data;
		GameLog *log = GameLog::get_singleton();
		data["lines"] = log != nullptr ? log->tail() : Array();
		data["truncated"] = false;
		data["source"] = "endpoint";
		response["ok"] = true;
		response["data"] = data;
	} else if (method == "runtime.capture") {
		const Dictionary capture = _capture(params);
		if (capture.has("code")) {
			response["ok"] = false;
			response["code"] = capture["code"];
			response["message"] = capture.has("message") ? String(capture["message"]) : String();
			response["data"] = capture;
		} else {
			response["ok"] = true;
			response["data"] = capture;
		}
	} else if (method == "runtime.signal") {
		Dictionary data;
		String code = "ok";
		String message;
		if (_handle_signal(params, data, code, message)) {
			response["ok"] = true;
			response["data"] = data;
		} else {
			response["ok"] = false;
			response["code"] = code;
			response["message"] = message;
			response["data"] = data;
		}
	} else if (method == "runtime.pick") {
		Dictionary data;
		String code = "ok";
		String message;
		if (_handle_pick(params, data, code, message)) {
			response["ok"] = true;
			response["data"] = data;
		} else {
			response["ok"] = false;
			response["code"] = code;
			response["message"] = message;
			response["data"] = data;
		}
	} else if (method == "runtime.input") {
		const String kind = params.has("kind") ? String(params["kind"]).strip_edges().to_lower() : String("action");
		const bool pressed = params.has("pressed") ? bool(params["pressed"]) : true;
		const int hold_ms = CLAMP(params.has("hold_ms") ? int(params["hold_ms"]) : 0, 0, 10000);
		const bool mouse_kind = kind == "mouse_button" || kind == "mouse_wheel" || kind == "mouse_motion" || kind == "drag" || kind == "touch" || kind == "touch_drag";
		const bool viewport_kind = mouse_kind || kind == "key" || kind == "keys" || kind == "joypad_button" || kind == "joypad_motion";
		InputTarget input_target;
		bool input_target_ok = true;
		if (viewport_kind) {
			Dictionary viewport_data;
			String viewport_code;
			String viewport_message;
			if (!_resolve_input_target(params, "runtime.input", input_target, viewport_data, viewport_code, viewport_message)) {
				response["ok"] = false;
				response["code"] = viewport_code;
				response["message"] = viewport_message;
				response["data"] = viewport_data;
				input_target_ok = false;
			}
		} else if (params.has("viewport") && !String(params["viewport"]).strip_edges().is_empty()) {
			response["ok"] = false;
			response["code"] = "invalid_params";
			response["message"] = "viewport applies to mouse, key and joypad input; action is global";
			Dictionary viewport_data;
			viewport_data["viewport"] = String(params["viewport"]);
			response["data"] = viewport_data;
			input_target_ok = false;
		}
		Input *input = Input::get_singleton();
		if (!input_target_ok) {
			// The response is already shaped by the viewport validation above.
		} else if (input == nullptr) {
			response["ok"] = false;
			response["code"] = "unsupported";
			response["message"] = "Input singleton is unavailable";
		} else if (kind == "action") {
			const String action = params.has("action") ? String(params["action"]).strip_edges() : String();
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
				response["ok"] = false;
				response["code"] = "not_found";
				response["message"] = "input action is not defined in InputMap";
				Dictionary data;
				data["available"] = available;
				response["data"] = data;
			} else {
				const int strength_percent = params.has("strength_percent") ? CLAMP(int(params["strength_percent"]), 0, 100) : 100;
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
				response["ok"] = true;
				response["data"] = data;
			}
		} else if (kind == "key" || kind == "keys") {
			Vector<Key> keys;
			Array key_names;
			Array keys_param;
			if (params.has("keys") && params["keys"].get_type() == Variant::ARRAY) {
				keys_param = params["keys"];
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
				const String code = params.has("keycode") ? String(params["keycode"]).strip_edges() : String();
				const Key key = find_keycode(code);
				if (!code.is_empty() && key != Key::NONE) {
					keys.push_back(key);
					key_names.push_back(code);
				}
			}
			if (keys.is_empty()) {
				response["ok"] = false;
				response["code"] = "invalid_params";
				response["message"] = "key input needs a valid keycode or keys such as A, Space or Shift";
				Dictionary data;
				data["keycode"] = params.has("keycode") ? String(params["keycode"]) : String();
				data["keys"] = params.has("keys") ? Variant(params["keys"]) : Variant(Array());
				response["data"] = data;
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
				response["ok"] = true;
				response["data"] = data;
			}
		} else if (kind == "joypad_button") {
			const String button_text = params.has("joy_button") ? String(params["joy_button"]).strip_edges().to_lower() : String("a");
			JoyButton joy_button = JoyButton::INVALID;
			if (!_joy_button_from_string(button_text, joy_button)) {
				response["ok"] = false;
				response["code"] = "invalid_params";
				response["message"] = "joypad_button must be a known button such as a, b, start or dpad_up";
				Dictionary data;
				data["joy_button"] = button_text;
				response["data"] = data;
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
				response["ok"] = true;
				response["data"] = data;
			}
		} else if (kind == "joypad_motion") {
			const String axis_text = params.has("joy_axis") ? String(params["joy_axis"]).strip_edges().to_lower() : String("left_x");
			JoyAxis axis = JoyAxis::INVALID;
			if (!_joy_axis_from_string(axis_text, axis)) {
				response["ok"] = false;
				response["code"] = "invalid_params";
				response["message"] = "joypad_motion must be a known axis such as left_x, right_y or trigger_left";
				Dictionary data;
				data["joy_axis"] = axis_text;
				response["data"] = data;
			} else {
				const double value = CLAMP(params.has("axis_value") ? double(params["axis_value"]) : 0.0, -1.0, 1.0);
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
				response["ok"] = true;
				response["data"] = data;
			}
		} else if (kind == "mouse_button" || kind == "mouse_wheel") {
			bool valid = true;
			MouseButton button = MouseButton::LEFT;
			if (kind == "mouse_wheel") {
				button = pressed ? MouseButton::WHEEL_UP : MouseButton::WHEEL_DOWN;
			} else {
				const String button_text = params.has("button") ? String(params["button"]) : String("left");
				if (!_mouse_button_from_string(button_text, button)) {
					valid = false;
					response["ok"] = false;
					response["code"] = "invalid_params";
					response["message"] = "mouse button must be left, right, middle, wheel_up or wheel_down";
					Dictionary data;
					data["button"] = button_text;
					response["data"] = data;
				}
			}
			if (valid) {
				Viewport *viewport = input_target.viewport;
				Vector2 coordinate_position = input_target.coordinate_size * 0.5f;
				if (params.has("position") && params["position"].get_type() == Variant::ARRAY) {
					const Array values = params["position"];
					if (!_read_position(values, input_target.coordinate_size, coordinate_position)) {
						valid = false;
						response["ok"] = false;
						response["code"] = "invalid_params";
						response["message"] = "position must be a normalized [x, y] array";
					}
				}
				Vector2 position;
				String map_message;
				if (valid && !_map_input_position(input_target, coordinate_position, position, map_message)) {
					valid = false;
					response["ok"] = false;
					response["code"] = "invalid_params";
					response["message"] = map_message;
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
					event->set_factor(float(params.has("factor") ? double(params["factor"]) : 1.0));
					event->set_button_mask(state.mask);
					_send_input_event(viewport, event);
					state.last_position = position;
					Dictionary data = _state();
					data["kind"] = kind;
					data["button"] = int(button);
					data["position"] = Array{ position.x, position.y };
					_fill_input_target(data, input_target);
					response["ok"] = true;
					response["data"] = data;
				}
			}
		} else if (kind == "mouse_motion") {
			Viewport *viewport = input_target.viewport;
			PointerState &state = _pointer_state(viewport);
			bool valid = true;
			Vector2 position = state.last_position;
			if (params.has("position") && params["position"].get_type() == Variant::ARRAY) {
				const Array values = params["position"];
				Vector2 coordinate_position;
				if (!_read_position(values, input_target.coordinate_size, coordinate_position)) {
					valid = false;
					response["ok"] = false;
					response["code"] = "invalid_params";
					response["message"] = "position must be a normalized [x, y] array";
				} else {
					String map_message;
					if (!_map_input_position(input_target, coordinate_position, position, map_message)) {
						valid = false;
						response["ok"] = false;
						response["code"] = "invalid_params";
						response["message"] = map_message;
					}
				}
			}
			if (valid) {
				Vector2 relative = position - state.last_position;
				if (params.has("relative") && params["relative"].get_type() == Variant::ARRAY) {
					const Array values = params["relative"];
					if (!_read_relative(values, relative)) {
						valid = false;
						response["ok"] = false;
						response["code"] = "invalid_params";
						response["message"] = "relative must be an [x, y] array";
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
					response["ok"] = true;
					response["data"] = data;
				}
			}
		} else if (kind == "drag") {
			Viewport *viewport = input_target.viewport;
			PointerState &state = _pointer_state(viewport);
			const String button_text = params.has("button") ? String(params["button"]).strip_edges().to_lower() : String("left");
			MouseButton button = MouseButton::LEFT;
			bool valid = _mouse_button_from_string(button_text, button);
			if (valid && (button == MouseButton::WHEEL_UP || button == MouseButton::WHEEL_DOWN)) {
				valid = false;
			}
			Vector2 from;
			Vector2 to;
			Vector<Vector2> path_points;
			bool use_path = false;
			if (valid && params.has("path") && params["path"].get_type() == Variant::ARRAY &&
					Array(params["path"]).size() > 0) {
				if (params["path"].get_type() != Variant::ARRAY) {
					valid = false;
				} else {
					const Array values = params["path"];
					if (values.size() < 2) {
						valid = false;
					} else {
						use_path = true;
						for (int i = 0; i < values.size(); i++) {
							Vector2 coordinate_point;
							if (!_read_position(values[i], input_target.coordinate_size, coordinate_point)) {
								valid = false;
								break;
							}
							Vector2 point;
							String map_message;
							if (!_map_input_position(input_target, coordinate_point, point, map_message)) {
								valid = false;
								response["ok"] = false;
								response["code"] = "invalid_params";
								response["message"] = map_message;
								break;
							}
							path_points.push_back(point);
						}
						if (valid && path_points.size() >= 2) {
							from = path_points[0];
							to = path_points[path_points.size() - 1];
						}
					}
				}
			}
			if (valid && !use_path) {
				Vector2 coordinate_from;
				if (!params.has("from") || params["from"].get_type() != Variant::ARRAY ||
						!_read_position(params["from"], input_target.coordinate_size, coordinate_from)) {
					valid = false;
				} else {
					String map_message;
					if (!_map_input_position(input_target, coordinate_from, from, map_message)) {
						valid = false;
						response["ok"] = false;
						response["code"] = "invalid_params";
						response["message"] = map_message;
					}
				}
			}
			if (valid && !use_path) {
				Vector2 coordinate_to;
				if (!params.has("to") || params["to"].get_type() != Variant::ARRAY ||
						!_read_position(params["to"], input_target.coordinate_size, coordinate_to)) {
					valid = false;
				} else {
					String map_message;
					if (!_map_input_position(input_target, coordinate_to, to, map_message)) {
						valid = false;
						response["ok"] = false;
						response["code"] = "invalid_params";
						response["message"] = map_message;
					}
				}
			}
			const int steps = CLAMP(params.has("steps") ? int(params["steps"]) : 8, 1, 64);
			const MouseButtonMask bit = _mask_for_button(button);
			if (!valid || bit == MouseButtonMask::NONE) {
				response["ok"] = false;
				response["code"] = "invalid_params";
				response["message"] = "drag needs a path of at least two normalized [x, y] points, or normalized from/to, and a left, right or middle button";
				Dictionary data;
				data["button"] = button_text;
				data["steps"] = steps;
				data["use_path"] = use_path;
				response["data"] = data;
			} else if (state.mask.has_flag(bit)) {
				response["ok"] = false;
				response["code"] = "precondition_failed";
				response["message"] = "mouse button is already pressed; release it before starting a drag";
				Dictionary data = _state();
				data["button"] = int(button);
				_fill_input_target(data, input_target);
				response["data"] = data;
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
				response["ok"] = true;
				response["data"] = data;
			}
		} else if (kind == "touch") {
			Viewport *viewport = input_target.viewport;
			const int index = CLAMP(params.has("index") ? int(params["index"]) : 0, 0, 9);
			const bool canceled = params.has("canceled") ? bool(params["canceled"]) : false;
			const bool double_tap = params.has("double_tap") ? bool(params["double_tap"]) : false;
			Vector2 coordinate_position = input_target.coordinate_size * 0.5f;
			bool valid = true;
			if (!params.has("position") || params["position"].get_type() != Variant::ARRAY ||
					!_read_position(params["position"], input_target.coordinate_size, coordinate_position)) {
				valid = false;
			}
			Vector2 position;
			String map_message;
			if (valid && !_map_input_position(input_target, coordinate_position, position, map_message)) {
				valid = false;
				response["ok"] = false;
				response["code"] = "invalid_params";
				response["message"] = map_message;
			}
			if (!valid) {
				if (response.get("code", Variant()).get_type() == Variant::NIL) {
					response["ok"] = false;
					response["code"] = "invalid_params";
					response["message"] = "touch needs a normalized position [x, y]";
				}
				Dictionary data;
				data["index"] = index;
				response["data"] = data;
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
				response["ok"] = true;
				response["data"] = data;
			}
		} else if (kind == "touch_drag") {
			Viewport *viewport = input_target.viewport;
			const int index = CLAMP(params.has("index") ? int(params["index"]) : 0, 0, 9);
			const int steps = CLAMP(params.has("steps") ? int(params["steps"]) : 8, 1, 64);
			Vector2 from;
			Vector2 to;
			Vector<Vector2> path_points;
			bool use_path = false;
			bool valid = true;
			if (params.has("path") && params["path"].get_type() == Variant::ARRAY && Array(params["path"]).size() > 0) {
				const Array values = params["path"];
				if (values.size() < 2) {
					valid = false;
				} else {
					use_path = true;
					for (int i = 0; i < values.size(); i++) {
						Vector2 coordinate_point;
						if (!_read_position(values[i], input_target.coordinate_size, coordinate_point)) {
							valid = false;
							break;
						}
						Vector2 point;
						String map_message;
						if (!_map_input_position(input_target, coordinate_point, point, map_message)) {
							valid = false;
							response["ok"] = false;
							response["code"] = "invalid_params";
							response["message"] = map_message;
							break;
						}
						path_points.push_back(point);
					}
					if (valid && path_points.size() >= 2) {
						from = path_points[0];
						to = path_points[path_points.size() - 1];
					}
				}
			}
			if (valid && !use_path) {
				Vector2 coordinate_from;
				Vector2 coordinate_to;
				if (!params.has("from") || params["from"].get_type() != Variant::ARRAY ||
						!_read_position(params["from"], input_target.coordinate_size, coordinate_from) ||
						!params.has("to") || params["to"].get_type() != Variant::ARRAY ||
						!_read_position(params["to"], input_target.coordinate_size, coordinate_to)) {
					valid = false;
				} else {
					String map_message;
					if (!_map_input_position(input_target, coordinate_from, from, map_message) ||
							!_map_input_position(input_target, coordinate_to, to, map_message)) {
						valid = false;
						response["ok"] = false;
						response["code"] = "invalid_params";
						response["message"] = map_message;
					}
				}
			}
			if (!valid) {
				if (response.get("code", Variant()).get_type() == Variant::NIL) {
					response["ok"] = false;
					response["code"] = "invalid_params";
					response["message"] = "touch_drag needs a path of at least two normalized [x, y] points, or normalized from/to";
				}
				Dictionary data;
				data["index"] = index;
				data["steps"] = steps;
				data["use_path"] = use_path;
				response["data"] = data;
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
				response["ok"] = true;
				response["data"] = data;
			}
		} else {
			response["ok"] = false;
			response["code"] = "invalid_params";
			response["message"] = "input kind must be action, key, keys, joypad_button, joypad_motion, mouse_button, mouse_motion, mouse_wheel, drag, touch or touch_drag";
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
			response["data"] = data;
		}
	} else if (method == "runtime.time") {
		Engine *engine = Engine::get_singleton();
		if (engine == nullptr) {
			response["ok"] = false;
			response["code"] = "unsupported";
			response["message"] = "Engine singleton is unavailable";
		} else {
			const int scale_percent = params.has("scale_percent") ? CLAMP(int(params["scale_percent"]), 0, 1000) : 100;
			const bool freeze = params.has("freeze") ? bool(params["freeze"]) : false;
			engine->set_time_scale(double(scale_percent) / 100.0);
			engine->set_freeze_time_scale(freeze);
			response["ok"] = true;
			response["data"] = _state();
		}
	} else if (method == "runtime.scene") {
		Dictionary data;
		String code = "ok";
		String message;
		if (_handle_scene(params, data, code, message)) {
			response["ok"] = true;
			response["data"] = data;
		} else {
			response["ok"] = false;
			response["code"] = code;
			response["message"] = message;
			response["data"] = data;
		}
	} else if (method == "runtime.audio") {
		Dictionary data;
		String code = "ok";
		String message;
		const bool dry_run = params.has("dry_run") ? bool(params["dry_run"]) : false;
		if (_handle_audio(params, dry_run, data, code, message)) {
			response["ok"] = true;
			response["data"] = data;
		} else {
			response["ok"] = false;
			response["code"] = code;
			response["message"] = message;
			response["data"] = data;
		}
	} else if (method == "runtime.animation") {
		Dictionary data;
		String code = "ok";
		String message;
		const bool dry_run = params.has("dry_run") ? bool(params["dry_run"]) : false;
		if (_handle_animation(params, dry_run, data, code, message)) {
			response["ok"] = true;
			response["data"] = data;
		} else {
			response["ok"] = false;
			response["code"] = code;
			response["message"] = message;
			response["data"] = data;
		}
	} else if (method == "runtime.step") {
		Engine *engine = Engine::get_singleton();
		if (engine == nullptr || SceneTree::get_singleton() == nullptr) {
			response["ok"] = false;
			response["code"] = "unsupported";
			response["message"] = "step needs a running SceneTree";
		} else {
			const int frames = CLAMP(params.has("frames") ? int(params["frames"]) : 1, 1, 300);
			step_target_frame = int64_t(engine->get_process_frames()) + frames;
			step_pending = true;
			Dictionary data;
			data["start_frame"] = int64_t(engine->get_process_frames());
			data["target_frame"] = step_target_frame;
			data["frames"] = frames;
			response["ok"] = true;
			response["data"] = data;
		}
	} else if (method == "runtime.object") {
		Dictionary data;
		String code = "ok";
		String message;
		if (objects.handle(params, data, code, message)) {
			response["ok"] = true;
			response["data"] = data;
		} else {
			response["ok"] = false;
			response["code"] = code;
			response["message"] = message;
			response["data"] = data;
		}
	} else if (method == "runtime.ui") {
		Dictionary data;
		String code = "ok";
		String message;
		const bool dry_run = params.has("dry_run") ? bool(params["dry_run"]) : false;
		if (_handle_ui(params, dry_run, data, code, message)) {
			response["ok"] = true;
			response["data"] = data;
		} else {
			response["ok"] = false;
			response["code"] = code;
			response["message"] = message;
			response["data"] = data;
		}
	} else if (method == "runtime.commands") {
		const String selector = params.has("command") ? String(params["command"]).strip_edges() : String();
		Array commands = host != nullptr ? host->describe_game_commands(selector) : Array();
		if (!selector.is_empty() && commands.is_empty()) {
			response["ok"] = false;
			response["code"] = "not_found";
			response["message"] = "game command is not registered";
			Dictionary data;
			data["available"] = host != nullptr ? host->list_game_commands() : Array();
			response["data"] = data;
		} else {
			Dictionary data;
			data["commands"] = commands;
			data["count"] = commands.size();
			response["ok"] = true;
			response["data"] = data;
		}
	} else if (method == "runtime.command") {
		const String command = params.has("command") ? String(params["command"]).strip_edges() : String();
		const Dictionary args = params.get("args", Dictionary());
		if (host == nullptr || command.is_empty()) {
			response["ok"] = false;
			response["code"] = "invalid_params";
			response["message"] = "runtime.command needs a command name";
		} else {
			String code;
			String message;
			Array available;
			const Dictionary data = host->call_game_command(StringName(command), args, code, message, available);
			if (code != "ok") {
				response["ok"] = false;
				response["code"] = code;
				response["message"] = message;
				Dictionary error_data;
				error_data["available"] = available;
				response["data"] = error_data;
			} else {
				Dictionary result = data;
				result["command"] = command;
				response["ok"] = true;
				response["data"] = result;
			}
		}
	} else if (method == "runtime.script") {
		if (CoreBind::OS::get_singleton() == nullptr || !CoreBind::OS::get_singleton()->is_debug_build()) {
			response["ok"] = false;
			response["code"] = "unsupported";
			response["message"] = "runtime.script is only available in debug builds";
		} else {
			const String path = params.has("path") ? String(params["path"]).strip_edges() : String();
			const String call_method = params.has("method") ? String(params["method"]).strip_edges() : String("run");
			const Array input_args = params.has("args") && params["args"].get_type() == Variant::ARRAY ? Array(params["args"]) : Array();
			if (path.is_empty() || !path.begins_with("res://") || path.get_extension().to_lower() != "gd") {
				response["ok"] = false;
				response["code"] = "invalid_params";
				response["message"] = "runtime.script only accepts res:// .gd scripts";
			} else if (call_method.is_empty()) {
				response["ok"] = false;
				response["code"] = "invalid_params";
				response["message"] = "runtime.script method must not be empty";
			} else if (input_args.size() > 64) {
				response["ok"] = false;
				response["code"] = "too_large";
				response["message"] = "runtime.script accepts at most 64 arguments";
			} else if (!FileAccess::exists(path)) {
				response["ok"] = false;
				response["code"] = "not_found";
				response["message"] = "script file does not exist";
			} else {
				const uint64_t start_ms = Time::get_singleton()->get_ticks_msec();
				Ref<Resource> resource = ResourceLoader::load(path, "Script", ResourceLoader::CACHE_MODE_IGNORE);
				Ref<Script> script = Ref<Script>(Object::cast_to<Script>(resource.ptr()));
				if (script.is_null() || !script->is_script_valid()) {
					response["ok"] = false;
					response["code"] = "precondition_failed";
					response["message"] = "script could not be loaded or parsed";
				} else if (script->is_abstract()) {
					response["ok"] = false;
					response["code"] = "precondition_failed";
					response["message"] = "script is abstract and cannot be instantiated";
				} else {
					Callable::CallError new_error;
					const Variant instance = script->callp(StringName("new"), nullptr, 0, new_error);
					Object *object = new_error.error == Callable::CallError::CALL_OK && instance.get_type() != Variant::NIL
							? static_cast<Object *>(instance)
							: nullptr;
					if (object == nullptr) {
						Dictionary data;
						data["phase"] = "instantiate";
						data["path"] = path;
						response["ok"] = false;
						response["code"] = "precondition_failed";
						response["message"] = "script new() did not return an Object";
						response["data"] = data;
					} else if (!object->has_method(StringName(call_method))) {
						_dispose_script_instance(object);
						Dictionary data;
						data["phase"] = "call";
						data["path"] = path;
						response["ok"] = false;
						response["code"] = "not_found";
						response["message"] = "script does not implement the requested method";
						response["data"] = data;
					} else {
						Vector<Variant> argv;
						for (int i = 0; i < input_args.size(); i++) {
							argv.push_back(input_args[i]);
						}
						Vector<const Variant *> argv_ptrs;
						for (int i = 0; i < argv.size(); i++) {
							argv_ptrs.push_back(&argv[i]);
						}
						Callable::CallError call_error;
						const Variant **arg_ptrs = argv_ptrs.is_empty() ? nullptr : const_cast<const Variant **>(argv_ptrs.ptr());
						const Variant result = object->callp(StringName(call_method), arg_ptrs, argv_ptrs.size(), call_error);
						Dictionary result_data = _script_result_json(result);
						_dispose_script_instance(object);
						if (call_error.error != Callable::CallError::CALL_OK) {
							Dictionary data;
							data["phase"] = "call";
							data["path"] = path;
							response["ok"] = false;
							response["code"] = "precondition_failed";
							response["message"] = "script method call failed";
							response["data"] = data;
						} else {
							Dictionary data = result_data;
							data["path"] = path;
							data["method"] = call_method;
							data["ms"] = int64_t(Time::get_singleton()->get_ticks_msec() - start_ms);
							response["ok"] = true;
							response["data"] = data;
						}
					}
				}
			}
		}
	} else if (method == "runtime.release_all") {
		_release_actions();
		objects.clear();
		response["ok"] = true;
		response["data"] = _state();
	} else if (method == "runtime.quit") {
		_release_actions();
		objects.clear();
		response["ok"] = true;
		response["data"] = Dictionary();
		_send(response);
		// SceneTree::quit() tears down the process; make sure the response is
		// on the wire before the socket disappears with it.
		_flush_outgoing(true);
		quit_requested = true;
		SceneTree *tree = SceneTree::get_singleton();
		if (tree != nullptr) {
			tree->quit(0);
		}
		return;
	} else {
		response["ok"] = false;
		response["code"] = "unsupported";
		response["message"] = "unknown runtime method";
	}
	_send(response);
}

void GameEndpoint::_poll_peer() {
	if (peer.is_null()) {
		return;
	}
	peer->poll();
	const StreamPeerSocket::Status status = peer->get_status();
	if (status == StreamPeerSocket::STATUS_NONE || status == StreamPeerSocket::STATUS_ERROR) {
		peer.unref();
		incoming.clear();
		outgoing.clear();
		outgoing_offset = 0;
		return;
	}
	const int available = peer->get_available_bytes();
	if (available <= 0) {
		return;
	}
	Vector<uint8_t> chunk;
	chunk.resize(available);
	int received = 0;
	const Error err = peer->get_partial_data(chunk.ptrw(), available, received);
	if (err != OK || received <= 0) {
		return;
	}
	incoming.append_array(chunk.slice(0, received));
	if (int64_t(incoming.size()) > MAX_RUNTIME_REQUEST_BYTES) {
		peer.unref();
		incoming.clear();
		outgoing.clear();
		outgoing_offset = 0;
		return;
	}
	// Consume lines by offset and compact once: reassigning incoming inside the
	// loop copies the whole tail per line, which turns a burst of N lines into
	// O(N^2) even though the total body is capped.
	int consumed = 0;
	while (true) {
		int newline = -1;
		for (int i = consumed; i < incoming.size(); i++) {
			if (incoming[i] == '\n') {
				newline = i;
				break;
			}
		}
		if (newline < 0) {
			break;
		}
		const String line = String::utf8(
				reinterpret_cast<const char *>(incoming.ptr() + consumed), newline - consumed)
									.strip_edges();
		consumed = newline + 1;
		if (line.is_empty()) {
			continue;
		}
		const Variant parsed = JSON::parse_string(line);
		if (parsed.get_type() != Variant::DICTIONARY) {
			Dictionary error;
			error["ok"] = false;
			error["code"] = "invalid_request";
			error["message"] = "request must be a JSON object";
			_send(error);
			continue;
		}
		_handle_request(parsed);
	}
	if (consumed > 0) {
		incoming = incoming.slice(consumed);
	}
}

void GameEndpoint::poll() {
	const uint64_t now_usec = Time::get_singleton()->get_ticks_usec();
	if (last_poll_usec != 0) {
		Engine *engine = Engine::get_singleton();
		const double scale = engine != nullptr ? MAX(0.0, engine->get_effective_time_scale()) : 1.0;
		game_elapsed_ms += double(now_usec - last_poll_usec) / 1000.0 * scale;
	}
	last_poll_usec = now_usec;
	if (server.is_valid() && server->is_listening() && peer.is_null() && server->is_connection_available()) {
		peer = server->take_connection();
		if (peer.is_valid()) {
			peer->poll();
			connected_once = true;
			incoming.clear();
			outgoing.clear();
			outgoing_offset = 0;
		}
	}
	_poll_peer();
	_flush_outgoing(false);
	_release_timed();
	profile_history.push_back(_stats());
	while (profile_history.size() > PROFILE_HISTORY_LIMIT) {
		profile_history.remove_at(0);
	}
}

} // namespace agent
