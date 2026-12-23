/**************************************************************************/
/*  runtime_server_audio_util.cpp                                         */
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

// Audio bus / effect helpers used by runtime.audio.

namespace agent {

bool _audio_player_state(Node *p_node, Dictionary &r_state) {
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

void _collect_audio_players(Node *p_node, Array &r_players, int &r_scanned) {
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

String _audio_value_preview(const Variant &p_value) {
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

bool _is_audio_effect_parameter(const PropertyInfo &p_info) {
	if (p_info.type == Variant::NIL) {
		return false;
	}
	if (!(p_info.usage & PROPERTY_USAGE_EDITOR) || (p_info.usage & PROPERTY_USAGE_READ_ONLY)) {
		return false;
	}
	const String name = String(p_info.name);
	return name != "script" && !name.begins_with("resource_");
}

Array _audio_effect_parameters(const Ref<AudioEffect> &p_effect) {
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

Dictionary _audio_effect_summary(AudioServer *p_server, int p_bus, int p_effect) {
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

Dictionary _audio_effect_state(AudioServer *p_server, int p_bus, int p_effect) {
	Dictionary effect_state = _audio_effect_summary(p_server, p_bus, p_effect);
	const Ref<AudioEffect> effect = p_server->get_bus_effect(p_bus, p_effect);
	effect_state["parameters"] = _audio_effect_parameters(effect);
	return effect_state;
}

bool _find_audio_effect_parameter(const Ref<AudioEffect> &p_effect, const String &p_name, PropertyInfo &r_info) {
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

bool _coerce_audio_effect_value(const PropertyInfo &p_info, const Variant &p_raw, Variant &r_value, String &r_error) {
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

bool _audio_effect_value_matches(const Variant &p_current, const Variant &p_expected) {
	const bool current_numeric = p_current.get_type() == Variant::FLOAT || p_current.get_type() == Variant::INT;
	const bool expected_numeric = p_expected.get_type() == Variant::FLOAT || p_expected.get_type() == Variant::INT;
	if (current_numeric && expected_numeric) {
		return Math::is_equal_approx(double(p_current), double(p_expected));
	}
	return p_current.get_type() == p_expected.get_type() && p_current == p_expected;
}

bool _apply_audio_effect_parameters(const Ref<AudioEffect> &p_effect, const Dictionary &p_parameters, String &r_error) {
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

Array _audio_bus_names(AudioServer *p_server) {
	Array names;
	for (int i = 0; i < p_server->get_bus_count(); i++) {
		names.push_back(p_server->get_bus_name(i));
	}
	return names;
}

bool _audio_send_would_cycle(AudioServer *p_server, int p_from, const StringName &p_send) {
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

Dictionary _audio_bus_state(AudioServer *p_server, int p_index) {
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

int _find_audio_bus(AudioServer *p_server, const String &p_name) {
	const String name = p_name.strip_edges();
	for (int i = 0; i < p_server->get_bus_count(); i++) {
		if (p_server->get_bus_name(i) == name) {
			return i;
		}
	}
	return -1;
}

bool _audio_apply_bus_fields(AudioServer *p_server, int p_index, const Dictionary &p_params, Dictionary &r_after, String &r_error) {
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

} // namespace agent
