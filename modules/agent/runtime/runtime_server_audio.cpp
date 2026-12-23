/**************************************************************************/
/*  runtime_server_audio.cpp                                              */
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

// runtime.audio handler.

namespace agent {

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

void GameEndpoint::_m_runtime_audio(const String &p_method, const Dictionary &p_params, Dictionary &r_response) {
	(void)p_method;
	Dictionary data;
	String code = "ok";
	String message;
	const bool dry_run = p_params.has("dry_run") ? bool(p_params["dry_run"]) : false;
	if (_handle_audio(p_params, dry_run, data, code, message)) {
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
