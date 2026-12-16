#pragma once

#include "core/string/ustring.h"
#include "core/templates/vector.h"

namespace agent {

bool is_scene_file_path(const String &p_path);
bool restore_file_bytes(const String &p_absolute, bool p_had_file, const Vector<uint8_t> &p_old_bytes);

} // namespace agent