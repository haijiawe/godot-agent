#include "scene/scene_save.h"

#include "agent_host.h"
#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/resource.h"
#include "core/io/resource_saver.h"
#include "core/os/os.h"
#include "scene/animation/animation_mixer.h"
#include "scene/main/node.h"
#include "scene/resources/packed_scene.h"
#include "scene/scene_query.h"
#include "workspace/text.h"

#ifdef TOOLS_ENABLED
#include "editor/editor_data.h"
#include "editor/editor_interface.h"
#include "editor/editor_node.h"
#include "editor/editor_undo_redo_manager.h"
#include "editor/file_system/editor_file_system.h"
#endif

namespace agent {

namespace {

ToolResult scene_save_failure(const String &p_code, const String &p_message, const Dictionary &p_data = Dictionary()) {
	return ToolResult::failure(p_code, p_message, p_data);
}

bool is_scene_path(const String &p_path) {
	return p_path.ends_with(".tscn") || p_path.ends_with(".scn");
}

bool restore_file(const String &p_absolute, bool p_had_file, const Vector<uint8_t> &p_old_bytes) {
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

#ifdef TOOLS_ENABLED

String _scene_stage_temp_path() {
	return vformat("user://agent_scene_stage_%d.tscn", OS::get_singleton()->get_ticks_usec());
}

void _remove_temp_file(const String &p_temp) {
	if (p_temp.begins_with("user://") || p_temp.begins_with("res://")) {
		DirAccess::remove_absolute(ProjectSettings::get_singleton()->globalize_path(p_temp));
	}
}

// EditorNode::_save_external_resources() saves every edited cached resource,
// not just the scene. A staged scene file cannot represent those files, so the
// save takes the direct editor path when any such resource exists.
bool _has_edited_external_resources() {
	List<Ref<Resource>> cached;
	ResourceCache::get_cached_resources(&cached);
	for (const Ref<Resource> &resource : cached) {
		if (!resource.is_valid() || !resource->is_edited()) {
			continue;
		}
		const String path = resource->get_path();
		if (!path.begins_with("res://")) {
			continue;
		}
		// Sub-resources carry a "::" suffix and are saved together with the file
		// that owns them, so a locally edited mesh/material must not force the
		// save down the direct editor path.
		if (path.contains("::")) {
			continue;
		}
		Ref<PackedScene> packed = resource;
		if (packed.is_valid()) {
			continue; // The editor never saves PackedScenes here.
		}
		return true;
	}
	return false;
}

struct AnimationMixerBackup {
	AnimationMixer *mixer = nullptr;
	Ref<AnimatedValuesBackup> backup;
};

void _reset_animation_mixers(Node *p_node, List<AnimationMixerBackup> &r_backups) {
	AnimationMixer *mixer = Object::cast_to<AnimationMixer>(p_node);
	if (mixer != nullptr) {
		Ref<AnimatedValuesBackup> backup = mixer->make_backup();
		if (backup.is_valid()) {
			AnimationMixerBackup entry;
			entry.mixer = mixer;
			entry.backup = backup;
			r_backups.push_back(entry);
			mixer->clear_caches();
		}
	}
	for (int i = 0; i < p_node->get_child_count(); i++) {
		_reset_animation_mixers(p_node->get_child(i), r_backups);
	}
}

void _restore_animation_mixers(const List<AnimationMixerBackup> &p_backups) {
	for (const AnimationMixerBackup &entry : p_backups) {
		if (entry.mixer != nullptr && entry.backup.is_valid()) {
			entry.mixer->restore(entry.backup);
		}
	}
}

uint64_t _scene_history_version(int p_scene_index) {
	EditorUndoRedoManager *manager = EditorUndoRedoManager::get_singleton();
	if (manager == nullptr) {
		return 0;
	}
	EditorData &editor_data = EditorNode::get_editor_data();
	UndoRedo *undo_redo = manager->get_history_undo_redo(editor_data.get_scene_history_id(p_scene_index));
	return undo_redo != nullptr ? uint64_t(undo_redo->get_version()) : 0;
}

#endif

} // namespace

ToolResult tool_scene_save(ToolContext &p_ctx) {
#ifdef TOOLS_ENABLED
	if (EditorNode::get_singleton() == nullptr) {
		return scene_save_failure("precondition_failed", "scene.save requires an editor process");
	}
	EditorInterface *ei = EditorInterface::get_singleton();
	if (ei == nullptr) {
		return scene_save_failure("precondition_failed", "EditorInterface is not available");
	}

	Node *root = ei->get_edited_scene_root();
	if (root == nullptr) {
		Dictionary data;
		data["fix"] = "open a scene first with scene.open";
		return scene_save_failure("precondition_failed", "there is no edited scene to save", data);
	}

	const String requested_text = p_ctx.args.has("path") ? String(p_ctx.args["path"]) : String();
	const bool overwrite = p_ctx.args.has("overwrite") && bool(p_ctx.args["overwrite"]);
	const bool with_preview = p_ctx.args.has("with_preview") && bool(p_ctx.args["with_preview"]);
	const String current_path = root->get_scene_file_path();

	String logical = current_path;
	if (!requested_text.is_empty()) {
		if (!requested_text.begins_with("res://") || requested_text.contains("..") || requested_text.contains("\\")) {
			Dictionary data;
			data["path"] = requested_text;
			data["reason"] = "not_res_path";
			return scene_save_failure("path_denied", "scene.save only accepts paths inside res://", data);
		}
		if (!is_scene_path(requested_text)) {
			Dictionary data;
			data["path"] = requested_text;
			data["reason"] = "not_scene_extension";
			return scene_save_failure("path_denied", "scene.save only accepts .tscn or .scn files", data);
		}
		const PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(requested_text);
		if (!resolved.ok || !resolved.logical.begins_with("res://")) {
			Dictionary data;
			data["path"] = requested_text;
			data["reason"] = resolved.error_message;
			return scene_save_failure(resolved.ok ? "path_denied" : resolved.error_code, "scene save path is not allowed", data);
		}
		logical = resolved.logical;
	}

	if (logical.is_empty()) {
		Dictionary data;
		data["fix"] = "pass path when the edited scene has no file path yet";
		return scene_save_failure("precondition_failed", "the edited scene has no save path", data);
	}

	const PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(logical);
	if (!resolved.ok || !resolved.logical.begins_with("res://")) {
		Dictionary data;
		data["path"] = logical;
		data["reason"] = resolved.error_message;
		return scene_save_failure(resolved.ok ? "path_denied" : resolved.error_code, "scene save path is not allowed", data);
	}
	logical = resolved.logical;

	const bool same_as_current = logical == current_path;
	const bool exists = FileAccess::exists(resolved.absolute);
	const PackedStringArray open_scenes = ei->get_open_scenes();
	const PackedStringArray unsaved_scenes = ei->get_unsaved_scenes();
	const bool dirty_before = current_path.is_empty() ? false : unsaved_scenes.has(current_path);
	const bool target_unsaved = !same_as_current && open_scenes.has(logical) && unsaved_scenes.has(logical);

	if (target_unsaved) {
		Array scenes;
		for (int i = 0; i < unsaved_scenes.size(); i++) {
			scenes.push_back(unsaved_scenes[i]);
		}
		Dictionary data;
		data["path"] = logical;
		data["reason"] = "target_scene_unsaved";
		data["unsaved_scenes"] = scenes;
		data["fix"] = "save that scene first, or choose another path";
		return scene_save_failure("conflict", "the target scene has unsaved changes", data);
	}
	if (!same_as_current && exists && !overwrite) {
		Dictionary data;
		data["path"] = logical;
		data["exists"] = true;
		data["fix"] = "pass overwrite=true after confirming the replacement";
		return scene_save_failure("precondition_failed", "target scene already exists", data);
	}

	Dictionary data;
	data["path"] = logical;
	data["current_path"] = current_path;
	data["exists"] = exists;
	data["overwrite"] = overwrite;
	data["with_preview"] = with_preview;
	data["dirty_before"] = dirty_before;
	data["changed_path"] = !same_as_current;
	data["applied"] = false;
	data["dry_run"] = p_ctx.dry_run;
	if (p_ctx.dry_run) {
		data["would_save"] = true;
		if (exists) {
			data["bytes"] = FileAccess::get_size(resolved.absolute);
		}
		return ToolResult::success(data);
	}

	// G231: stage the current scene's text save. Save-as changes the editor
	// scene identity, binary/preview saves and external edited resources keep
	// the direct editor path. A .tscn is always staged as text even when the
	// editor's binary-compression preference is on, so review can show a diff.
	if (p_ctx.stage_writes && p_ctx.host != nullptr && !p_ctx.session_id.is_empty() && same_as_current &&
			!with_preview && logical.ends_with(".tscn") && exists && !_has_edited_external_resources()) {
		EditorData &editor_data = EditorNode::get_editor_data();
		const int scene_index = editor_data.get_edited_scene();
		if (scene_index >= 0) {
			root->propagate_notification(Node::NOTIFICATION_EDITOR_PRE_SAVE);
			editor_data.apply_changes_in_editors();
			List<AnimationMixerBackup> animation_backups;
			_reset_animation_mixers(root, animation_backups);

			Ref<PackedScene> snapshot;
			snapshot.instantiate();
			const Error pack_error = snapshot->pack(root);
			_restore_animation_mixers(animation_backups);
			root->propagate_notification(Node::NOTIFICATION_EDITOR_POST_SAVE);

			if (pack_error == OK) {
				const String temp = _scene_stage_temp_path();
				const Error save_error = ResourceSaver::save(snapshot, temp,
						ResourceSaver::FLAG_REPLACE_SUBRESOURCE_PATHS);
				bool after_ok = false;
				TextFile after;
				if (save_error == OK) {
					String read_code;
					String read_message;
					after_ok = read_text_file(ProjectSettings::get_singleton()->globalize_path(temp),
							16 * 1024 * 1024, after, read_code, read_message);
				}
				_remove_temp_file(temp);

				if (after_ok) {
					TextFile before;
					bool before_is_text = true;
					String read_code;
					String read_message;
					if (!read_text_file(resolved.absolute, 16 * 1024 * 1024, before, read_code, read_message)) {
						before_is_text = false;
					}
					if (before_is_text) {
						String stage_error;
						if (!p_ctx.host->stage_text_file(p_ctx.session_id, logical, resolved.absolute,
									before.text, true, before.bom, after.text, true, after.bom, stage_error)) {
							Dictionary fail;
							fail["path"] = logical;
							fail["fix"] = "discard the staged scene and retry scene.save";
							return scene_save_failure("write_failed", stage_error, fail);
						}
						const int history_id = editor_data.get_scene_history_id(scene_index);
						const uint64_t version = _scene_history_version(scene_index);
						p_ctx.host->stage_scene_save(p_ctx.session_id, logical, scene_index, history_id,
								version, current_path);
						Array staged_files;
						Dictionary staged;
						staged["path"] = logical;
						staged["before_exists"] = true;
						staged["before_text"] = before.text;
						staged["after_exists"] = true;
						staged_files.push_back(staged);
						data["staged"] = true;
						data["applied"] = false;
						data["saved"] = false;
						data["written"] = false;
						data["bytes"] = after.text.utf8().length();
						data["staged_files"] = staged_files;
						data["scene_index"] = scene_index;
						data["version"] = version;
						// G292: the scene text is serialized and staged, not on
						// disk. Say which call finishes it; a bare saved=false
						// reads like a failure.
						data["pending"] = p_ctx.host->list_staged_files(p_ctx.session_id).size();
						data["next"] = "call changes.keep to write the staged scene to disk (changes.revert discards it)";
						return ToolResult::success(data);
					}
				}
			}
		}
	}

	Vector<uint8_t> old_bytes;
	if (exists) {
		Error read_error = OK;
		old_bytes = FileAccess::get_file_as_bytes(resolved.absolute, &read_error);
		if (read_error != OK) {
			Dictionary fail;
			fail["path"] = logical;
			fail["error"] = int(read_error);
			fail["fix"] = "make the target scene readable before saving over it";
			return scene_save_failure("write_failed", "could not snapshot the target scene", fail);
		}
		Ref<FileAccess> probe = FileAccess::open(resolved.absolute, FileAccess::READ_WRITE);
		if (probe.is_null()) {
			Dictionary fail;
			fail["path"] = logical;
			fail["fix"] = "remove the read-only flag or choose another path";
			return scene_save_failure("precondition_failed", "target scene is not writable", fail);
		}
	} else {
		const String parent = resolved.absolute.get_base_dir();
		if (!DirAccess::dir_exists_absolute(parent)) {
			// Save As creates the folders it needs; an agent saving a branch of the scene
			// into a new folder should not have to mkdir first.
			const Error mkdir_error = DirAccess::make_dir_recursive_absolute(parent);
			if (mkdir_error != OK) {
				Dictionary fail;
				fail["path"] = logical;
				fail["error"] = int(mkdir_error);
				fail["fix"] = "create the target directory by hand and retry";
				return scene_save_failure("write_failed", "could not create the target directory", fail);
			}
		}
	}

	Error save_error = OK;
	if (same_as_current) {
		save_error = ei->save_scene();
	} else {
		// save_scene_as() returns void and can fail after logging an editor
		// warning. Verify both the file and the edited scene identity below
		// instead of trusting the call.
		ei->save_scene_as(logical, with_preview);
	}

	Node *after_root = ei->get_edited_scene_root();
	const String after_path = after_root != nullptr ? after_root->get_scene_file_path() : String();
	const bool saved = save_error == OK && FileAccess::exists(resolved.absolute) && after_path == logical;
	if (!saved) {
		const bool restored = restore_file(resolved.absolute, exists, old_bytes);
		Dictionary fail;
		fail["path"] = logical;
		fail["current_path"] = current_path;
		fail["error"] = int(save_error);
		fail["file_exists"] = FileAccess::exists(resolved.absolute);
		fail["edited_path"] = after_path;
		fail["restored"] = restored;
		if (!restored) {
			fail["restore_failed"] = true;
		}
		fail["fix"] = "check that the target is writable and that the scene is still valid";
		return scene_save_failure("write_failed", "scene could not be saved", fail);
	}

	if (EditorFileSystem *file_system = EditorFileSystem::get_singleton()) {
		file_system->update_file(logical);
	}
	invalidate_scene_cache(logical);

	Node *saved_root = ei->get_edited_scene_root();
	data["applied"] = true;
	data["saved"] = true;
	data["bytes"] = FileAccess::get_size(resolved.absolute);
	data["sha256"] = FileAccess::get_sha256(resolved.absolute);
	if (saved_root != nullptr) {
		data["root"] = "/root/" + String(saved_root->get_name());
		data["root_name"] = String(saved_root->get_name());
	}
	data["dirty_after"] = ei->get_unsaved_scenes().has(logical);
	data["edited_path"] = after_path;
	return ToolResult::success(data);
#else
	return scene_save_failure("unsupported", "scene.save requires an editor build");
#endif
}

} // namespace agent
