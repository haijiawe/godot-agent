#pragma once

#include "core/string/ustring.h"
#include "core/variant/variant.h"

namespace agent {

String message_content_text(const Variant &p_content, const String &p_separator = "\n");

} // namespace agent