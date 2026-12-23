/**************************************************************************/
/*  staging_service.cpp                                                   */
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

#include "staging_service.h"

#include "agent_host.h"
#include "llm/llm_agent.h"
#include "sandbox/sandbox.h"
#include "services/host_internal.h"
#include "workspace/editor_file_sync.h"
#include "workspace/text.h"
#include "workspace/workspace_util.h"

#include "core/agent_metrics.h"
#include "core/errors.h"
#include "core/io/dir_access.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "core/tool.h"

#ifdef TOOLS_ENABLED
#include "core/config/project_settings.h"
#include "editor/docks/editor_dock_manager.h"
#include "editor/editor_data.h"
#include "editor/editor_interface.h"
#include "editor/editor_node.h"
#include "editor/editor_undo_redo_manager.h"
#include "editor/file_system/editor_file_system.h"
#include "editor/scene/editor_scene_tabs.h"
#include "scene/main/node.h"
#include "scene/scene_query.h"
#include "servers/display/display_server.h"
#endif

namespace agent {

Dictionary StagingService::apply_staged_files(const String &p_session_id) {
	Array files;
	Array conflicts;
	Vector<String> keys;
	const String prefix = p_session_id + "|";
	for (const KeyValue<String, AgentHost::StagedFile> &entry : host->staged_files) {
		if (entry.key.begins_with(prefix)) {
			keys.push_back(entry.key);
		}
	}
	keys.sort();
	bool has_resource_saves = false;
	for (const KeyValue<String, AgentHost::StagedResourceSave> &entry : host->staged_resource_saves) {
		if (entry.key.begins_with(prefix)) {
			has_resource_saves = true;
			break;
		}
	}
	bool has_scene_saves = false;
	for (const KeyValue<String, AgentHost::StagedSceneSave> &entry : host->staged_scene_saves) {
		if (entry.key.begins_with(prefix)) {
			has_scene_saves = true;
			break;
		}
	}
	if (keys.is_empty() && !has_resource_saves && !has_scene_saves) {
		Dictionary out;
		out["ok"] = true;
		out["applied"] = 0;
		out["files"] = files;
		out["conflicts"] = conflicts;
		return out;
	}

	// A staged scene save is bound to one edited scene and one undo version.
	// Switching scenes or editing after the snapshot invalidates the whole
	// apply instead of silently marking newer editor state as saved.
#ifdef TOOLS_ENABLED
	for (const KeyValue<String, AgentHost::StagedSceneSave> &entry : host->staged_scene_saves) {
		if (!entry.key.begins_with(prefix)) {
			continue;
		}
		const AgentHost::StagedSceneSave &pending = entry.value;
		EditorNode *editor = EditorNode::get_singleton();
		if (editor == nullptr) {
			Dictionary conflict;
			conflict["path"] = pending.path;
			conflict["reason"] = "editor is not available";
			conflicts.push_back(conflict);
			continue;
		}
		EditorData &editor_data = EditorNode::get_editor_data();
		if (pending.scene_index < 0 || pending.scene_index >= editor_data.get_edited_scene_count()) {
			Dictionary conflict;
			conflict["path"] = pending.path;
			conflict["reason"] = "the edited scene was closed";
			conflicts.push_back(conflict);
			continue;
		}
		Node *scene_root = editor_data.get_edited_scene_root(pending.scene_index);
		if (scene_root == nullptr || scene_root->get_scene_file_path() != pending.previous_path) {
			Dictionary conflict;
			conflict["path"] = pending.path;
			conflict["reason"] = "the edited scene changed before apply";
			conflicts.push_back(conflict);
			continue;
		}
		EditorUndoRedoManager *undo_manager = EditorUndoRedoManager::get_singleton();
		UndoRedo *undo_redo = undo_manager != nullptr
				? undo_manager->get_history_undo_redo(pending.history_id)
				: nullptr;
		if (undo_redo == nullptr || uint64_t(undo_redo->get_version()) != pending.version) {
			Dictionary conflict;
			conflict["path"] = pending.path;
			conflict["reason"] = "the scene was edited after the save was staged";
			conflicts.push_back(conflict);
		}
	}
#else
	for (const KeyValue<String, AgentHost::StagedSceneSave> &entry : host->staged_scene_saves) {
		if (!entry.key.begins_with(prefix)) {
			continue;
		}
		Dictionary conflict;
		conflict["path"] = entry.value.path;
		conflict["reason"] = "scene.save staging requires an editor build";
		conflicts.push_back(conflict);
	}
#endif

	// Validate every baseline before touching any file. A staged apply is a
	// batch: one stale disk file must leave the whole set pending.
	for (int i = 0; i < keys.size(); i++) {
		const AgentHost::StagedFile *staged = host->staged_files.getptr(keys[i]);
		if (staged == nullptr) {
			continue;
		}
		bool disk_exists = false;
		bool disk_bom = false;
		String disk_text;
		String editor_text;
		bool editor_unsaved = false;
		bool editor_available = false;
		if (read_open_script_text(staged->logical, editor_text, editor_unsaved)) {
			editor_available = true;
			// The open ScriptEditor buffer is the user's live copy. Compare the
			// staged baseline against it, not against the stale disk text.
			disk_exists = true;
			disk_text = editor_text;
			if (FileAccess::exists(staged->absolute)) {
				TextFile now;
				String read_code;
				String read_message;
				if (read_text_file(staged->absolute, 4 * 1024 * 1024, now, read_code, read_message)) {
					disk_bom = now.bom;
				}
			}
		} else if (FileAccess::exists(staged->absolute)) {
			TextFile now;
			String read_code;
			String read_message;
			if (!read_text_file(staged->absolute, 4 * 1024 * 1024, now, read_code, read_message)) {
				Dictionary conflict;
				conflict["path"] = staged->logical;
				conflict["reason"] = read_message;
				conflicts.push_back(conflict);
				continue;
			}
			disk_exists = true;
			disk_bom = now.bom;
			disk_text = now.text;
		}
		if (disk_exists != staged->before_exists || disk_text != staged->before_text ||
				(disk_exists && disk_bom != staged->before_bom)) {
			Dictionary conflict;
			conflict["path"] = staged->logical;
			conflict["reason"] = editor_available
					? "the script editor buffer changed while the change was staged"
					: "file changed while the change was staged";
			conflicts.push_back(conflict);
		}
	}
	if (!conflicts.is_empty()) {
		Dictionary out;
		out["ok"] = false;
		out["code"] = "conflict";
		out["message"] = "staged changes no longer match the project files";
		out["applied"] = 0;
		out["files"] = files;
		out["conflicts"] = conflicts;
		return out;
	}

	Vector<String> written_paths;
	Vector<String> written_logicals;
	Vector<bool> written_existed;
	Vector<bool> written_boms;
	Vector<String> written_before;
	Vector<String> script_tabs_to_open;
	String failure;
	for (int i = 0; i < keys.size(); i++) {
		const AgentHost::StagedFile *staged = host->staged_files.getptr(keys[i]);
		if (staged == nullptr) {
			continue;
		}
		bool write_ok = true;
		bool wrote_via_script_editor = false;
		// The mode fence is re-checked at apply time: the mode may have been
		// tightened after the file was staged, and a staged overlay must not
		// become a way around read_only.
		const String fence_denial = sandbox_path_denial(sandbox_policy_from_settings(), staged->absolute, true);
		if (!fence_denial.is_empty()) {
			Dictionary conflict;
			conflict["path"] = staged->logical;
			conflict["reason"] = fence_denial;
			conflicts.push_back(conflict);
			continue;
		}
		// The overlay can also be filled by paths that never validated (a moved
		// or copied scene), so the last line before bytes land checks again and
		// reports a per-file conflict instead of failing the whole batch.
		if (staged->after_exists) {
			String validation_error;
			if (!workspace_util::validate_structured_resource(staged->logical, staged->after_text, validation_error)) {
				Dictionary conflict;
				conflict["path"] = staged->logical;
				conflict["reason"] = validation_error;
				conflict["code"] = "invalid_resource";
				conflicts.push_back(conflict);
				continue;
			}
		}
		if (staged->after_exists) {
			String write_code;
			String write_message;
			if (!write_script_text_file(staged->logical, staged->absolute, staged->after_text,
						staged->bom, wrote_via_script_editor, write_code, write_message)) {
				write_ok = false;
				failure = write_message;
			} else if (!wrote_via_script_editor && is_script_text_path(staged->logical)) {
				// Newly created scripts have no loadable pre-write file, so
				// open them once the bytes are on disk.
				script_tabs_to_open.push_back(staged->logical);
			}
		} else if (FileAccess::exists(staged->absolute)) {
			Ref<DirAccess> da = DirAccess::create(DirAccess::ACCESS_FILESYSTEM);
			write_ok = da.is_valid() && da->remove(staged->absolute) == OK;
			if (!write_ok) {
				failure = "cannot remove " + staged->absolute;
			}
		}
		if (!write_ok) {
			for (int j = written_paths.size() - 1; j >= 0; j--) {
				if (written_existed[j]) {
					String ignored;
					bool restored = false;
					if (!written_logicals[j].is_empty() && is_script_text_path(written_logicals[j])) {
						String restore_code;
						String restore_message;
						bool via_editor = false;
						restored = write_script_text_file(written_logicals[j], written_paths[j],
								written_before[j], written_boms[j], via_editor, restore_code, restore_message);
					}
					if (!restored) {
						_stage_write_disk(written_paths[j], written_before[j], written_boms[j], ignored);
					}
				} else {
					DirAccess::remove_absolute(written_paths[j]);
				}
			}
			Dictionary out;
			out["ok"] = false;
			out["code"] = "write_failed";
			out["message"] = failure;
			out["applied"] = 0;
			out["files"] = files;
			out["conflicts"] = conflicts;
			return out;
		}
		written_paths.push_back(staged->absolute);
		written_logicals.push_back(staged->logical);
		written_existed.push_back(staged->before_exists);
		written_boms.push_back(staged->before_bom);
		written_before.push_back(staged->before_text);
		Dictionary item;
		item["path"] = staged->logical;
		item["ok"] = true;
		if (wrote_via_script_editor) {
			item["via_editor"] = true;
		}
		files.push_back(item);
		host->git_service.record_change(staged->logical);
	}

	// G230: the file is on disk now; only now may the resource handle claim the
	// saved path. A released/stale handle is ignored rather than resurrected.
	Vector<String> resource_keys;
	for (const KeyValue<String, AgentHost::StagedResourceSave> &entry : host->staged_resource_saves) {
		if (entry.key.begins_with(prefix)) {
			resource_keys.push_back(entry.key);
		}
	}
	for (int i = 0; i < resource_keys.size(); i++) {
		const AgentHost::StagedResourceSave *pending = host->staged_resource_saves.getptr(resource_keys[i]);
		if (pending == nullptr) {
			continue;
		}
		ResourceHandleStatus status = ResourceHandleStatus::UNKNOWN;
		Resource *resource = host->resource_store.resolve(pending->handle, p_session_id, status);
		if (resource != nullptr) {
			host->resource_store.assign_path(pending->handle, pending->path);
			host->resource_store.bump_revision(pending->handle);
		}
		host->staged_resource_saves.erase(resource_keys[i]);
	}

	// G231: the scene file is now on disk; mark the editor tab clean and
	// refresh the editor filesystem without re-running the scene save.
#ifdef TOOLS_ENABLED
	Vector<String> scene_keys;
	for (const KeyValue<String, AgentHost::StagedSceneSave> &entry : host->staged_scene_saves) {
		if (entry.key.begins_with(prefix)) {
			scene_keys.push_back(entry.key);
		}
	}
	for (int i = 0; i < scene_keys.size(); i++) {
		const AgentHost::StagedSceneSave *pending = host->staged_scene_saves.getptr(scene_keys[i]);
		if (pending == nullptr) {
			continue;
		}
		EditorData &editor_data = EditorNode::get_editor_data();
		Node *scene_root = pending->scene_index >= 0 && pending->scene_index < editor_data.get_edited_scene_count()
				? editor_data.get_edited_scene_root(pending->scene_index)
				: nullptr;
		if (scene_root != nullptr && scene_root->get_scene_file_path() == pending->path) {
			const String absolute = ProjectSettings::get_singleton()->globalize_path(pending->path);
			editor_data.set_scene_modified_time(pending->scene_index, FileAccess::get_modified_time(absolute));
			editor_data.set_scene_as_saved(pending->scene_index);
			if (EditorFileSystem *file_system = EditorFileSystem::get_singleton()) {
				file_system->update_file(pending->path);
			}
			if (EditorSceneTabs::get_singleton() != nullptr) {
				EditorSceneTabs::get_singleton()->update_scene_tabs();
			}
			invalidate_scene_cache(pending->path);
		}
		host->staged_scene_saves.erase(scene_keys[i]);
	}
#endif

	// G292: applying a staged text file writes bytes the editor filesystem has
	// never seen. Without this the next resource.query answers not_found for a
	// script that is already on disk, so the model concludes its write failed
	// even though the bytes landed.
#ifdef TOOLS_ENABLED
	Vector<String> refreshed;
	{
		const int prefix_len = prefix.length();
		for (int i = 0; i < keys.size(); i++) {
			refreshed.push_back(keys[i].substr(prefix_len));
		}
	}
	workspace_util::refresh_engine_files(refreshed);
	for (int i = 0; i < script_tabs_to_open.size(); i++) {
		if (ensure_open_script_text(script_tabs_to_open[i])) {
			flash_open_script_text(script_tabs_to_open[i]);
		}
	}
#endif

	for (int i = 0; i < keys.size(); i++) {
		host->staged_files.erase(keys[i]);
	}
	Dictionary out;
	out["ok"] = true;
	out["applied"] = files.size();
	out["files"] = files;
	out["conflicts"] = conflicts;
	return out;
}

} // namespace agent
