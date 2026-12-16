#include "core/variant_json_util.h"

#include "core/math/color.h"
#include "core/math/rect2.h"
#include "core/math/vector2.h"
#include "core/math/vector3.h"
#include "core/math/vector4.h"

namespace agent {

bool variant_to_json_array(const Variant &p_value, Variant &r_out) {
	switch (p_value.get_type()) {
		case Variant::VECTOR2: {
			const Vector2 v = p_value;
			r_out = Array{ v.x, v.y };
			return true;
		}
		case Variant::VECTOR2I: {
			const Vector2i v = p_value;
			r_out = Array{ v.x, v.y };
			return true;
		}
		case Variant::VECTOR3: {
			const Vector3 v = p_value;
			r_out = Array{ v.x, v.y, v.z };
			return true;
		}
		case Variant::VECTOR3I: {
			const Vector3i v = p_value;
			r_out = Array{ v.x, v.y, v.z };
			return true;
		}
		case Variant::VECTOR4: {
			const Vector4 v = p_value;
			r_out = Array{ v.x, v.y, v.z, v.w };
			return true;
		}
		case Variant::COLOR: {
			const Color c = p_value;
			r_out = Array{ c.r, c.g, c.b, c.a };
			return true;
		}
		case Variant::RECT2: {
			const Rect2 r = p_value;
			r_out = Array{ r.position.x, r.position.y, r.size.x, r.size.y };
			return true;
		}
		default:
			return false;
	}
}

bool sanitize_simple_value(const Variant &p_value, int p_depth, Array &r_warnings, Variant &r_out) {
	if (p_depth > 4) {
		r_warnings.push_back("value nesting exceeded 4 levels");
		r_out = Variant();
		return true;
	}
	Variant json_array;
	if (variant_to_json_array(p_value, json_array)) {
		r_out = json_array;
		return true;
	}
	switch (p_value.get_type()) {
		case Variant::NIL:
		case Variant::BOOL:
		case Variant::INT:
		case Variant::FLOAT:
		case Variant::STRING:
			r_out = p_value;
			return true;
		case Variant::STRING_NAME:
		case Variant::NODE_PATH:
			r_out = String(p_value);
			return true;
		default:
			return false;
	}
}

} // namespace agent