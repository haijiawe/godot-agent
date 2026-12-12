#pragma once

#include "core/string/ustring.h"
#include "core/variant/dictionary.h"
#include "core/variant/variant.h"

namespace agent {

namespace workspace_util {

bool read_file_bytes(const String &p_absolute, int64_t p_max_bytes, Vector<uint8_t> &r_bytes, String &r_code, String &r_message);
String sha256_hex(const Vector<uint8_t> &p_bytes);
bool write_file_bytes(const String &p_absolute, const Vector<uint8_t> &p_bytes, String &r_code, String &r_message);
bool make_dir_recursive(const String &p_path, String &r_code, String &r_message);
String txn_id();
String backup_dir_for(const String &p_txn);
bool copy_to_backup(const String &p_absolute, const String &p_txn, String &r_backup_absolute, String &r_code, String &r_message);
bool restore_backup(const String &p_backup_absolute, const String &p_absolute, String &r_code, String &r_message);
bool file_exists(const String &p_absolute);
bool dir_exists(const String &p_absolute);
bool remove_file(const String &p_absolute, String &r_code, String &r_message);

// Puts p_source where p_target lives in a single metadata operation. Godot's
// DirAccess::rename deletes the target first on Windows (MoveFileW does not
// overwrite), so a crash between the delete and the move costs the user the
// original file with nothing left to recover from.
bool replace_file_atomic(const String &p_source_absolute, const String &p_target_absolute, String &r_code, String &r_message);

// Bytes that bypass the review overlay land on disk without the editor having
// watched them arrive. Every such write reports its logical paths here so the
// filesystem tree, the import queue and the open resource caches agree with the
// disk before the next tool call reads them back.
void refresh_engine_files(const Vector<String> &p_logical_paths);

// Structural resources (.tscn/.tres) are the one file class where a wrong
// byte is not a style problem: a broken scene drags missing ext_resources and
// dead uids into every later load. Validate before the write lands, not when
// the scene is next opened. Returns false with r_error set when the text does
// not parse; other extensions always pass.
bool validate_structured_resource(const String &p_logical, const String &p_text, String &r_error);

} // namespace workspace_util

} // namespace agent
