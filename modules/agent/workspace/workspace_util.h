#pragma once

#include "core/string/ustring.h"
#include "core/templates/vector.h"
#include "core/variant/dictionary.h"
#include "core/variant/variant.h"

namespace agent {

namespace workspace_util {

bool read_file_bytes(const String &p_absolute, int64_t p_max_bytes, Vector<uint8_t> &r_bytes, String &r_code, String &r_message);
Vector<uint8_t> text_to_bytes(const String &p_text, bool p_bom);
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
// `res://`/`user://` paths are globalized; plain absolute paths pass through.
String globalize_path_if_needed(const String &p_path);
bool write_text_file_atomic(const String &p_path, const String &p_text, bool p_ensure_dir, String &r_error);
bool is_skipped_dir(const String &p_name);
void collect_files_by_extension(const String &p_dir, const Vector<String> &p_extensions,
		Vector<String> &r_out, int p_limit);
bool matches_pattern(const Vector<String> &p_patterns, const String &p_relative);
bool is_selected(const String &p_relative, const Vector<String> &p_include, const Vector<String> &p_exclude);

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

// A scene file written straight to disk leaves the editor showing its old
// in-memory copy: the tree, the viewport and the inspector keep the pre-agent
// structure while the file on disk already has the new nodes. Reload the tab
// when the written scene is open, so the editor and the disk agree.
// Returns true when a reload happened.
bool reload_open_scene(const String &p_logical);

// Same as above, plus opening the scene when no scene tab is open at all: a
// brand-new project written by the agent has no tab, and without this the
// editor keeps showing its start screen while the agent builds the game.
// Returns "reloaded", "opened", or an empty string when neither happened.
String sync_scene_after_write(const String &p_logical);

// Structural resources (.tscn/.tres) are the one file class where a wrong
// byte is not a style problem: a broken scene drags missing ext_resources and
// dead uids into every later load. Validate before the write lands, not when
// the scene is next opened. Returns false with r_error set when the text does
// not parse; other extensions always pass.
bool validate_structured_resource(const String &p_logical, const String &p_text, String &r_error);

} // namespace workspace_util

} // namespace agent
