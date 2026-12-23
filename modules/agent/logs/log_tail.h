#pragma once

#include "core/io/file_access.h"
#include "core/string/ustring.h"
#include "core/variant/array.h"

class FileAccess;

namespace agent {

// Reads at most p_max_lines lines from the end of a text file without loading
// the whole file. The returned lines are UTF-8 decoded and have trailing CR
// removed. r_truncated is true when the file had more lines than requested or
// the byte cap was reached.
Array read_last_lines(const String &p_path, int p_max_lines, int64_t p_max_bytes, bool &r_truncated, bool &r_exists);

// Same as above, but reads through an existing handle (for a file another
// subsystem keeps open for append). The handle position is restored.
Array read_last_lines(const Ref<FileAccess> &p_file, int p_max_lines, int64_t p_max_bytes, bool &r_truncated);

} // namespace agent
