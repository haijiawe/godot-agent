#include "scene/scene_file_util.h"

#include "core/io/dir_access.h"
#include "core/io/file_access.h"

namespace agent {

bool is_scene_file_path(const String &p_path) {
	return p_path.ends_with(".tscn") || p_path.ends_with(".scn");
}

bool restore_file_bytes(const String &p_absolute, bool p_had_file, const Vector<uint8_t> &p_old_bytes) {
	if (p_had_file) {
		Ref<FileAccess> file = FileAccess::open(p_absolute, FileAccess::WRITE);
		if (file.is_null()) {
			return false;
		}
		file->store_buffer(p_old_bytes.ptr(), p_old_bytes.size());
		return true;
	}
	if (!FileAccess::exists(p_absolute)) {
		return true;
	}
	return DirAccess::remove_absolute(p_absolute) == OK;
}

} // namespace agent