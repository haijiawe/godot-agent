#pragma once

#include "core/io/resource.h"
#include "core/object/object.h"
#include "core/variant/dictionary.h"
#include "resource/resource_store.h"

namespace agent {
namespace resource_value {

bool find_property(Resource *p_resource, const String &p_name, PropertyInfo &r_info);
Variant sanitize(const Variant &p_value, ResourceStore &p_store, const String &p_session, Array &r_warnings, int p_depth = 0);

// Validate and convert a JSON value to the type described by p_info. Object
// properties accept {"handle": N}; null clears them. The conversion never
// mutates the resource, so it is safe for dry-run.
bool coerce(const Variant &p_value, const PropertyInfo &p_info, ResourceStore &p_store, const String &p_session,
		Variant &r_out, String &r_expected, String &r_got, String &r_code);
bool coerce_primitive(const Variant &p_value, Variant::Type p_type, Variant &r_out);
bool resource_type_matches(const Resource *p_resource, const PropertyInfo &p_info);

} // namespace resource_value
} // namespace agent
