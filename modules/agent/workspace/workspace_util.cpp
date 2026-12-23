/**************************************************************************/
/*  workspace_util.cpp                                                    */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#include "workspace/workspace_util.h"

#include "workspace/editor_file_sync.h"

#include "core/config/project_settings.h"
#include "core/crypto/crypto_core.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/resource_loader.h"
#include "core/object/callable_mp.h"
#include "core/object/message_queue.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "core/variant/variant.h"

#include <cstring>

#ifdef WINDOWS_ENABLED
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

#ifdef TOOLS_ENABLED
#include "editor/editor_interface.h"
#include "editor/editor_node.h"
#include "editor/file_system/editor_file_system.h"
#endif

namespace agent {
namespace workspace_util {

bool read_file_bytes(const String &p_absolute, int64_t p_max_bytes, Vector<uint8_t> &r_bytes, String &r_code, String &r_message) {
	Error err = OK;
	r_bytes = FileAccess::get_file_as_bytes(p_absolute, &err);
	if (err != OK) {
		r_code = err == ERR_FILE_NOT_FOUND ? "not_found" : "io_error";
		r_message = vformat("cannot read file (error %d)", int(err));
		return false;
	}
	if (int64_t(r_bytes.size()) > p_max_bytes) {
		r_code = "too_large";
		r_message = vformat("file is %d bytes; limit is %d", r_bytes.size(), p_max_bytes);
		return false;
	}
	return true;
}

static String hex_byte(uint8_t p_byte) {
	static const char hex_digits[] = "0123456789abcdef";
	String out;
	out += hex_digits[p_byte >> 4];
	out += hex_digits[p_byte & 0x0f];
	return out;
}

Vector<uint8_t> text_to_bytes(const String &p_text, bool p_bom) {
	const CharString utf8 = p_text.utf8();
	const int bom_size = p_bom ? 3 : 0;
	Vector<uint8_t> bytes;
	bytes.resize(bom_size + utf8.length());
	uint8_t *write = bytes.ptrw();
	if (p_bom) {
		write[0] = 0xEF;
		write[1] = 0xBB;
		write[2] = 0xBF;
		write += 3;
	}
	if (utf8.length() > 0) {
		memcpy(write, utf8.get_data(), utf8.length());
	}
	return bytes;
}

String sha256_hex(const Vector<uint8_t> &p_bytes) {
	unsigned char digest[32];
	static const uint8_t empty = 0;
	const uint8_t *src = p_bytes.is_empty() ? &empty : p_bytes.ptr();
	if (CryptoCore::sha256(src, size_t(p_bytes.size()), digest) != OK) {
		return String();
	}
	String out;
	for (int i = 0; i < 32; i++) {
		out += hex_byte(digest[i]);
	}
	return out;
}

bool make_dir_recursive(const String &p_path, String &r_code, String &r_message) {
	Ref<DirAccess> da = DirAccess::create(DirAccess::ACCESS_FILESYSTEM);
	if (da.is_null()) {
		r_code = "io_error";
		r_message = "cannot create filesystem access";
		return false;
	}
	const Error err = da->make_dir_recursive(p_path);
	if (err != OK && !da->dir_exists(p_path)) {
		r_code = "io_error";
		r_message = vformat("cannot create directory (error %d)", int(err));
		return false;
	}
	return true;
}

bool write_file_bytes(const String &p_absolute, const Vector<uint8_t> &p_bytes, String &r_code, String &r_message) {
	Ref<FileAccess> f = FileAccess::open(p_absolute, FileAccess::WRITE);
	if (f.is_null()) {
		r_code = "io_error";
		r_message = "cannot open temporary file for writing";
		return false;
	}
	if (!p_bytes.is_empty()) {
		f->store_buffer(p_bytes.ptr(), p_bytes.size());
	}
	f->flush();
	const Error close_err = f->get_error();
	f.unref();
	if (close_err != OK) {
		r_code = "io_error";
		r_message = vformat("write failed (error %d)", int(close_err));
		return false;
	}
	note_written_file(p_absolute);
	return true;
}

String txn_id() {
	static uint64_t counter = 0;
	counter++;
	return vformat("%s-%d", Time::get_singleton()->get_datetime_string_from_system(false, true).replace(":", "").replace("-", "").replace("T", "-"), counter);
}

String backup_dir_for(const String &p_txn) {
	ProjectSettings *settings = ProjectSettings::get_singleton();
	const String root = settings != nullptr ? settings->globalize_path("res://") : String();
	return root.path_join(".godot/agent/backup").path_join(p_txn);
}

bool copy_to_backup(const String &p_absolute, const String &p_txn, String &r_backup_absolute, String &r_code, String &r_message) {
	Vector<uint8_t> bytes;
	if (!read_file_bytes(p_absolute, 64 * 1024 * 1024, bytes, r_code, r_message)) {
		return false;
	}
	const String dir = backup_dir_for(p_txn);
	if (!make_dir_recursive(dir, r_code, r_message)) {
		return false;
	}
	const String base = p_absolute.get_file();
	r_backup_absolute = dir.path_join(base);
	if (!write_file_bytes(r_backup_absolute, bytes, r_code, r_message)) {
		return false;
	}
	return true;
}

bool restore_backup(const String &p_backup_absolute, const String &p_absolute, String &r_code, String &r_message) {
	Vector<uint8_t> bytes;
	if (!read_file_bytes(p_backup_absolute, 64 * 1024 * 1024, bytes, r_code, r_message)) {
		return false;
	}
	return write_file_bytes(p_absolute, bytes, r_code, r_message);
}

bool file_exists(const String &p_absolute) {
	return FileAccess::exists(p_absolute);
}

bool dir_exists(const String &p_absolute) {
	return DirAccess::dir_exists_absolute(p_absolute);
}

String globalize_path_if_needed(const String &p_path) {
	if (!p_path.contains("://")) {
		return p_path;
	}
	ProjectSettings *settings = ProjectSettings::get_singleton();
	if (settings == nullptr) {
		return String();
	}
	return settings->globalize_path(p_path);
}

bool write_text_file_atomic(const String &p_path, const String &p_text, bool p_ensure_dir, String &r_error) {
	const String dir_path = p_path.get_base_dir();
	if (p_ensure_dir && !dir_path.is_empty()) {
		const Error made = DirAccess::make_dir_recursive_absolute(dir_path);
		if (made != OK && made != ERR_ALREADY_EXISTS) {
			r_error = "cannot create " + dir_path;
			return false;
		}
	}
	const String base = p_path.get_file();
	const String temp = base + ".tmp";
	const String backup = base + ".bak";
	const String temp_path = dir_path.path_join(temp);
	const String backup_path = dir_path.path_join(backup);
	{
		Ref<FileAccess> file = FileAccess::open(temp_path, FileAccess::WRITE);
		if (file.is_null()) {
			r_error = "cannot open " + temp_path + " for writing";
			return false;
		}
		file->store_string(p_text);
		file->flush();
	}
	Ref<DirAccess> dir = DirAccess::open(dir_path);
	if (dir.is_null()) {
		DirAccess::remove_absolute(temp_path);
		r_error = "cannot open " + dir_path;
		return false;
	}
	// Recover the previous complete file if an earlier crash happened between
	// moving it aside and installing the replacement.
	if (!dir->file_exists(base) && dir->file_exists(backup)) {
		dir->rename(backup, base);
	}
	if (dir->file_exists(backup)) {
		dir->remove(backup);
	}
	if (dir->file_exists(base)) {
		if (dir->rename(base, backup) != OK) {
			dir->remove(temp);
			r_error = "cannot preserve the existing file at " + p_path;
			return false;
		}
	}
	if (dir->rename(temp, base) != OK) {
		if (!dir->file_exists(base) && dir->file_exists(backup)) {
			dir->rename(backup, base);
		}
		dir->remove(temp);
		r_error = "cannot replace " + p_path;
		return false;
	}
	if (dir->file_exists(backup)) {
		dir->remove(backup);
	}
	return true;
}

bool is_skipped_dir(const String &p_name) {
	return p_name == ".git" || p_name == ".godot" || p_name == "dist" ||
			p_name == "node_modules" || p_name == "__pycache__" || p_name == ".venv";
}

void collect_files_by_extension(const String &p_dir, const Vector<String> &p_extensions,
		Vector<String> &r_out, int p_limit) {
	if (int(r_out.size()) >= p_limit) {
		return;
	}
	Ref<DirAccess> dir = DirAccess::open(p_dir);
	if (dir.is_null()) {
		return;
	}
	dir->list_dir_begin();
	String entry = dir->get_next();
	while (!entry.is_empty() && int(r_out.size()) < p_limit) {
		if (entry.begins_with(".")) {
			entry = dir->get_next();
			continue;
		}
		const String full = p_dir.path_join(entry);
		if (dir->current_is_dir()) {
			collect_files_by_extension(full, p_extensions, r_out, p_limit);
		} else {
			const String extension = entry.get_extension().to_lower();
			if (p_extensions.has(extension)) {
				r_out.push_back(full);
			}
		}
		entry = dir->get_next();
	}
	dir->list_dir_end();
}

bool matches_pattern(const Vector<String> &p_patterns, const String &p_relative) {
	for (int i = 0; i < p_patterns.size(); i++) {
		String pattern = p_patterns[i];
		if (pattern.begins_with("**/")) {
			pattern = pattern.substr(3);
		}
		if (p_relative.match(pattern) || p_relative.get_file().match(pattern)) {
			return true;
		}
	}
	return false;
}

bool is_selected(const String &p_relative, const Vector<String> &p_include, const Vector<String> &p_exclude) {
	if (!p_include.is_empty() && !matches_pattern(p_include, p_relative)) {
		return false;
	}
	if (!p_exclude.is_empty() && matches_pattern(p_exclude, p_relative)) {
		return false;
	}
	return true;
}

bool remove_file(const String &p_absolute, String &r_code, String &r_message) {
	Ref<DirAccess> da = DirAccess::create(DirAccess::ACCESS_FILESYSTEM);
	if (da.is_null()) {
		r_code = "io_error";
		r_message = "cannot create filesystem access";
		return false;
	}
	const Error err = da->remove(p_absolute);
	if (err != OK) {
		r_code = "io_error";
		r_message = vformat("cannot remove file (error %d)", int(err));
		return false;
	}
	return true;
}

static bool replace_target_is_read_only(const String &p_absolute) {
	if (!FileAccess::exists(p_absolute)) {
		return false;
	}
	if (FileAccess::get_read_only_attribute(p_absolute)) {
		return true;
	}
#ifdef WINDOWS_ENABLED
	return false;
#else
	String path = p_absolute;
	ProjectSettings *settings = ProjectSettings::get_singleton();
	if (settings != nullptr && !path.is_absolute_path()) {
		path = settings->globalize_path(path);
	}
	// POSIX rename() replaces read-only files when the directory is writable;
	// treat a mode with no write bits as read-only so batch/patch match the
	// Windows contract (a read-only target must fail without being replaced).
	return access(path.utf8().get_data(), W_OK) != 0;
#endif
}

bool replace_file_atomic(const String &p_source_absolute, const String &p_target_absolute, String &r_code, String &r_message) {
	if (replace_target_is_read_only(p_target_absolute)) {
		r_code = "io_error";
		r_message = "cannot replace read-only file";
		return false;
	}
#ifdef WINDOWS_ENABLED
	Char16String source = p_source_absolute.utf16();
	Char16String target = p_target_absolute.utf16();
	if (FileAccess::exists(p_target_absolute)) {
		// ReplaceFileW swaps contents in one metadata operation and leaves the
		// original untouched when it fails, so there is no instant at which the
		// file is missing.
		if (ReplaceFileW((LPCWSTR)target.get_data(), (LPCWSTR)source.get_data(), nullptr,
					REPLACEFILE_IGNORE_MERGE_ERRORS, nullptr, nullptr) == 0) {
			r_code = "io_error";
			r_message = vformat("cannot replace file (win32 error %d)", int(GetLastError()));
			return false;
		}
		note_written_file(p_target_absolute);
		return true;
	}
	if (MoveFileW((LPCWSTR)source.get_data(), (LPCWSTR)target.get_data()) == 0) {
		r_code = "io_error";
		r_message = vformat("cannot move file into place (win32 error %d)", int(GetLastError()));
		return false;
	}
	note_written_file(p_target_absolute);
	return true;
#else
	// POSIX rename is already an atomic replace.
	const Error err = DirAccess::rename_absolute(p_source_absolute, p_target_absolute);
	if (err != OK) {
		r_code = "io_error";
		r_message = vformat("cannot move file into place (error %d)", int(err));
		return false;
	}
	note_written_file(p_target_absolute);
	return true;
#endif
}

void refresh_engine_files(const Vector<String> &p_logical_paths) {
#ifdef TOOLS_ENABLED
	EditorFileSystem *file_system = EditorFileSystem::get_singleton();
	if (file_system == nullptr) {
		return;
	}
	// A directory that appeared or vanished is invisible to update_file(): the
	// tree only reconciles whole folders during a change scan. Files stay on the
	// cheap per-file path so a batch of N writes does not rescan the project.
	Vector<String> files;
	for (int i = 0; i < p_logical_paths.size(); i++) {
		String logical = p_logical_paths[i];
		if (logical.begins_with("res://")) {
			logical = logical.substr(6);
		}
		if (logical.is_empty()) {
			continue;
		}
		const String absolute = ProjectSettings::get_singleton()->globalize_path("res://" + logical);
		if (DirAccess::dir_exists_absolute(absolute)) {
			continue;
		}
		files.push_back(logical);
	}
	if (!files.is_empty()) {
		file_system->update_files(files);
	}
	// update_files() only refreshes paths the tree can already resolve. A file the
	// agent just created has no node in the tree yet, so the file system panel
	// stays empty until a change scan reconciles the folder. That empty panel is
	// exactly the "agent wrote nothing" impression this is meant to remove.
	file_system->scan_changes();
#endif
}

bool reload_open_scene(const String &p_logical) {
#ifdef TOOLS_ENABLED
	EditorNode *editor_node = EditorNode::get_singleton();
	if (editor_node == nullptr) {
		return false;
	}
	String logical = p_logical;
	if (!logical.begins_with("res://")) {
		logical = "res://" + logical;
	}
	if (logical.get_extension().to_lower() != "tscn") {
		return false;
	}
	// reload_scene() is a no-op guard-error when the tab is not open; check the
	// open tabs first so a plain file write never reaches that assert.
	EditorInterface *editor = EditorInterface::get_singleton();
	if (editor == nullptr) {
		return false;
	}
	const String local = ProjectSettings::get_singleton()->localize_path(logical);
	const PackedStringArray open_scenes = editor->get_open_scenes();
	bool open = false;
	for (int i = 0; i < open_scenes.size(); i++) {
		if (open_scenes[i] == local) {
			open = true;
			break;
		}
	}
	if (!open) {
		return false;
	}
	// Reload on the next frame: the bytes were just written and the tab may still
	// hold an unsaved in-memory copy. reload_scene() reopens the file, so doing it
	// in the same frame as the write races the loader and fails to open it.
	MessageQueue::get_singleton()->push_callable(callable_mp(editor_node, &EditorNode::reload_scene).bind(logical));
	return true;
#else
	return false;
#endif
}

String sync_scene_after_write(const String &p_logical) {
#ifdef TOOLS_ENABLED
	EditorInterface *editor = EditorInterface::get_singleton();
	EditorNode *editor_node = EditorNode::get_singleton();
	if (editor == nullptr || editor_node == nullptr) {
		return String();
	}
	String logical = p_logical;
	if (!logical.begins_with("res://")) {
		logical = "res://" + logical;
	}
	if (logical.get_extension().to_lower() != "tscn") {
		return String();
	}
	const String local = ProjectSettings::get_singleton()->localize_path(logical);
	const PackedStringArray open_scenes = editor->get_open_scenes();
	for (int i = 0; i < open_scenes.size(); i++) {
		if (open_scenes[i] == local) {
			MessageQueue::get_singleton()->push_callable(callable_mp(editor_node, &EditorNode::reload_scene).bind(logical));
			return "reloaded";
		}
	}
	// Nothing is open: this is a new project the agent is building from scratch.
	// Opening the scene is what turns the editor from a start screen into the
	// scene the agent just wrote.
	if (editor->get_edited_scene_root() == nullptr) {
		editor->open_scene_from_path(logical);
		return "opened";
	}
#endif
	return String();
}

bool validate_structured_resource(const String &p_logical, const String &p_text, String &r_error) {
	const String extension = p_logical.get_extension().to_lower();
	if (extension != "tscn" && extension != "tres") {
		return true;
	}
	const String root = ProjectSettings::get_singleton()->globalize_path("res://.godot/agent/validate");
	String dir_code;
	String dir_message;
	if (!make_dir_recursive(root, dir_code, dir_message)) {
		// No scratch directory means no verdict either. Refusing here would
		// reject every scene write on a read-only tree, so let it through and
		// let the author's own checks catch it.
		return true;
	}
	const String stamp = txn_id();
	const String absolute = root.path_join("validate-" + stamp + "." + extension);
	Vector<uint8_t> bytes;
	bytes.resize(p_text.length() + 1);
	for (int i = 0; i < p_text.length(); i++) {
		bytes.write[i] = (uint8_t)p_text[i];
	}
	bytes.write[p_text.length()] = 0;
	String write_code;
	String write_message;
	if (!write_file_bytes(absolute, bytes, write_code, write_message)) {
		return true;
	}
	Error load_error = OK;
	Ref<Resource> loaded = ResourceLoader::load(absolute, String(), ResourceLoader::CACHE_MODE_IGNORE, &load_error);
	remove_file(absolute, write_code, write_message);
	if (loaded.is_null() || load_error != OK) {
		r_error = vformat("%s did not parse as a Godot resource (error %d)", p_logical, int(load_error));
		return false;
	}
	return true;
}

} // namespace workspace_util
} // namespace agent
