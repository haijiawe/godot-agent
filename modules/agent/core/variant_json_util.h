#pragma once

#include "core/variant/array.h"
#include "core/variant/variant.h"

namespace agent {

// Converts compact engine value types (vectors, colors, rectangles) to their
// JSON-friendly array representation. Returns false for other value types so
// callers can keep their own recursion and fallback rules.
bool variant_to_json_array(const Variant &p_value, Variant &r_out);
bool sanitize_simple_value(const Variant &p_value, int p_depth, Array &r_warnings, Variant &r_out);

} // namespace agent