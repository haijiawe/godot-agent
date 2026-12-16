#pragma once

#include "core/object/method_info.h"
#include "core/object/object.h"
#include "core/object/property_info.h"
#include "core/templates/vector.h"
#include "core/variant/array.h"

namespace agent {

bool find_object_property(Object *p_object, const String &p_name, PropertyInfo &r_info);
bool find_class_property(const StringName &p_class, const String &p_name, PropertyInfo &r_info);
bool object_matches_property(const Object *p_object, const PropertyInfo &p_info);
bool parse_property_range_hint(const PropertyInfo &p_info, double &r_min, double &r_max,
		bool &r_allow_less, bool &r_allow_greater);
Array property_args_array(const Vector<PropertyInfo> &p_args);
Dictionary method_info_dict(const MethodInfo &p_info);
bool method_is_read_only(const String &p_method);
bool method_name_is_blocked(const String &p_method, bool p_full_access = false);

} // namespace agent