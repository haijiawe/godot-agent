#include "core/tool.h"

#include "core/error/error_macros.h"
#include "core/string/print_string.h"
#include "core/templates/hash_set.h"

namespace agent {

String param_type_name(ParamType p_type) {
	switch (p_type) {
		case ParamType::STRING:
			return "string";
		case ParamType::BOOL:
			return "bool";
		case ParamType::INT:
			return "int";
		case ParamType::ARRAY_STRING:
			return "array<string>";
		case ParamType::OBJECT:
			return "object";
	}
	return "unknown";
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
		case ParamType::ARRAY_STRING: {
			if (p_value.get_type() == Variant::PACKED_STRING_ARRAY) {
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
	if (p_def.name == StringName() || p_def.fn == nullptr || p_def.capability.is_empty()) {
		ERR_PRINT("agent: refusing incomplete tool definition");
		return;
	}
	if (index.has(p_def.name)) {
		ERR_PRINT(vformat("agent: duplicate tool definition '%s'", String(p_def.name)));
		return;
	}
	index[p_def.name] = defs.size();
	defs.push_back(p_def);
}

const ToolDef *ToolRegistry::find(const StringName &p_name) const {
	HashMap<StringName, int>::ConstIterator it = index.find(p_name);
	if (!it) {
		return nullptr;
	}
	return &defs[it->value];
}

bool ToolRegistry::has(const StringName &p_name) const {
	return index.has(p_name);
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

bool ToolRegistry::validate_args(const ToolDef &p_def, const Dictionary &p_args, Dictionary &r_out, String &r_param, String &r_reason) const {
	r_out = p_args.duplicate();
	r_param = String();
	r_reason = String();

	HashSet<String> known;
	for (int i = 0; i < p_def.params.size(); i++) {
		known.insert(String(p_def.params[i].name));
	}
	const Array keys = p_args.keys();
	for (int i = 0; i < keys.size(); i++) {
		const String key = keys[i];
		if (!known.has(key)) {
			r_param = key;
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
				r_reason = "missing required argument";
				return false;
			}
			if (spec.has_default) {
				r_out[key] = spec.default_value;
			}
			continue;
		}
		const Variant value = p_args[key];
		if (!variant_matches(spec.type, value)) {
			r_param = key;
			r_reason = "expected " + param_type_name(spec.type) + ", got " + Variant::get_type_name(value.get_type());
			return false;
		}
		if (spec.type == ParamType::INT) {
			int64_t iv = 0;
			if (!coerce_integer(value, iv) || iv < spec.min_value || iv > spec.max_value) {
				r_param = key;
				r_reason = "integer outside allowed range";
				return false;
			}
			r_out[key] = iv;
		} else if (spec.type == ParamType::ARRAY_STRING) {
			Array normalized;
			if (value.get_type() == Variant::PACKED_STRING_ARRAY) {
				const PackedStringArray packed = value;
				for (int j = 0; j < packed.size(); j++) {
					normalized.push_back(packed[j]);
				}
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

} // namespace agent
