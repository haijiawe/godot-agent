#include "workspace/workspace_util.h"

#include "workspace/editor_file_sync.h"

#include "core/config/project_settings.h"
#include "core/crypto/crypto_core.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "core/io/resource_loader.h"
#include "core/object/callable_mp.h"
#include "core/object/message_queue.h"
#include "core/variant/variant.h"

#ifdef WINDOWS_ENABLED
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#ifdef TOOLS_ENABLED
#include "editor/file_system/editor_file_system.h"
#include "editor/editor_node.h"
#include "editor/editor_interface.h"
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

bool replace_file_atomic(const String &p_source_absolute, const String &p_target_absolute, String &r_code, String &r_message) {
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
