#include "resource/resource_value.h"

#include "core/io/resource_loader.h"
#include "core/math/color.h"
#include "core/math/math_funcs.h"
#include "core/math/rect2.h"
#include "core/math/vector2.h"
#include "core/math/vector3.h"
#include "core/math/vector4.h"
#include "core/object/class_db.h"
#include "core/variant/variant.h"

namespace agent {
namespace resource_value {

namespace {

bool _to_double(const Variant &p_value, double &r_out) {
	if (p_value.get_type() == Variant::INT) {
		r_out = double(int64_t(p_value));
		return true;
	}
	if (p_value.get_type() == Variant::FLOAT) {
		r_out = double(p_value);
		return Math::is_finite(r_out);
	}
	return false;
}

bool _to_int(const Variant &p_value, int64_t &r_out) {
	double d = 0.0;
	if (!_to_double(p_value, d) || d != Math::floor(d) || d < -9223372036854775808.0 || d > 9223372036854775807.0) {
		return false;
	}
	r_out = int64_t(d);
	return true;
}

bool _numbers(const Variant &p_value, int p_count, double *r_values) {
	if (p_value.get_type() != Variant::ARRAY) {
		return false;
	}
	const Array values = p_value;
	if (values.size() != p_count) {
		return false;
	}
	for (int i = 0; i < p_count; i++) {
		if (!_to_double(values[i], r_values[i])) {
			return false;
		}
	}
	return true;
}

bool _resource_type_matches(Resource *p_resource, const PropertyInfo &p_info) {
	if (p_resource == nullptr) {
		return false;
	}
	if (p_info.hint != PROPERTY_HINT_RESOURCE_TYPE || p_info.hint_string.is_empty()) {
		return true;
	}
	const PackedStringArray types = p_info.hint_string.split(",", false);
	if (types.is_empty()) {
		return true;
	}
	for (int i = 0; i < types.size(); i++) {
		const String type = types[i].strip_edges();
		if (!type.is_empty() && p_resource->is_class(type)) {
			return true;
		}
	}
	return false;
}

} // namespace

bool find_property(Resource *p_resource, const String &p_name, PropertyInfo &r_info) {
	if (p_resource == nullptr) {
		return false;
	}
	List<PropertyInfo> properties;
	p_resource->get_property_list(&properties);
	for (const PropertyInfo &pi : properties) {
		if ((pi.usage & PROPERTY_USAGE_CATEGORY) || (pi.usage & PROPERTY_USAGE_GROUP)) {
			continue;
		}
		if (String(pi.name) == p_name) {
			r_info = pi;
			return true;
		}
	}
	return false;
}

Variant sanitize(const Variant &p_value, ResourceStore &p_store, const String &p_session, Array &r_warnings, int p_depth) {
	if (p_depth > 4) {
		r_warnings.push_back("value nesting exceeded 4 levels");
		return Variant();
	}
	switch (p_value.get_type()) {
		case Variant::NIL:
		case Variant::BOOL:
		case Variant::INT:
		case Variant::FLOAT:
		case Variant::STRING:
			return p_value;
		case Variant::STRING_NAME:
			return String(p_value);
		case Variant::NODE_PATH:
			return String(p_value);
		case Variant::VECTOR2: {
			const Vector2 v = p_value;
			return Array{ v.x, v.y };
		}
		case Variant::VECTOR2I: {
			const Vector2i v = p_value;
			return Array{ v.x, v.y };
		}
		case Variant::VECTOR3: {
			const Vector3 v = p_value;
			return Array{ v.x, v.y, v.z };
		}
		case Variant::VECTOR3I: {
			const Vector3i v = p_value;
			return Array{ v.x, v.y, v.z };
		}
		case Variant::VECTOR4: {
			const Vector4 v = p_value;
			return Array{ v.x, v.y, v.z, v.w };
		}
		case Variant::COLOR: {
			const Color c = p_value;
			return Array{ c.r, c.g, c.b, c.a };
		}
		case Variant::RECT2: {
			const Rect2 r = p_value;
			return Array{ r.position.x, r.position.y, r.size.x, r.size.y };
		}
		case Variant::OBJECT: {
			Object *object = p_value;
			if (object == nullptr) {
				return Variant();
			}
			Dictionary out;
			out["type"] = object->get_class();
			Resource *resource = Object::cast_to<Resource>(object);
			if (resource != nullptr) {
				if (!resource->get_path().is_empty()) {
					out["path"] = resource->get_path();
				}
				const int handle = p_store.handle_for(resource, p_session);
				if (handle > 0) {
					out["handle"] = handle;
				}
			}
			return out;
		}
		case Variant::ARRAY: {
			const Array values = p_value;
			Array out;
			for (int i = 0; i < values.size(); i++) {
				out.push_back(sanitize(values[i], p_store, p_session, r_warnings, p_depth + 1));
			}
			return out;
		}
		case Variant::DICTIONARY: {
			const Dictionary values = p_value;
			Dictionary out;
			const Array keys = values.keys();
			for (int i = 0; i < keys.size(); i++) {
				out[keys[i]] = sanitize(values[keys[i]], p_store, p_session, r_warnings, p_depth + 1);
			}
			return out;
		}
		default:
			r_warnings.push_back(vformat("property value of type %s was represented as text", Variant::get_type_name(p_value.get_type())));
			return String(p_value);
	}
}

bool coerce(const Variant &p_value, const PropertyInfo &p_info, ResourceStore &p_store, const String &p_session,
		Variant &r_out, String &r_expected, String &r_got, String &r_code) {
	r_expected = Variant::get_type_name(p_info.type);
	r_got = Variant::get_type_name(p_value.get_type());
	r_code = "invalid_params";
	if (p_info.type == Variant::OBJECT) {
		if (p_info.hint == PROPERTY_HINT_RESOURCE_TYPE && !p_info.hint_string.is_empty()) {
			r_expected = p_info.hint_string;
		} else {
			r_expected = "object reference";
		}
		if (p_value.get_type() == Variant::NIL) {
			r_out = Variant();
			return true;
		}
		if (p_value.get_type() == Variant::OBJECT) {
			Object *object = p_value;
			Resource *resource = Object::cast_to<Resource>(object);
			if (resource == nullptr) {
				r_expected = "resource handle";
				r_got = object != nullptr ? object->get_class() : "null";
				return false;
			}
			if (!_resource_type_matches(resource, p_info)) {
				r_got = resource->get_class();
				return false;
			}
			r_out = Variant(object);
			return true;
		}
		int handle = 0;
		String path;
		if (p_value.get_type() == Variant::INT) {
			handle = int(int64_t(p_value));
		} else if (p_value.get_type() == Variant::STRING) {
			path = String(p_value).strip_edges();
		} else if (p_value.get_type() == Variant::DICTIONARY) {
			const Dictionary value = p_value;
			if (value.has("handle") && value["handle"].get_type() == Variant::INT) {
				handle = int(int64_t(value["handle"]));
			} else if (value.has("path") && value["path"].get_type() == Variant::STRING) {
				path = String(value["path"]).strip_edges();
			}
		}
		if (handle <= 0 && path.is_empty()) {
			r_expected = "{\"handle\": <resource handle>}, {\"path\": \"res://...\"} or null";
			r_got = "missing handle or path";
			return false;
		}
		if (!path.is_empty()) {
			if (path.contains("..") || (!path.begins_with("res://") && !path.begins_with("user://"))) {
				r_expected = "res:// or user:// resource path without '..'";
				r_got = path;
				return false;
			}
			Ref<Resource> loaded = ResourceLoader::load(path);
			if (loaded.is_null()) {
				r_code = "not_found";
				r_expected = "existing resource path";
				r_got = path;
				return false;
			}
			if (!_resource_type_matches(loaded.ptr(), p_info)) {
				r_got = loaded->get_class();
				return false;
			}
			r_out = loaded;
			return true;
		}
		ResourceHandleStatus status = ResourceHandleStatus::UNKNOWN;
		Resource *resource = p_store.resolve(handle, p_session, status);
		if (status != ResourceHandleStatus::OK || resource == nullptr) {
			r_code = "not_found";
			r_expected = "live resource handle";
			r_got = status == ResourceHandleStatus::STALE ? "stale handle" : "unknown handle";
			return false;
		}
		if (!_resource_type_matches(resource, p_info)) {
			r_got = resource->get_class();
			return false;
		}
		r_out = Variant(resource);
		return true;
	}

	if (p_value.get_type() == Variant::NIL) {
		if (p_info.type == Variant::ARRAY || p_info.type == Variant::DICTIONARY) {
			r_out = Variant();
			return true;
		}
		return false;
	}

	switch (p_info.type) {
		case Variant::NIL:
			r_out = p_value;
			return true;
		case Variant::BOOL:
			if (p_value.get_type() == Variant::BOOL) {
				r_out = p_value;
				return true;
			}
			return false;
		case Variant::INT: {
			int64_t value = 0;
			if (!_to_int(p_value, value)) {
				return false;
			}
			r_out = value;
			return true;
		}
		case Variant::FLOAT: {
			double value = 0.0;
			if (!_to_double(p_value, value)) {
				return false;
			}
			r_out = value;
			return true;
		}
		case Variant::STRING:
			if (p_value.get_type() == Variant::STRING) {
				r_out = p_value;
				return true;
			}
			return false;
		case Variant::STRING_NAME:
			if (p_value.get_type() == Variant::STRING || p_value.get_type() == Variant::STRING_NAME) {
				r_out = StringName(String(p_value));
				return true;
			}
			return false;
		case Variant::NODE_PATH:
			if (p_value.get_type() == Variant::STRING || p_value.get_type() == Variant::NODE_PATH) {
				r_out = NodePath(String(p_value));
				return true;
			}
			return false;
		case Variant::VECTOR2: {
			double v[2];
			if (!_numbers(p_value, 2, v)) {
				return false;
			}
			r_out = Vector2((float)v[0], (float)v[1]);
			return true;
		}
		case Variant::VECTOR2I: {
			double v[2];
			if (!_numbers(p_value, 2, v) || v[0] != Math::floor(v[0]) || v[1] != Math::floor(v[1])) {
				return false;
			}
			r_out = Vector2i((int)v[0], (int)v[1]);
			return true;
		}
		case Variant::VECTOR3: {
			double v[3];
			if (!_numbers(p_value, 3, v)) {
				return false;
			}
			r_out = Vector3((float)v[0], (float)v[1], (float)v[2]);
			return true;
		}
		case Variant::VECTOR3I: {
			double v[3];
			if (!_numbers(p_value, 3, v) || v[0] != Math::floor(v[0]) || v[1] != Math::floor(v[1]) || v[2] != Math::floor(v[2])) {
				return false;
			}
			r_out = Vector3i((int)v[0], (int)v[1], (int)v[2]);
			return true;
		}
		case Variant::VECTOR4: {
			double v[4];
			if (!_numbers(p_value, 4, v)) {
				return false;
			}
			r_out = Vector4((float)v[0], (float)v[1], (float)v[2], (float)v[3]);
			return true;
		}
		case Variant::COLOR: {
			if (p_value.get_type() == Variant::STRING) {
				const String text = p_value;
				if (!Color::html_is_valid(text)) {
					return false;
				}
				r_out = Color::html(text);
				return true;
			}
			double v[4] = { 1.0, 1.0, 1.0, 1.0 };
			if (p_value.get_type() != Variant::ARRAY) {
				return false;
			}
			const Array values = p_value;
			if (values.size() != 3 && values.size() != 4) {
				return false;
			}
			for (int i = 0; i < values.size(); i++) {
				if (!_to_double(values[i], v[i])) {
					return false;
				}
			}
			r_out = Color((float)v[0], (float)v[1], (float)v[2], (float)v[3]);
			return true;
		}
		case Variant::RECT2: {
			double v[4];
			if (!_numbers(p_value, 4, v)) {
				return false;
			}
			r_out = Rect2((float)v[0], (float)v[1], (float)v[2], (float)v[3]);
			return true;
		}
		case Variant::ARRAY:
			if (p_value.get_type() == Variant::ARRAY) {
				r_out = p_value;
				return true;
			}
			return false;
		case Variant::DICTIONARY:
			if (p_value.get_type() == Variant::DICTIONARY) {
				r_out = p_value;
				return true;
			}
			return false;
		default:
			if (p_value.get_type() == p_info.type) {
				r_out = p_value;
				return true;
			}
			return false;
	}
}

} // namespace resource_value
} // namespace agent
