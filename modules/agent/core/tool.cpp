/**************************************************************************/
/*  tool.cpp                                                              */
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

#include "core/tool.h"

#include "core/capability.h"
#include "core/error/error_macros.h"
#include "core/io/json.h"
#include "core/os/os.h"
#include "core/session.h"
#include "core/string/print_string.h"
#include "core/templates/hash_set.h"

namespace agent {

bool ToolContext::is_cancelled() const {
	return cancel != nullptr && cancel->is_cancelled();
}

bool ToolContext::is_past_deadline() const {
	return deadline_ms != 0 && OS::get_singleton()->get_ticks_msec() >= deadline_ms;
}

String param_type_name(ParamType p_type) {
	switch (p_type) {
		case ParamType::STRING:
			return "string";
		case ParamType::BOOL:
			return "bool";
		case ParamType::INT:
			return "int";
		case ParamType::FLOAT:
			return "float";
		case ParamType::ARRAY:
			return "array";
		case ParamType::ARRAY_STRING:
			return "array<string>";
		case ParamType::OBJECT:
			return "object";
		case ParamType::ANY:
			return "any";
	}
	return "unknown";
}

void append_param_json_schema(const Array &p_params, Dictionary &r_properties, Array &r_required,
		bool p_default_description_to_name) {
	for (int i = 0; i < p_params.size(); i++) {
		if (p_params[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary param = p_params[i];
		const String name = String(param.get("name", ""));
		if (name.is_empty()) {
			continue;
		}
		Dictionary property;
		const String type = String(param.get("type", "string"));
		if (type == "bool") {
			property["type"] = "boolean";
		} else if (type == "int") {
			property["type"] = "integer";
			if (param.has("min")) {
				property["minimum"] = param["min"];
			}
			if (param.has("max")) {
				property["maximum"] = param["max"];
			}
		} else if (type == "number") {
			property["type"] = "number";
		} else if (type == "array" || type == "array_string") {
			property["type"] = "array";
			if (type == "array_string") {
				Dictionary items;
				items["type"] = "string";
				property["items"] = items;
			}
		} else if (type == "object") {
			property["type"] = "object";
		} else {
			property["type"] = "string";
		}
		const String description = String(param.get("description", ""));
		if (!description.is_empty()) {
			property["description"] = description;
		} else if (p_default_description_to_name) {
			property["description"] = name;
		}
		if (param.has("enum")) {
			property["enum"] = param["enum"];
		}
		r_properties[name] = property;
		if (bool(param.get("required", false))) {
			r_required.push_back(name);
		}
	}
}

static bool coerce_integer(const Variant &p_value, int64_t &r_out) {
	switch (p_value.get_type()) {
		case Variant::INT:
			r_out = int64_t(p_value);
			return true;
		case Variant::FLOAT: {
			const double d = double(p_value);
			if (!Math::is_finite(d) || d != Math::floor(d)) {
				return false;
			}
			if (d < -9007199254740992.0 || d > 9007199254740992.0) {
				return false;
			}
			r_out = int64_t(d);
			return true;
		}
		default:
			return false;
	}
}

bool variant_matches(ParamType p_type, const Variant &p_value) {
	switch (p_type) {
		case ParamType::STRING:
			return p_value.get_type() == Variant::STRING;
		case ParamType::BOOL:
			return p_value.get_type() == Variant::BOOL;
		case ParamType::INT:
			return p_value.get_type() == Variant::INT;
		case ParamType::FLOAT:
			return (p_value.get_type() == Variant::INT || p_value.get_type() == Variant::FLOAT) && Math::is_finite(double(p_value));
		case ParamType::ARRAY:
			return p_value.get_type() == Variant::ARRAY;
		case ParamType::ARRAY_STRING: {
			if (p_value.get_type() == Variant::PACKED_STRING_ARRAY || p_value.get_type() == Variant::STRING) {
				return true;
			}
			if (p_value.get_type() != Variant::ARRAY) {
				return false;
			}
			const Array a = p_value;
			for (int i = 0; i < a.size(); i++) {
				if (a[i].get_type() != Variant::STRING) {
					return false;
				}
			}
			return true;
		}
		case ParamType::OBJECT:
			return p_value.get_type() == Variant::DICTIONARY;
	}
	return false;
}

Variant normalize_json_value(const Variant &p_value) {
	switch (p_value.get_type()) {
		case Variant::FLOAT: {
			int64_t iv = 0;
			if (coerce_integer(p_value, iv)) {
				return iv;
			}
			return p_value;
		}
		case Variant::ARRAY: {
			Array out;
			const Array in = p_value;
			for (int i = 0; i < in.size(); i++) {
				out.push_back(normalize_json_value(in[i]));
			}
			return out;
		}
		case Variant::DICTIONARY: {
			Dictionary out;
			const Dictionary in = p_value;
			const Array keys = in.keys();
			for (int i = 0; i < keys.size(); i++) {
				out[keys[i]] = normalize_json_value(in[keys[i]]);
			}
			return out;
		}
		default:
			return p_value;
	}
}

void ToolRegistry::add(const ToolDef &p_def) {
	if (p_def.name == StringName() || (p_def.fn == nullptr && !p_def.handler) || p_def.capability.is_empty()) {
		ERR_PRINT("agent: refusing incomplete tool definition");
		return;
	}
	if (!CapabilitySet::valid_name(p_def.capability)) {
		ERR_PRINT(vformat("agent: tool '%s' declares unknown capability '%s'", String(p_def.name), p_def.capability));
		return;
	}
	if (CapabilitySet::tier_rank(p_def.tier) == 0) {
		ERR_PRINT(vformat("agent: tool '%s' declares unknown tier '%s'", String(p_def.name), p_def.tier));
		return;
	}
	HashSet<String>
		requires;
	for (int i = 0; i < p_def.requires.size(); i++) {
		const String &required = p_def.
									 requires[
											 i];
		if (!CapabilitySet::valid_name(required)) {
			ERR_PRINT(vformat("agent: tool '%s' requires unknown capability '%s'", String(p_def.name), required));
			return;
		}
		if (required == p_def.capability || requires.has(required)) {
			ERR_PRINT(vformat("agent: tool '%s' has a duplicate or self requirement '%s'", String(p_def.name), required));
			return;
		}
		requires.insert(required);
	}
	if (index.has(p_def.name)) {
		ERR_PRINT(vformat("agent: duplicate tool definition '%s'", String(p_def.name)));
		return;
	}
	index[p_def.name] = defs.size();
	defs.push_back(p_def);
}

bool ToolRegistry::set_summary(const StringName &p_name, const String &p_summary) {
	const HashMap<StringName, int>::Iterator it = index.find(p_name);
	if (it == index.end()) {
		return false;
	}
	defs.write[it->value].summary = p_summary;
	return true;
}

void ToolRegistry::remove_prefix(const String &p_prefix) {
	if (p_prefix.is_empty()) {
		return;
	}
	Vector<ToolDef> kept;
	kept.reserve(defs.size());
	index.clear();
	for (int i = 0; i < defs.size(); i++) {
		if (String(defs[i].name).begins_with(p_prefix)) {
			continue;
		}
		index[defs[i].name] = kept.size();
		kept.push_back(defs[i]);
	}
	defs = kept;
}

const ToolDef *ToolRegistry::find(const StringName &p_name) const {
	HashMap<StringName, int>::ConstIterator it = index.find(p_name);
	if (!it) {
		return nullptr;
	}
	return &defs[it->value];
}

void ToolRegistry::list_sorted(LocalVector<const ToolDef *> &r_out) const {
	r_out.clear();
	for (int i = 0; i < defs.size(); i++) {
		const ToolDef *item = &defs[i];
		int j = int(r_out.size()) - 1;
		while (j >= 0) {
			if (!(String(item->name) < String(r_out[j]->name))) {
				break;
			}
			j--;
		}
		r_out.insert(j + 1, item);
	}
}

bool ToolRegistry::validate_args(const ToolDef &p_def, const Dictionary &p_args, Dictionary &r_out, String &r_param, String &r_expected, String &r_got, String &r_reason) const {
	r_out = p_args.duplicate();
	r_param = String();
	r_expected = String();
	r_got = String();
	r_reason = String();
	if (p_def.passthrough_args) {
		return true;
	}

	// Linear scan instead of allocating a HashSet on every call: tools expose at
	// most a handful of params, and validate_args runs for every tool call.
	const Array keys = p_args.keys();
	for (int i = 0; i < keys.size(); i++) {
		const String key = keys[i];
		bool known = false;
		for (int j = 0; j < p_def.params.size(); j++) {
			if (String(p_def.params[j].name) == key) {
				known = true;
				break;
			}
		}
		if (!known) {
			r_param = key;
			r_expected = "known argument";
			r_got = key;
			r_reason = "unknown argument";
			return false;
		}
	}

	for (int i = 0; i < p_def.params.size(); i++) {
		const ParamSpec &spec = p_def.params[i];
		const String key = spec.name;
		bool present = p_args.has(key);
		if (present && p_args[key].get_type() == Variant::NIL) {
			present = false;
			r_out.erase(key);
		}
		if (!present) {
			if (spec.required) {
				r_param = key;
				r_expected = param_type_name(spec.type);
				r_got = "missing";
				r_reason = "missing required argument";
				return false;
			}
			if (spec.has_default) {
				r_out[key] = spec.default_value;
			}
			continue;
		}
		const Variant value = p_args[key];
		if (spec.type == ParamType::ANY) {
			r_out[key] = value;
			continue;
		}
		if (spec.type == ParamType::INT) {
			int64_t iv = 0;
			if (!coerce_integer(value, iv)) {
				r_param = key;
				r_expected = "integer";
				r_got = Variant::get_type_name(value.get_type());
				r_reason = "expected integer";
				return false;
			}
			if (iv < spec.min_value || iv > spec.max_value) {
				r_param = key;
				r_expected = "int in [" + itos(spec.min_value) + ", " + itos(spec.max_value) + "]";
				r_got = itos(iv);
				r_reason = "integer outside allowed range";
				return false;
			}
			r_out[key] = iv;
			continue;
		}
		if (spec.type == ParamType::FLOAT) {
			const double dv = double(value);
			if ((value.get_type() != Variant::INT && value.get_type() != Variant::FLOAT) || !Math::is_finite(dv)) {
				r_param = key;
				r_expected = "number";
				r_got = Variant::get_type_name(value.get_type());
				r_reason = "expected number";
				return false;
			}
			r_out[key] = dv;
			continue;
		}
		if (!variant_matches(spec.type, value)) {
			r_param = key;
			r_expected = param_type_name(spec.type);
			r_got = Variant::get_type_name(value.get_type());
			r_reason = "expected " + r_expected + ", got " + r_got;
			return false;
		}
		if (spec.type == ParamType::STRING && !spec.enum_values.is_empty()) {
			const String text = value;
			bool allowed = false;
			String allowed_text;
			for (int j = 0; j < spec.enum_values.size(); j++) {
				if (spec.enum_values[j] == text) {
					allowed = true;
					break;
				}
				if (!allowed_text.is_empty()) {
					allowed_text += ", ";
				}
				allowed_text += spec.enum_values[j];
			}
			if (!allowed) {
				r_param = key;
				r_expected = "one of: " + allowed_text;
				r_got = text;
				r_reason = "value not in enum";
				return false;
			}
		}
		if (spec.type == ParamType::ARRAY_STRING) {
			Array normalized;
			if (value.get_type() == Variant::PACKED_STRING_ARRAY) {
				const PackedStringArray packed = value;
				for (int j = 0; j < packed.size(); j++) {
					normalized.push_back(packed[j]);
				}
			} else if (value.get_type() == Variant::STRING) {
				normalized.push_back(value);
			} else {
				const Array arr = value;
				for (int j = 0; j < arr.size(); j++) {
					normalized.push_back(arr[j]);
				}
			}
			r_out[key] = normalized;
		}
	}
	return true;
}

static String _digest_value(const Variant &p_value) {
	switch (p_value.get_type()) {
		case Variant::NIL:
			return "n";
		case Variant::BOOL:
			return bool(p_value) ? "b1" : "b0";
		case Variant::INT:
			return "i" + itos(int64_t(p_value));
		case Variant::FLOAT: {
			int64_t iv = 0;
			if (coerce_integer(p_value, iv)) {
				return "i" + itos(iv);
			}
			return "f" + String::num(double(p_value), 17);
		}
		case Variant::STRING: {
			const String text = p_value;
			if (text.length() <= 4096) {
				return "s" + itos(text.length()) + ":" + text;
			}
			return "s" + itos(text.length()) + ":" + text.sha256_text();
		}
		case Variant::ARRAY: {
			const Array array = p_value;
			String out = "a" + itos(array.size()) + "[";
			for (int i = 0; i < array.size(); i++) {
				out += _digest_value(array[i]);
				out += "|";
			}
			out += "]";
			return out;
		}
		case Variant::DICTIONARY: {
			const Dictionary dict = p_value;
			Array keys = dict.keys();
			keys.sort();
			String out = "d" + itos(keys.size()) + "{";
			for (int i = 0; i < keys.size(); i++) {
				out += _digest_value(keys[i]);
				out += ":";
				out += _digest_value(dict[keys[i]]);
				out += "|";
			}
			out += "}";
			return out;
		}
		default:
			return "x" + JSON::stringify(p_value);
	}
}

String args_digest(const Dictionary &p_args) {
	// Hash large string arguments by their own SHA-256. Stringifying the whole
	// dictionary as JSON would copy a 1 MB patch several times just to fingerprint
	// it; the canonical form below keeps the digest stable and collision-resistant.
	return _digest_value(p_args).sha256_text();
}

bool tool_visible(const CapabilitySet &p_capabilities, int p_max_tier, const ToolDef &p_def, bool p_editor_mode) {
	if (p_def.editor_only && !p_editor_mode) {
		return false;
	}
	if (p_max_tier < CapabilitySet::tier_rank(p_def.tier)) {
		return false;
	}
	if (!p_capabilities.has_name(p_def.capability)) {
		return false;
	}
	return p_capabilities.has_all(p_def.requires);
}

} // namespace agent
