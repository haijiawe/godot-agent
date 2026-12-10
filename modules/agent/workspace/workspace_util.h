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

} // namespace workspace_util

} // namespace agent
