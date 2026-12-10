#include "audio/audio_tools.h"

#include "agent_host.h"
#include "core/config/project_settings.h"
#include "core/errors.h"
#include "core/io/file_access.h"
#include "core/io/resource_loader.h"
#include "core/io/resource_saver.h"
#include "core/math/math_funcs.h"
#include "core/object/class_db.h"
#include "core/object/object.h"
#include "core/path_sandbox.h"
#include "servers/audio/audio_bus_layout.h"
#include "servers/audio/audio_server.h"

namespace agent {

namespace {

constexpr int AUDIO_MAX_OPERATIONS = 64;
constexpr int AUDIO_MAX_BUSES = 255;
constexpr int AUDIO_MAX_EFFECTS_PER_BUS = 256;
constexpr int AUDIO_MAX_EFFECTS_RETURNED = 256;
constexpr int AUDIO_MAX_EFFECT_PARAMETERS = 64;
constexpr int AUDIO_MAX_PARAMETER_STRING = 256;

struct AudioEffectState {
	StringName type;
	bool enabled = true;
	Dictionary parameters;
};

struct AudioBusState {
	StringName name;
	float volume_db = 0.0f;
	bool mute = false;
	bool solo = false;
	bool bypass = false;
	StringName send;
	float send_gain_db = 0.0f;
	bool has_send_gain = false;
	Vector<AudioEffectState> effects;
};

struct AudioOpFailure {
	String code;
	String message;
	Dictionary data;
};

ToolResult audio_failure(const String &p_code, const String &p_message, const Dictionary &p_data = Dictionary()) {
	return ToolResult::failure(p_code, p_message, p_data);
}

void set_op_error(AudioOpFailure &r_failure, const String &p_code, const String &p_message,
		int p_index, const String &p_op) {
	r_failure.code = p_code;
	r_failure.message = p_message;
	r_failure.data["operation_index"] = p_index;
	r_failure.data["op"] = p_op;
}

void set_op_param_error(AudioOpFailure &r_failure, const String &p_code, const String &p_message,
		int p_index, const String &p_op, const String &p_param, const Variant &p_expected = Variant(),
		const Variant &p_got = Variant(), const String &p_fix = String()) {
	set_op_error(r_failure, p_code, p_message, p_index, p_op);
	r_failure.data["param"] = p_param;
	if (p_expected.get_type() != Variant::NIL) {
		r_failure.data["expected"] = p_expected;
	}
	if (p_got.get_type() != Variant::NIL) {
		r_failure.data["got"] = p_got;
	}
	if (!p_fix.is_empty()) {
		r_failure.data["fix"] = p_fix;
	}
}

bool read_string_field(const Dictionary &p_dict, const String &p_key, String &r_out) {
	if (!p_dict.has(p_key) || p_dict[p_key].get_type() != Variant::STRING) {
		return false;
	}
	r_out = String(p_dict[p_key]);
	return true;
}

bool read_bool_field(const Dictionary &p_dict, const String &p_key, bool &r_out) {
	if (!p_dict.has(p_key) || p_dict[p_key].get_type() != Variant::BOOL) {
		return false;
	}
	r_out = bool(p_dict[p_key]);
	return true;
}

bool read_int_field(const Dictionary &p_dict, const String &p_key, int &r_out) {
	if (!p_dict.has(p_key)) {
		return false;
	}
	const Variant value = p_dict[p_key];
	double number = 0.0;
	if (value.get_type() == Variant::INT) {
		number = double(int64_t(value));
	} else if (value.get_type() == Variant::FLOAT) {
		number = double(value);
	} else {
		return false;
	}
	if (!Math::is_finite(number) || number != Math::floor(number) ||
			number < double(INT32_MIN) || number > double(INT32_MAX)) {
		return false;
	}
	r_out = int(number);
	return true;
}

bool read_float_field(const Dictionary &p_dict, const String &p_key, float &r_out) {
	if (!p_dict.has(p_key)) {
		return false;
	}
	const Variant value = p_dict[p_key];
	double number = 0.0;
	if (value.get_type() == Variant::INT) {
		number = double(int64_t(value));
	} else if (value.get_type() == Variant::FLOAT) {
		number = double(value);
	} else {
		return false;
	}
	if (!Math::is_finite(number)) {
		return false;
	}
	r_out = float(number);
	return true;
}

bool variant_to_double(const Variant &p_value, double &r_out) {
	if (p_value.get_type() == Variant::INT) {
		r_out = double(int64_t(p_value));
	} else if (p_value.get_type() == Variant::FLOAT) {
		r_out = double(p_value);
	} else {
		return false;
	}
	return Math::is_finite(r_out);
}

bool is_effect_parameter_property(const PropertyInfo &p_info) {
	if (p_info.usage & PROPERTY_USAGE_READ_ONLY) {
		return false;
	}
	if (p_info.usage & PROPERTY_USAGE_INTERNAL) {
		return false;
	}
	if (!(p_info.usage & PROPERTY_USAGE_EDITOR)) {
		return false;
	}
	const StringName &name = p_info.name;
	if (name == StringName("script") || name == StringName("resource_path") ||
			name == StringName("resource_name") || name == StringName("resource_local_to_scene") ||
			name == StringName("resource_scene_unique_id")) {
		return false;
	}
	switch (p_info.type) {
		case Variant::BOOL:
		case Variant::INT:
		case Variant::FLOAT:
		case Variant::STRING:
		case Variant::STRING_NAME:
			return true;
		default:
			return false;
	}
}

bool find_effect_property(const StringName &p_type, const String &p_name, PropertyInfo &r_info) {
	List<PropertyInfo> properties;
	ClassDB::get_property_list(p_type, &properties);
	for (const PropertyInfo &info : properties) {
		if (info.name == StringName(p_name)) {
			r_info = info;
			return true;
		}
	}
	return false;
}

Array effect_parameter_names(const StringName &p_type) {
	Array names;
	List<PropertyInfo> properties;
	ClassDB::get_property_list(p_type, &properties);
	for (const PropertyInfo &info : properties) {
		if (is_effect_parameter_property(info)) {
			names.push_back(String(info.name));
		}
	}
	return names;
}

bool parse_range_hint(const PropertyInfo &p_info, double &r_min, double &r_max,
		bool &r_allow_less, bool &r_allow_greater) {
	r_allow_less = false;
	r_allow_greater = false;
	if (p_info.hint != PROPERTY_HINT_RANGE) {
		return false;
	}
	const PackedStringArray parts = p_info.hint_string.split(",");
	if (parts.size() < 2 || !parts[0].is_valid_float() || !parts[1].is_valid_float()) {
		return false;
	}
	r_min = parts[0].to_float();
	r_max = parts[1].to_float();
	for (int i = 2; i < parts.size(); i++) {
		if (parts[i] == "or_less") {
			r_allow_less = true;
		} else if (parts[i] == "or_greater") {
			r_allow_greater = true;
		}
	}
	return Math::is_finite(r_min) && Math::is_finite(r_max) && r_min <= r_max;
}

bool validate_effect_parameter(const StringName &p_type, const String &p_name, const Variant &p_value,
		int p_index, const String &p_op, const String &p_bus, const int p_effect,
		Variant &r_out, AudioOpFailure &r_failure) {
	PropertyInfo info;
	if (!find_effect_property(p_type, p_name, info)) {
		set_op_param_error(r_failure, "invalid_params", "unknown audio effect parameter",
				p_index, p_op, "properties." + p_name, "an editable effect parameter", p_name,
				"call audio.query with include_parameters=true to list parameter names");
		r_failure.data["bus"] = p_bus;
		r_failure.data["effect"] = p_effect;
		r_failure.data["effect_type"] = String(p_type);
		r_failure.data["available"] = effect_parameter_names(p_type);
		return false;
	}
	if (!is_effect_parameter_property(info)) {
		set_op_param_error(r_failure, "invalid_params", "audio effect parameter is not writable",
				p_index, p_op, "properties." + p_name, "an editable primitive parameter", p_name,
				"only bool, int, float and string effect parameters can be set");
		r_failure.data["bus"] = p_bus;
		r_failure.data["effect"] = p_effect;
		r_failure.data["effect_type"] = String(p_type);
		r_failure.data["available"] = effect_parameter_names(p_type);
		return false;
	}

	if (info.type == Variant::BOOL) {
		if (p_value.get_type() != Variant::BOOL) {
			set_op_param_error(r_failure, "invalid_params", "effect parameter needs a bool",
					p_index, p_op, "properties." + p_name, "bool", p_value);
			return false;
		}
		r_out = bool(p_value);
		return true;
	}
	if (info.type == Variant::STRING || info.type == Variant::STRING_NAME) {
		if (p_value.get_type() != Variant::STRING && p_value.get_type() != Variant::STRING_NAME) {
			set_op_param_error(r_failure, "invalid_params", "effect parameter needs a string",
					p_index, p_op, "properties." + p_name, "string", p_value);
			return false;
		}
		const String text = String(p_value);
		if (text.length() > AUDIO_MAX_PARAMETER_STRING) {
			set_op_param_error(r_failure, "invalid_params", "effect parameter string is too long",
					p_index, p_op, "properties." + p_name,
					"string of at most 256 characters", text.length());
			return false;
		}
		r_out = info.type == Variant::STRING_NAME ? Variant(StringName(text)) : Variant(text);
		return true;
	}

	double number = 0.0;
	if (!variant_to_double(p_value, number)) {
		set_op_param_error(r_failure, "invalid_params", "effect parameter needs a number",
				p_index, p_op, "properties." + p_name,
				info.type == Variant::INT ? "int" : "float", p_value);
		return false;
	}
	if (info.type == Variant::INT) {
		if (number != Math::floor(number) || number < double(INT32_MIN) || number > double(INT32_MAX)) {
			set_op_param_error(r_failure, "invalid_params", "effect parameter needs an int",
					p_index, p_op, "properties." + p_name, "int", p_value);
			return false;
		}
	}
	double range_min = 0.0;
	double range_max = 0.0;
	bool allow_less = false;
	bool allow_greater = false;
	if (parse_range_hint(info, range_min, range_max, allow_less, allow_greater) &&
			((!allow_less && number < range_min) || (!allow_greater && number > range_max))) {
		set_op_param_error(r_failure, "invalid_params", "effect parameter is outside its range",
				p_index, p_op, "properties." + p_name,
				vformat("number in [%s, %s]", String::num(range_min), String::num(range_max)), p_value);
		r_failure.data["min"] = range_min;
		r_failure.data["max"] = range_max;
		return false;
	}
	r_out = info.type == Variant::INT ? Variant(int64_t(number)) : Variant(float(number));
	return true;
}

void capture_effect_parameters(const Ref<AudioEffect> &p_effect, Dictionary &r_parameters, bool &r_truncated) {
	r_parameters.clear();
	r_truncated = false;
	if (p_effect.is_null()) {
		return;
	}
	List<PropertyInfo> properties;
	p_effect->get_property_list(&properties);
	for (const PropertyInfo &info : properties) {
		if (!is_effect_parameter_property(info)) {
			continue;
		}
		if (r_parameters.size() >= AUDIO_MAX_EFFECT_PARAMETERS) {
			r_truncated = true;
			break;
		}
		r_parameters[String(info.name)] = p_effect->get(info.name);
	}
}

void default_effect_parameters(const StringName &p_type, Dictionary &r_parameters) {
	r_parameters.clear();
	List<PropertyInfo> properties;
	ClassDB::get_property_list(p_type, &properties);
	for (const PropertyInfo &info : properties) {
		if (!is_effect_parameter_property(info)) {
			continue;
		}
		if (r_parameters.size() >= AUDIO_MAX_EFFECT_PARAMETERS) {
			break;
		}
		bool valid = false;
		const Variant value = ClassDB::class_get_default_property_value(p_type, info.name, &valid);
		if (valid && value.get_type() != Variant::NIL) {
			r_parameters[String(info.name)] = value;
		}
	}
}

bool apply_effect_parameters(const Ref<AudioEffect> &p_effect, const Dictionary &p_parameters, String &r_error) {
	r_error = String();
	if (p_effect.is_null()) {
		r_error = "effect is missing";
		return false;
	}
	for (const KeyValue<Variant, Variant> &kv : p_parameters) {
		const StringName name(String(kv.key));
		Variant value = kv.value;
		PropertyInfo info;
		if (find_effect_property(StringName(p_effect->get_class()), String(kv.key), info)) {
			if (info.type == Variant::FLOAT && value.get_type() == Variant::INT) {
				value = float(int64_t(value));
			} else if (info.type == Variant::INT && value.get_type() == Variant::FLOAT) {
				value = int64_t(double(value));
			} else if (info.type == Variant::STRING_NAME && value.get_type() == Variant::STRING) {
				value = StringName(String(value));
			} else if (info.type == Variant::STRING && value.get_type() == Variant::STRING_NAME) {
				value = String(value);
			}
		}
		p_effect->set(name, value);
		const Variant current = p_effect->get(name);
		bool equal = false;
		if (current.get_type() == Variant::FLOAT && value.get_type() == Variant::FLOAT) {
			equal = Math::is_equal_approx(double(current), double(value));
		} else if (current.get_type() == Variant::INT && value.get_type() == Variant::INT) {
			equal = int64_t(current) == int64_t(value);
		} else {
			equal = current.get_type() == value.get_type() && current == value;
		}
		if (!equal) {
			r_error = vformat("%s: expected %s, got %s", name, String(value), String(current));
			return false;
		}
	}
	return true;
}

int find_bus_index(const Vector<AudioBusState> &p_buses, const StringName &p_name) {
	for (int i = 0; i < p_buses.size(); i++) {
		if (p_buses[i].name == p_name) {
			return i;
		}
	}
	return -1;
}

bool send_chain_reaches(const Vector<AudioBusState> &p_buses, int p_from, int p_target) {
	StringName current = p_buses[p_from].send;
	for (int guard = 0; guard <= p_buses.size(); guard++) {
		const int index = find_bus_index(p_buses, current);
		if (index < 0 || index == p_from) {
			return false;
		}
		if (index == p_target) {
			return true;
		}
		current = p_buses[index].send;
	}
	return false;
}

Array bus_names(const Vector<AudioBusState> &p_buses) {
	Array out;
	for (int i = 0; i < p_buses.size(); i++) {
		out.push_back(String(p_buses[i].name));
	}
	return out;
}

Array bus_names(AudioServer *p_server) {
	Array out;
	for (int i = 0; i < p_server->get_bus_count(); i++) {
		out.push_back(p_server->get_bus_name(i));
	}
	return out;
}

int total_effect_count(const Vector<AudioBusState> &p_buses) {
	int count = 0;
	for (int i = 0; i < p_buses.size(); i++) {
		count += p_buses[i].effects.size();
	}
	return count;
}

void capture_buses(AudioServer *p_server, Vector<AudioBusState> &r_buses) {
	r_buses.clear();
	for (int i = 0; i < p_server->get_bus_count(); i++) {
		AudioBusState bus;
		bus.name = p_server->get_bus_name(i);
		bus.volume_db = p_server->get_bus_volume_db(i);
		bus.mute = p_server->is_bus_mute(i);
		bus.solo = p_server->is_bus_solo(i);
		bus.bypass = p_server->is_bus_bypassing_effects(i);
		bus.send = p_server->get_bus_send(i);
		for (int j = 0; j < p_server->get_bus_effect_count(i); j++) {
			Ref<AudioEffect> effect = p_server->get_bus_effect(i, j);
			AudioEffectState state;
			state.type = effect.is_valid() ? StringName(effect->get_class()) : StringName();
			state.enabled = p_server->is_bus_effect_enabled(i, j);
			bool truncated = false;
			capture_effect_parameters(effect, state.parameters, truncated);
			if (state.type == StringName("AudioEffectAgentSendGain")) {
				bus.has_send_gain = true;
				bus.send_gain_db = float(state.parameters.get("gain_db", 0.0f));
			}
			bus.effects.push_back(state);
		}
		r_buses.push_back(bus);
	}
}

bool is_audio_effect_type(const String &p_type) {
	const StringName type = StringName(p_type);
	return ClassDB::class_exists(type) &&
			ClassDB::is_parent_class(type, StringName("AudioEffect")) &&
			ClassDB::can_instantiate(type);
}

void add_available_buses(AudioOpFailure &r_failure, const Vector<AudioBusState> &p_buses) {
	r_failure.data["available"] = bus_names(p_buses);
}

bool apply_model_operation(const Dictionary &p_op, int p_index, Vector<AudioBusState> &r_buses,
		AudioOpFailure &r_failure, bool &r_changed) {
	r_changed = false;
	if (!p_op.has("op") || p_op["op"].get_type() != Variant::STRING) {
		set_op_param_error(r_failure, "invalid_params", "operation must have a string op",
				p_index, "", "op", "string", p_op.has("op") ? Variant::get_type_name(p_op["op"].get_type()) : "missing");
		return false;
	}
	const String op = String(p_op["op"]);

	if (op == "bus.set") {
		String bus_name;
		if (!read_string_field(p_op, "bus", bus_name) || bus_name.strip_edges().is_empty()) {
			set_op_param_error(r_failure, "invalid_params", "bus.set needs a bus name",
					p_index, op, "bus", "non-empty string");
			return false;
		}
		bus_name = bus_name.strip_edges();
		const int bus_index = find_bus_index(r_buses, StringName(bus_name));
		if (bus_index < 0) {
			set_op_param_error(r_failure, "not_found", "audio bus does not exist",
					p_index, op, "bus", "existing bus name", bus_name, "call audio.query to list bus names");
			add_available_buses(r_failure, r_buses);
			return false;
		}

		bool has_any = false;
		bool changed = false;
		AudioBusState &target = r_buses.write[bus_index];
		if (p_op.has("volume_db")) {
			has_any = true;
			float volume = 0.0f;
			if (!read_float_field(p_op, "volume_db", volume) || volume < -80.0f || volume > 24.0f) {
				set_op_param_error(r_failure, "invalid_params", "volume_db must be -80..24 dB",
						p_index, op, "volume_db", "float -80..24", p_op["volume_db"]);
				return false;
			}
			if (target.volume_db != volume) {
				target.volume_db = volume;
				changed = true;
			}
		}
		if (p_op.has("mute")) {
			has_any = true;
			bool mute = false;
			if (!read_bool_field(p_op, "mute", mute)) {
				set_op_param_error(r_failure, "invalid_params", "mute must be a bool",
						p_index, op, "mute", "bool", p_op["mute"]);
				return false;
			}
			if (target.mute != mute) {
				target.mute = mute;
				changed = true;
			}
		}
		if (p_op.has("solo")) {
			has_any = true;
			bool solo = false;
			if (!read_bool_field(p_op, "solo", solo)) {
				set_op_param_error(r_failure, "invalid_params", "solo must be a bool",
						p_index, op, "solo", "bool", p_op["solo"]);
				return false;
			}
			if (target.solo != solo) {
				target.solo = solo;
				changed = true;
			}
		}
		if (p_op.has("bypass")) {
			has_any = true;
			bool bypass = false;
			if (!read_bool_field(p_op, "bypass", bypass)) {
				set_op_param_error(r_failure, "invalid_params", "bypass must be a bool",
						p_index, op, "bypass", "bool", p_op["bypass"]);
				return false;
			}
			if (target.bypass != bypass) {
				target.bypass = bypass;
				changed = true;
			}
		}
		if (p_op.has("send")) {
			has_any = true;
			String send;
			if (!read_string_field(p_op, "send", send) || send.strip_edges().is_empty()) {
				set_op_param_error(r_failure, "invalid_params", "send must be a non-empty bus name",
						p_index, op, "send", "existing bus name", p_op["send"]);
				return false;
			}
			send = send.strip_edges();
			const int send_index = find_bus_index(r_buses, StringName(send));
			if (send_index < 0) {
				set_op_param_error(r_failure, "not_found", "send target bus does not exist",
						p_index, op, "send", "existing bus name", send,
						"call audio.query to list bus names");
				add_available_buses(r_failure, r_buses);
				return false;
			}
			if (send_index == bus_index && bus_index != 0) {
				set_op_param_error(r_failure, "invalid_params", "a bus cannot send to itself",
						p_index, op, "send", "another bus name", send,
						"self-send creates a feedback loop");
				return false;
			}
			if (bus_index == 0 && send_index != 0) {
				set_op_param_error(r_failure, "invalid_params", "Master bus can only send to Master",
						p_index, op, "send", "Master", send,
						"Master is the root of the audio graph");
				return false;
			}
			if (send_chain_reaches(r_buses, send_index, bus_index)) {
				set_op_param_error(r_failure, "invalid_params", "send would create a feedback cycle",
						p_index, op, "send", "a bus that does not route back to this bus", send,
						"check the existing send chain with audio.query");
				return false;
			}
			if (target.send != StringName(send)) {
				target.send = StringName(send);
				changed = true;
			}
		}
		if (p_op.has("send_gain_db")) {
			has_any = true;
			float send_gain_db = 0.0f;
			if (!read_float_field(p_op, "send_gain_db", send_gain_db) || send_gain_db < -80.0f || send_gain_db > 24.0f) {
				set_op_param_error(r_failure, "invalid_params", "send_gain_db must be between -80 and 24 dB",
						p_index, op, "send_gain_db", "number in [-80, 24]", p_op["send_gain_db"]);
				return false;
			}
			if (!target.has_send_gain || !Math::is_equal_approx(double(target.send_gain_db), double(send_gain_db))) {
				target.has_send_gain = true;
				target.send_gain_db = send_gain_db;
				changed = true;
			}
		}
		if (!has_any) {
			set_op_param_error(r_failure, "invalid_params", "bus.set needs volume_db, mute, solo, bypass, send or send_gain_db",
					p_index, op, "volume_db", "at least one set field");
			return false;
		}
		r_changed = changed;
		return true;
	}

	if (op == "bus.create") {
		String name;
		if (!read_string_field(p_op, "name", name) || name.strip_edges().is_empty()) {
			set_op_param_error(r_failure, "invalid_params", "bus.create needs a non-empty name",
					p_index, op, "name", "string 1..64 characters");
			return false;
		}
		name = name.strip_edges();
		if (name.length() > 64) {
			set_op_param_error(r_failure, "invalid_params", "bus name must be at most 64 characters",
					p_index, op, "name", "string 1..64 characters", name);
			return false;
		}
		const int existing = find_bus_index(r_buses, StringName(name));
		if (existing >= 0) {
			set_op_param_error(r_failure, "conflict", "audio bus already exists",
					p_index, op, "name", "unique bus name", name);
			r_failure.data["existing_index"] = existing;
			return false;
		}
		if (r_buses.size() >= AUDIO_MAX_BUSES) {
			set_op_param_error(r_failure, "too_large", "audio bus limit reached",
					p_index, op, "name", "at most 255 buses", r_buses.size());
			return false;
		}
		AudioBusState bus;
		bus.name = StringName(name);
		bus.send = r_buses.is_empty() ? StringName(name) : StringName("Master");
		r_buses.push_back(bus);
		r_changed = true;
		return true;
	}

	if (op == "bus.delete") {
		String bus_name;
		if (!read_string_field(p_op, "bus", bus_name) || bus_name.strip_edges().is_empty()) {
			set_op_param_error(r_failure, "invalid_params", "bus.delete needs a bus name",
					p_index, op, "bus", "non-empty string");
			return false;
		}
		bus_name = bus_name.strip_edges();
		const int bus_index = find_bus_index(r_buses, StringName(bus_name));
		if (bus_index < 0) {
			set_op_param_error(r_failure, "not_found", "audio bus does not exist",
					p_index, op, "bus", "existing bus name", bus_name, "call audio.query to list bus names");
			add_available_buses(r_failure, r_buses);
			return false;
		}
		if (bus_index == 0) {
			set_op_param_error(r_failure, "invalid_params", "Master bus cannot be deleted",
					p_index, op, "bus", "non-Master bus name", bus_name,
					"Master is the root bus; change its volume or mute instead");
			return false;
		}
		Array senders;
		for (int i = 0; i < r_buses.size(); i++) {
			if (r_buses[i].send == StringName(bus_name)) {
				senders.push_back(String(r_buses[i].name));
			}
		}
		if (!senders.is_empty()) {
			set_op_param_error(r_failure, "conflict", "audio bus is used as a send target",
					p_index, op, "bus", "a bus with no senders", bus_name,
					"retarget the senders to another bus before deleting this one");
			r_failure.data["senders"] = senders;
			return false;
		}
		r_buses.remove_at(bus_index);
		r_changed = true;
		return true;
	}

	if (op == "effect.add") {
		String bus_name;
		if (!read_string_field(p_op, "bus", bus_name) || bus_name.strip_edges().is_empty()) {
			set_op_param_error(r_failure, "invalid_params", "effect.add needs a bus name",
					p_index, op, "bus", "non-empty string");
			return false;
		}
		bus_name = bus_name.strip_edges();
		const int bus_index = find_bus_index(r_buses, StringName(bus_name));
		if (bus_index < 0) {
			set_op_param_error(r_failure, "not_found", "audio bus does not exist",
					p_index, op, "bus", "existing bus name", bus_name, "call audio.query to list bus names");
			add_available_buses(r_failure, r_buses);
			return false;
		}
		String type;
		if (!read_string_field(p_op, "type", type) || type.strip_edges().is_empty()) {
			set_op_param_error(r_failure, "invalid_params", "effect.add needs an AudioEffect type",
					p_index, op, "type", "AudioEffect subclass");
			return false;
		}
		type = type.strip_edges();
		if (!is_audio_effect_type(type)) {
			set_op_param_error(r_failure, "invalid_params", "type is not an instantiable AudioEffect",
					p_index, op, "type", "AudioEffect subclass", type,
					"use a class such as AudioEffectReverb, AudioEffectDelay or AudioEffectEQ6");
			return false;
		}
		AudioBusState &target = r_buses.write[bus_index];
		if (target.effects.size() >= AUDIO_MAX_EFFECTS_PER_BUS) {
			set_op_param_error(r_failure, "too_large", "effect chain limit reached",
					p_index, op, "type", "at most 256 effects per bus", target.effects.size());
			return false;
		}
		bool enabled = true;
		if (p_op.has("enabled") && !read_bool_field(p_op, "enabled", enabled)) {
			set_op_param_error(r_failure, "invalid_params", "enabled must be a bool",
					p_index, op, "enabled", "bool", p_op["enabled"]);
			return false;
		}
		AudioEffectState effect;
		effect.type = StringName(type);
		effect.enabled = enabled;
		default_effect_parameters(effect.type, effect.parameters);
		if (p_op.has("properties")) {
			if (p_op["properties"].get_type() != Variant::DICTIONARY || Dictionary(p_op["properties"]).is_empty()) {
				set_op_param_error(r_failure, "invalid_params", "properties must be a non-empty object",
						p_index, op, "properties", "object of effect parameters", p_op["properties"]);
				return false;
			}
			for (const KeyValue<Variant, Variant> &kv : Dictionary(p_op["properties"])) {
				if (kv.key.get_type() != Variant::STRING) {
					set_op_param_error(r_failure, "invalid_params", "effect parameter names must be strings",
							p_index, op, "properties", "object of effect parameters", kv.key);
					return false;
				}
				const String parameter_name = String(kv.key);
				Variant normalized;
				if (!validate_effect_parameter(effect.type, parameter_name, kv.value, p_index, op, bus_name, -1,
							normalized, r_failure)) {
					return false;
				}
				effect.parameters[parameter_name] = normalized;
			}
		}
		target.effects.push_back(effect);
		r_changed = true;
		return true;
	}

	if (op == "effect.remove" || op == "effect.set" || op == "effect.move") {
		String bus_name;
		if (!read_string_field(p_op, "bus", bus_name) || bus_name.strip_edges().is_empty()) {
			set_op_param_error(r_failure, "invalid_params", "effect operation needs a bus name",
					p_index, op, "bus", "non-empty string");
			return false;
		}
		bus_name = bus_name.strip_edges();
		const int bus_index = find_bus_index(r_buses, StringName(bus_name));
		if (bus_index < 0) {
			set_op_param_error(r_failure, "not_found", "audio bus does not exist",
					p_index, op, "bus", "existing bus name", bus_name, "call audio.query to list bus names");
			add_available_buses(r_failure, r_buses);
			return false;
		}
		int effect_index = -1;
		if (!read_int_field(p_op, "effect", effect_index)) {
			set_op_param_error(r_failure, "invalid_params", "effect index must be an int",
					p_index, op, "effect", "int", p_op.has("effect") ? p_op["effect"] : Variant());
			return false;
		}
		AudioBusState &target = r_buses.write[bus_index];
		if (effect_index < 0 || effect_index >= target.effects.size()) {
			set_op_param_error(r_failure, "invalid_params", "effect index is out of range",
					p_index, op, "effect", "0..effect_count-1", effect_index);
			r_failure.data["count"] = target.effects.size();
			return false;
		}
		if (op == "effect.remove") {
			target.effects.remove_at(effect_index);
			r_changed = true;
			return true;
		}
		if (op == "effect.move") {
			int to_index = -1;
			if (!read_int_field(p_op, "to", to_index)) {
				set_op_param_error(r_failure, "invalid_params", "effect.move needs an int to index",
						p_index, op, "to", "int", p_op.has("to") ? p_op["to"] : Variant());
				return false;
			}
			if (to_index < 0 || to_index >= target.effects.size()) {
				set_op_param_error(r_failure, "invalid_params", "effect.move target index is out of range",
						p_index, op, "to", "0..effect_count-1", to_index);
				r_failure.data["count"] = target.effects.size();
				return false;
			}
			if (to_index == effect_index) {
				r_changed = false;
				return true;
			}
			const AudioEffectState moved = target.effects[effect_index];
			target.effects.remove_at(effect_index);
			target.effects.insert(to_index, moved);
			r_changed = true;
			return true;
		}
		bool has_any = false;
		bool changed = false;
		AudioEffectState &effect_state = target.effects.write[effect_index];
		if (p_op.has("enabled")) {
			has_any = true;
			bool enabled = false;
			if (!read_bool_field(p_op, "enabled", enabled)) {
				set_op_param_error(r_failure, "invalid_params", "enabled must be a bool",
						p_index, op, "enabled", "bool", p_op["enabled"]);
				return false;
			}
			if (effect_state.enabled != enabled) {
				effect_state.enabled = enabled;
				changed = true;
			}
		}
		if (p_op.has("properties")) {
			has_any = true;
			if (p_op["properties"].get_type() != Variant::DICTIONARY || Dictionary(p_op["properties"]).is_empty()) {
				set_op_param_error(r_failure, "invalid_params", "properties must be a non-empty object",
						p_index, op, "properties", "object of effect parameters", p_op["properties"]);
				return false;
			}
			for (const KeyValue<Variant, Variant> &kv : Dictionary(p_op["properties"])) {
				if (kv.key.get_type() != Variant::STRING) {
					set_op_param_error(r_failure, "invalid_params", "effect parameter names must be strings",
							p_index, op, "properties", "object of effect parameters", kv.key);
					return false;
				}
				const String parameter_name = String(kv.key);
				Variant normalized;
				if (!validate_effect_parameter(effect_state.type, parameter_name, kv.value, p_index, op, bus_name,
							effect_index, normalized, r_failure)) {
					return false;
				}
				const Variant current = effect_state.parameters.get(parameter_name, Variant());
				if (current.get_type() != normalized.get_type() || current != normalized) {
					effect_state.parameters[parameter_name] = normalized;
					changed = true;
				}
			}
		}
		if (!has_any) {
			set_op_param_error(r_failure, "invalid_params", "effect.set needs enabled or properties",
					p_index, op, "enabled", "at least one set field");
			return false;
		}
		r_changed = changed;
		return true;
	}

	Array allowed;
	allowed.push_back("bus.set");
	allowed.push_back("bus.create");
	allowed.push_back("bus.delete");
	allowed.push_back("effect.add");
	allowed.push_back("effect.remove");
	allowed.push_back("effect.set");
	allowed.push_back("effect.move");
	set_op_param_error(r_failure, "invalid_params", "unknown audio operation",
			p_index, op, "op", "one of the allowed operations", op);
	r_failure.data["allowed"] = allowed;
	return false;
}

bool apply_server_operation(AudioServer *p_server, const Dictionary &p_op, const String &p_op_name,
		int p_index, AudioOpFailure &r_failure) {
	if (p_op_name == "bus.create") {
		String name;
		read_string_field(p_op, "name", name);
		name = name.strip_edges();
		p_server->add_bus();
		const int index = p_server->get_bus_count() - 1;
		p_server->set_bus_name(index, name);
		if (String(p_server->get_bus_name(index)) != name) {
			set_op_param_error(r_failure, "conflict", "audio bus name could not be applied",
					p_index, p_op_name, "name", "unique bus name", name);
			return false;
		}
		const StringName send_name = p_server->get_bus_count() > 1 ? StringName("Master") : StringName(name);
		p_server->set_bus_send(index, send_name);
		if (p_server->get_bus_send(index) != send_name) {
			set_op_param_error(r_failure, "internal", "new audio bus send could not be applied",
					p_index, p_op_name, "send", "Master", String(send_name));
			return false;
		}
		return true;
	}

	String bus_name;
	read_string_field(p_op, "bus", bus_name);
	bus_name = bus_name.strip_edges();
	const int bus_index = p_server->get_bus_index(StringName(bus_name));
	if (bus_index < 0) {
		set_op_param_error(r_failure, "internal", "validated audio bus disappeared",
				p_index, p_op_name, "bus", "existing bus name", bus_name);
		return false;
	}

	if (p_op_name == "bus.set") {
		float volume = 0.0f;
		if (read_float_field(p_op, "volume_db", volume)) {
			p_server->set_bus_volume_db(bus_index, volume);
		}
		bool mute = false;
		if (read_bool_field(p_op, "mute", mute)) {
			p_server->set_bus_mute(bus_index, mute);
		}
		bool solo = false;
		if (read_bool_field(p_op, "solo", solo)) {
			p_server->set_bus_solo(bus_index, solo);
		}
		bool bypass = false;
		if (read_bool_field(p_op, "bypass", bypass)) {
			p_server->set_bus_bypass_effects(bus_index, bypass);
		}
		String send;
		if (read_string_field(p_op, "send", send)) {
			const StringName send_name(send.strip_edges());
			p_server->set_bus_send(bus_index, send_name);
			if (p_server->get_bus_send(bus_index) != send_name) {
				set_op_param_error(r_failure, "internal", "audio bus send could not be applied",
						p_index, p_op_name, "send", "existing bus name", send);
				return false;
			}
		}
		if (p_op.has("send_gain_db")) {
			float send_gain_db = 0.0f;
			if (!read_float_field(p_op, "send_gain_db", send_gain_db)) {
				set_op_param_error(r_failure, "internal", "send_gain_db could not be read",
						p_index, p_op_name, "send_gain_db", "number", p_op["send_gain_db"]);
				return false;
			}
			Ref<AudioEffect> gain_effect;
			for (int j = p_server->get_bus_effect_count(bus_index) - 1; j >= 0; j--) {
				Ref<AudioEffect> candidate = p_server->get_bus_effect(bus_index, j);
				if (candidate.is_valid() && candidate->get_class() == "AudioEffectAgentSendGain") {
					gain_effect = candidate;
					break;
				}
			}
			if (gain_effect.is_null()) {
				Object *raw = ClassDB::instantiate(StringName("AudioEffectAgentSendGain"));
				AudioEffect *raw_effect = Object::cast_to<AudioEffect>(raw);
				if (raw_effect == nullptr) {
					if (raw != nullptr) {
						memdelete(raw);
					}
					set_op_param_error(r_failure, "internal", "send gain effect could not be instantiated",
							p_index, p_op_name, "send_gain_db", "AudioEffectAgentSendGain", Variant());
					return false;
				}
				gain_effect = Ref<AudioEffect>(raw_effect);
				p_server->add_bus_effect(bus_index, gain_effect, -1);
			}
			gain_effect->set("gain_db", send_gain_db);
			const float applied = float(gain_effect->get("gain_db"));
			if (!Math::is_equal_approx(double(applied), double(send_gain_db))) {
				set_op_param_error(r_failure, "internal", "audio send gain could not be applied",
						p_index, p_op_name, "send_gain_db", "number", send_gain_db);
				return false;
			}
		}
		return true;
	}

	if (p_op_name == "bus.delete") {
		p_server->remove_bus(bus_index);
		return true;
	}

	if (p_op_name == "effect.add") {
		String type;
		read_string_field(p_op, "type", type);
		Object *raw = ClassDB::instantiate(StringName(type.strip_edges()));
		AudioEffect *raw_effect = Object::cast_to<AudioEffect>(raw);
		if (raw_effect == nullptr) {
			if (raw != nullptr) {
				memdelete(raw);
			}
			set_op_param_error(r_failure, "internal", "AudioEffect instantiation failed",
					p_index, p_op_name, "type", "instantiable AudioEffect", type);
			return false;
		}
		Ref<AudioEffect> effect = Ref<AudioEffect>(raw_effect);
		p_server->add_bus_effect(bus_index, effect);
		const int effect_index = p_server->get_bus_effect_count(bus_index) - 1;
		bool enabled = true;
		if (p_op.has("enabled")) {
			read_bool_field(p_op, "enabled", enabled);
		}
		if (!enabled) {
			p_server->set_bus_effect_enabled(bus_index, effect_index, false);
		}
		if (p_op.has("properties")) {
			Ref<AudioEffect> added = p_server->get_bus_effect(bus_index, effect_index);
			String apply_error;
			if (!apply_effect_parameters(added, Dictionary(p_op["properties"]), apply_error)) {
				p_server->remove_bus_effect(bus_index, effect_index);
				set_op_param_error(r_failure, "internal", "audio effect parameters could not be applied",
						p_index, p_op_name, "properties", "validated effect parameters", p_op["properties"]);
				r_failure.data["detail"] = apply_error;
				return false;
			}
		}
		return true;
	}

	int effect_index = -1;
	read_int_field(p_op, "effect", effect_index);
	if (p_op_name == "effect.remove") {
		p_server->remove_bus_effect(bus_index, effect_index);
		return true;
	}
	if (p_op_name == "effect.move") {
		int to_index = -1;
		read_int_field(p_op, "to", to_index);
		const bool enabled = p_server->is_bus_effect_enabled(bus_index, effect_index);
		Ref<AudioEffect> effect = p_server->get_bus_effect(bus_index, effect_index);
		p_server->remove_bus_effect(bus_index, effect_index);
		p_server->add_bus_effect(bus_index, effect, to_index);
		p_server->set_bus_effect_enabled(bus_index, to_index, enabled);
		return true;
	}
	if (p_op_name == "effect.set") {
		bool enabled = false;
		if (read_bool_field(p_op, "enabled", enabled)) {
			p_server->set_bus_effect_enabled(bus_index, effect_index, enabled);
		}
		if (p_op.has("properties")) {
			Ref<AudioEffect> effect = p_server->get_bus_effect(bus_index, effect_index);
			String apply_error;
			if (!apply_effect_parameters(effect, Dictionary(p_op["properties"]), apply_error)) {
				set_op_param_error(r_failure, "internal", "audio effect parameters could not be applied",
						p_index, p_op_name, "properties", "validated effect parameters", p_op["properties"]);
				r_failure.data["detail"] = apply_error;
				return false;
			}
		}
		return true;
	}

	set_op_error(r_failure, "internal", "unhandled audio operation", p_index, p_op_name);
	return false;
}

bool apply_server_operations(AudioServer *p_server, const Array &p_operations, AudioOpFailure &r_failure) {
	for (int i = 0; i < p_operations.size(); i++) {
		const Dictionary op = p_operations[i];
		const String op_name = String(op["op"]);
		if (!apply_server_operation(p_server, op, op_name, i, r_failure)) {
			return false;
		}
	}
	return true;
}

bool resolve_layout_path(ToolContext &p_ctx, const String &p_path, PathResolution &r_resolved,
		ToolResult &r_failure) {
	r_resolved = p_ctx.host->get_path_sandbox().resolve(p_path, false);
	if (!r_resolved.ok) {
		Dictionary data;
		data["path"] = p_path;
		data["reason"] = r_resolved.error_message;
		r_failure = audio_failure(r_resolved.error_code, "audio layout path is not allowed", data);
		return false;
	}
	const String extension = r_resolved.logical.get_extension().to_lower();
	if (extension != "tres" && extension != "res") {
		Dictionary data;
		data["param"] = "path";
		data["got"] = p_path;
		data["fix"] = "use a .tres or .res path, for example res://audio/default_bus_layout.tres";
		r_failure = audio_failure("invalid_params", "path must end with .tres or .res", data);
		return false;
	}
	return true;
}

String current_default_layout() {
	ProjectSettings *settings = ProjectSettings::get_singleton();
	if (settings == nullptr) {
		return String();
	}
	const Variant value = settings->get_setting("audio/buses/default_bus_layout");
	return value.get_type() == Variant::STRING ? String(value) : String();
}

ToolResult audio_layout_save(ToolContext &p_ctx, AudioServer *p_server) {
	const Dictionary &args = p_ctx.args;
	const String path = String(args["path"]);
	PathResolution resolved;
	ToolResult failure;
	if (!resolve_layout_path(p_ctx, path, resolved, failure)) {
		return failure;
	}
	const bool overwrite = args.has("overwrite") && bool(args["overwrite"]);
	const bool set_default = args.has("set_default") && bool(args["set_default"]);
	const bool exists = FileAccess::exists(resolved.absolute);
	if (exists && !overwrite) {
		Dictionary data;
		data["path"] = resolved.logical;
		data["exists"] = true;
		data["fix"] = "pass overwrite=true after confirming the replacement";
		return audio_failure("precondition_failed", "audio layout file already exists", data);
	}
	Ref<AudioBusLayout> layout = p_server->generate_bus_layout();
	if (layout.is_null()) {
		Dictionary data;
		data["path"] = resolved.logical;
		return audio_failure("internal", "AudioServer generated an empty bus layout", data);
	}
	const Array buses = bus_names(p_server);
	Dictionary data;
	data["path"] = resolved.logical;
	data["bus_count"] = buses.size();
	data["buses"] = buses;
	data["exists"] = exists;
	data["overwrite"] = overwrite;
	data["dry_run"] = p_ctx.dry_run;
	if (p_ctx.dry_run) {
		data["would_save"] = true;
		data["would_set_default"] = set_default;
		return ToolResult::success(data);
	}
	const Error save_error = ResourceSaver::save(layout, resolved.logical);
	if (save_error != OK) {
		Dictionary fail_data;
		fail_data["path"] = resolved.logical;
		fail_data["error"] = int(save_error);
		fail_data["fix"] = "check that the target directory exists and is writable";
		return audio_failure("write_failed", "audio layout could not be saved", fail_data);
	}
	data["bytes"] = int64_t(FileAccess::get_size(resolved.absolute));
	data["saved"] = true;
	data["default_updated"] = false;
	if (set_default) {
		const String key = "audio/buses/default_bus_layout";
		ProjectSettings *settings = ProjectSettings::get_singleton();
		const Variant old_default = settings->get_setting(key);
		settings->set_setting(key, resolved.logical);
		const Error settings_error = settings->save();
		if (settings_error != OK) {
			settings->set_setting(key, old_default);
			data["default_error"] = int(settings_error);
			data["fix"] = "the layout file was saved but project.godot could not be written; use set_default=false";
			return audio_failure("precondition_failed", "audio layout saved but default setting failed", data);
		}
		data["default_updated"] = true;
	}
	data["default_layout"] = current_default_layout();
	return ToolResult::success(data);
}

ToolResult audio_layout_load(ToolContext &p_ctx, AudioServer *p_server) {
	const Dictionary &args = p_ctx.args;
	const String path = String(args["path"]);
	PathResolution resolved;
	ToolResult failure;
	if (!resolve_layout_path(p_ctx, path, resolved, failure)) {
		return failure;
	}
	if (!FileAccess::exists(resolved.absolute)) {
		Dictionary data;
		data["path"] = resolved.logical;
		data["fix"] = "pass an existing AudioBusLayout file, or create one with audio.query action=save";
		return audio_failure("not_found", "audio layout file does not exist", data);
	}
	const Ref<Resource> loaded = ResourceLoader::load(resolved.logical, "AudioBusLayout");
	const Ref<AudioBusLayout> layout = loaded;
	if (layout.is_null()) {
		Dictionary data;
		data["path"] = resolved.logical;
		data["fix"] = "the file must contain an AudioBusLayout resource";
		return audio_failure("invalid_params", "file is not an AudioBusLayout", data);
	}
	const Array current_buses = bus_names(p_server);
	Dictionary data;
	data["path"] = resolved.logical;
	data["current_buses"] = current_buses;
	data["bus_count"] = current_buses.size();
	data["dry_run"] = p_ctx.dry_run;
	if (p_ctx.dry_run) {
		data["would_load"] = true;
		return ToolResult::success(data);
	}
	p_server->set_bus_layout(layout);
	const Array buses = bus_names(p_server);
	data["buses"] = buses;
	data["bus_count"] = buses.size();
	data["loaded"] = true;
	return ToolResult::success(data);
}

} // namespace

static ToolResult _audio_layout(ToolContext &p_ctx);

ToolResult tool_audio_query(ToolContext &p_ctx) {
	AudioServer *server = AudioServer::get_singleton();
	if (server == nullptr) {
		return audio_failure("unsupported", "this process has no AudioServer");
	}
	const String action = String(p_ctx.args.get("action", "query")).strip_edges().to_lower();
	if (action == "save" || action == "load") {
		return _audio_layout(p_ctx);
	}
	if (action != "query") {
		Dictionary data;
		data["param"] = "action";
		data["got"] = action;
		Array allowed;
		allowed.push_back("query");
		allowed.push_back("save");
		allowed.push_back("load");
		data["allowed"] = allowed;
		return audio_failure("invalid_params", "action must be query, save or load", data);
	}
	const bool include_effects = !p_ctx.args.has("include_effects") || bool(p_ctx.args["include_effects"]);
	const bool include_parameters = p_ctx.args.has("include_parameters") && bool(p_ctx.args["include_parameters"]);
	bool include_players = false;
	if (p_ctx.args.has("include_players")) {
		if (p_ctx.args["include_players"].get_type() != Variant::BOOL) {
			Dictionary data;
			data["param"] = "include_players";
			data["expected"] = "bool";
			data["got"] = Variant::get_type_name(p_ctx.args["include_players"].get_type());
			return audio_failure("invalid_params", "include_players must be a bool", data);
		}
		include_players = bool(p_ctx.args["include_players"]);
	}
	Array buses;
	Array warnings;
	const int bus_count = server->get_bus_count();
	for (int i = 0; i < bus_count; i++) {
		Dictionary bus;
		bus["index"] = i;
		bus["name"] = server->get_bus_name(i);
		bus["volume_db"] = server->get_bus_volume_db(i);
		bus["mute"] = server->is_bus_mute(i);
		bus["solo"] = server->is_bus_solo(i);
		bus["bypass"] = server->is_bus_bypassing_effects(i);
		bus["send"] = String(server->get_bus_send(i));
		const int effect_count = server->get_bus_effect_count(i);
		float send_gain_db = 0.0f;
		bool has_send_gain = false;
		for (int j = 0; j < effect_count; j++) {
			Ref<AudioEffect> effect = server->get_bus_effect(i, j);
			if (effect.is_valid() && effect->get_class() == "AudioEffectAgentSendGain") {
				send_gain_db = float(effect->get("gain_db"));
				has_send_gain = true;
			}
		}
		bus["send_gain_db"] = send_gain_db;
		bus["has_send_gain"] = has_send_gain;
		bus["effect_count"] = effect_count;
		bus["effects_included"] = include_effects;
		if (include_effects) {
			Array effects;
			const int effect_limit = MIN(effect_count, AUDIO_MAX_EFFECTS_RETURNED);
			for (int j = 0; j < effect_limit; j++) {
				Ref<AudioEffect> effect = server->get_bus_effect(i, j);
				Dictionary entry;
				entry["index"] = j;
				entry["type"] = effect.is_valid() ? String(effect->get_class()) : String();
				entry["enabled"] = server->is_bus_effect_enabled(i, j);
				entry["parameters_included"] = include_parameters;
				if (include_parameters) {
					Dictionary parameters;
					bool parameters_truncated = false;
					capture_effect_parameters(effect, parameters, parameters_truncated);
					entry["parameters"] = parameters;
					entry["parameter_count"] = parameters.size();
					entry["parameters_truncated"] = parameters_truncated;
				}
				effects.push_back(entry);
			}
			bus["effects"] = effects;
			bus["effects_truncated"] = effect_count > effect_limit;
			if (effect_count > effect_limit) {
				warnings.push_back(vformat("effects on bus %d truncated at %d entries", i, effect_limit));
			}
		}
		buses.push_back(bus);
	}
	Dictionary data;
	data["bus_count"] = bus_count;
	data["buses"] = buses;
	data["default_layout"] = current_default_layout();
	data["players_included"] = include_players;
	if (include_players) {
		Array players;
		bool players_truncated = false;
		ToolResult player_failure;
		if (!audio_collect_players(p_ctx, players, players_truncated, player_failure)) {
			return player_failure;
		}
		data["players"] = players;
		data["player_count"] = players.size();
		data["players_truncated"] = players_truncated;
		if (players_truncated) {
			warnings.push_back("audio player list was truncated at 128 entries");
		}
	}
	return ToolResult::success(data, warnings);
}

ToolResult tool_audio_mutate(ToolContext &p_ctx) {
	AudioServer *server = AudioServer::get_singleton();
	if (server == nullptr) {
		return audio_failure("unsupported", "this process has no AudioServer");
	}
	if (!p_ctx.args.has("operations") || p_ctx.args["operations"].get_type() != Variant::ARRAY) {
		Dictionary data;
		data["param"] = "operations";
		data["expected"] = "array";
		data["got"] = p_ctx.args.has("operations") ? Variant::get_type_name(p_ctx.args["operations"].get_type()) : "missing";
		return audio_failure("invalid_params", "audio.mutate needs operations", data);
	}
	const Array operations = p_ctx.args["operations"];
	if (operations.is_empty()) {
		Dictionary data;
		data["param"] = "operations";
		data["fix"] = "pass at least one operation";
		return audio_failure("invalid_params", "operations must not be empty", data);
	}
	if (operations.size() > AUDIO_MAX_OPERATIONS) {
		Dictionary data;
		data["limit"] = AUDIO_MAX_OPERATIONS;
		data["count"] = operations.size();
		return audio_failure("too_large", "too many audio operations", data);
	}
	for (int i = 0; i < operations.size(); i++) {
		if (operations[i].get_type() != Variant::DICTIONARY) {
			Dictionary data;
			data["operation_index"] = i;
			data["param"] = "operations";
			data["expected"] = "object";
			data["got"] = Variant::get_type_name(operations[i].get_type());
			return audio_failure("invalid_params", "each audio operation must be an object", data);
		}
	}

	Vector<AudioBusState> model;
	capture_buses(server, model);
	bool changed = false;
	for (int i = 0; i < operations.size(); i++) {
		const Dictionary op = operations[i];
		AudioOpFailure operation_failure;
		bool operation_changed = false;
		if (!apply_model_operation(op, i, model, operation_failure, operation_changed)) {
			return ToolResult::failure(operation_failure.code, operation_failure.message, operation_failure.data);
		}
		changed = changed || operation_changed;
	}

	Dictionary data;
	data["operation_count"] = operations.size();
	data["bus_count"] = model.size();
	data["buses"] = bus_names(model);
	data["effect_count"] = total_effect_count(model);
	data["changed"] = changed;
	data["dry_run"] = p_ctx.dry_run;
	data["undo_recorded"] = false;
	if (p_ctx.dry_run) {
		data["would_apply"] = true;
		return ToolResult::success(data);
	}

	if (changed) {
		Ref<AudioBusLayout> snapshot = server->generate_bus_layout();
		if (snapshot.is_null()) {
			Dictionary fail_data;
			fail_data["fix"] = "AudioServer could not produce a rollback snapshot";
			return audio_failure("internal", "could not snapshot audio bus layout", fail_data);
		}
		AudioOpFailure apply_failure;
		if (!apply_server_operations(server, operations, apply_failure)) {
			server->set_bus_layout(snapshot);
			apply_failure.data["rolled_back"] = true;
			return ToolResult::failure(apply_failure.code, apply_failure.message, apply_failure.data);
		}
	}

	Vector<AudioBusState> applied;
	capture_buses(server, applied);
	data["bus_count"] = applied.size();
	data["buses"] = bus_names(applied);
	data["effect_count"] = total_effect_count(applied);
	data["applied"] = true;
	return ToolResult::success(data);
}

static ToolResult _audio_layout(ToolContext &p_ctx) {
	AudioServer *server = AudioServer::get_singleton();
	if (server == nullptr) {
		return audio_failure("unsupported", "this process has no AudioServer");
	}
	String action;
	if (!read_string_field(p_ctx.args, "action", action) || action.strip_edges().is_empty()) {
		Dictionary data;
		data["param"] = "action";
		data["expected"] = "save or load";
		return audio_failure("invalid_params", "audio.query needs an action for layout save/load", data);
	}
	action = action.strip_edges();
	if (!p_ctx.args.has("path") || p_ctx.args["path"].get_type() != Variant::STRING) {
		Dictionary data;
		data["param"] = "path";
		data["expected"] = "string ending with .tres or .res";
		return audio_failure("invalid_params", "audio layout needs a path", data);
	}
	if (action != "save" && action != "load") {
		Dictionary data;
		data["param"] = "action";
		data["got"] = action;
		Array allowed;
		allowed.push_back("save");
		allowed.push_back("load");
		data["allowed"] = allowed;
		return audio_failure("invalid_params", "unknown audio.query layout action", data);
	}
	if (!p_ctx.dry_run && !p_ctx.confirmed) {
		Dictionary data;
		data["path"] = p_ctx.args["path"];
		data["action"] = action;
		data["confirm_request"] = vformat("audio layout %s %s", action, String(p_ctx.args["path"]));
		data["fix"] = "retry with the confirm_token returned by this response";
		return audio_failure("confirmation_required", "audio layout changes require confirmation", data);
	}
	if (action == "save") {
		return audio_layout_save(p_ctx, server);
	}
	if (action == "load") {
		return audio_layout_load(p_ctx, server);
	}
	return audio_failure("internal_error", "unreachable audio layout action");
}

} // namespace agent
