#include "core/object_inspect_util.h"

#include "core/math/math_funcs.h"
#include "core/object/class_db.h"

namespace agent {

bool find_object_property(Object *p_object, const String &p_name, PropertyInfo &r_info) {
	List<PropertyInfo> properties;
	p_object->get_property_list(&properties);
	for (const PropertyInfo &pi : properties) {
		if (pi.usage & (PROPERTY_USAGE_GROUP | PROPERTY_USAGE_CATEGORY | PROPERTY_USAGE_SUBGROUP)) {
			continue;
		}
		if (String(pi.name) == p_name) {
			r_info = pi;
			return true;
		}
	}
	return false;
}

bool find_class_property(const StringName &p_class, const String &p_name, PropertyInfo &r_info) {
	List<PropertyInfo> properties;
	ClassDB::get_property_list(p_class, &properties, false);
	for (const PropertyInfo &pi : properties) {
		if (pi.usage & (PROPERTY_USAGE_GROUP | PROPERTY_USAGE_CATEGORY | PROPERTY_USAGE_SUBGROUP)) {
			continue;
		}
		if (String(pi.name) == p_name) {
			r_info = pi;
			return true;
		}
	}
	return false;
}

bool object_matches_property(const Object *p_object, const PropertyInfo &p_info) {
	if (p_object == nullptr) {
		return false;
	}
	if (!p_info.class_name.is_empty() && !p_object->is_class(p_info.class_name)) {
		return false;
	}
	if (p_info.hint == PROPERTY_HINT_RESOURCE_TYPE && !p_info.hint_string.is_empty()) {
		const Vector<String> parts = p_info.hint_string.split(",");
		for (const String &part : parts) {
			const String name = part.strip_edges();
			if (!name.is_empty() && p_object->is_class(name)) {
				return true;
			}
		}
		return false;
	}
	return true;
}

bool parse_property_range_hint(const PropertyInfo &p_info, double &r_min, double &r_max,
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

Array property_args_array(const Vector<PropertyInfo> &p_args) {
	Array out;
	for (const PropertyInfo &pi : p_args) {
		Dictionary arg;
		arg["name"] = String(pi.name);
		arg["type"] = Variant::get_type_name(pi.type);
		out.push_back(arg);
	}
	return out;
}

Dictionary method_info_dict(const MethodInfo &p_info) {
	Dictionary method;
	method["name"] = String(p_info.name);
	method["return_type"] = Variant::get_type_name(p_info.return_val.type);
	method["args"] = property_args_array(p_info.arguments);
	method["default_args"] = p_info.default_arguments;
	method["flags"] = int64_t(p_info.flags);
	return method;
}

bool method_is_read_only(const String &p_method) {
	if (p_method == "get_class" || p_method == "get_instance_id" || p_method == "get_path" ||
			p_method == "get_name" || p_method == "get_scene_file_path" || p_method == "is_inside_tree" ||
			p_method == "is_node_ready" || p_method == "has_method" || p_method == "has_signal") {
		return true;
	}
	return p_method.begins_with("get_") || p_method.begins_with("is_") ||
			p_method.begins_with("has_") || p_method.begins_with("can_") ||
			p_method.begins_with("find_") || p_method.begins_with("to_") ||
			p_method.begins_with("validate_");
}

bool method_name_is_blocked(const String &p_method, bool p_full_access) {
	if (p_full_access) {
		return false;
	}
	static const char *blocked[] = {
		"free", "queue_free", "call_deferred", "set_deferred", "add_child", "add_sibling",
		"remove_child", "reparent", "set_owner", "set_scene_file_path", "change_scene_to_file",
		"change_scene_to_packed", "quit"
	};
	for (const char *name : blocked) {
		if (p_method == name) {
			return true;
		}
	}
	return false;
}

} // namespace agent