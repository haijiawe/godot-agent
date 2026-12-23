/**************************************************************************/
/*  editor_file_sync.cpp                                                  */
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

#include "workspace/editor_file_sync.h"

#include "workspace/workspace_util.h"

#include "core/config/project_settings.h"
#include "core/io/file_access.h"
#include "core/os/os.h"
#include "core/os/thread.h"

#ifdef TOOLS_ENABLED
#include "editor/editor_data.h"
#include "editor/editor_interface.h"
#include "editor/editor_node.h"
#include "editor/script/script_editor_plugin.h"
#endif

namespace agent {

#ifdef TOOLS_ENABLED
static String _normalized(const String &p_path) {
	return p_path.replace("\\", "/").simplify_path();
}
#endif

void note_written_file(const String &p_absolute) {
	// Negative control for tests/g275_file_sync.py: with the switch set the probe
	// must fail, which is what keeps the probe from passing by construction.
	if (OS::get_singleton()->has_environment("AGENT_DISABLE_EDITOR_FILE_SYNC")) {
		return;
	}
#ifdef TOOLS_ENABLED
	if (p_absolute.is_empty()) {
		return;
	}
	// Games built without the editor still compile this module; there is no
	// watcher to inform there.
	EditorNode *editor = EditorNode::get_singleton();
	ProjectSettings *settings = ProjectSettings::get_singleton();
	if (editor == nullptr || settings == nullptr) {
		return;
	}
	const String path = _normalized(p_absolute);
	if (path == _normalized(settings->get_resource_path().path_join("project.godot"))) {
		// Re-reading does two things at once: the keys the agent just wrote land
		// in the editor's in-memory settings, and the load restamps the
		// last-saved time that EditorNode::_scan_external_changes compares with.
		settings->load_custom(path);
		return;
	}
	ScriptEditor *script_editor = ScriptEditor::get_singleton();
	if (script_editor != nullptr) {
		const String logical = settings->localize_path(path);
		if (logical.begins_with("res://") && script_editor->sync_open_text_resource_from_disk(logical)) {
			return;
		}
	}
	EditorData &data = EditorNode::get_editor_data();
	for (int i = 0; i < data.get_edited_scene_count(); i++) {
		const String scene_path = data.get_scene_path(i);
		if (scene_path.is_empty()) {
			continue;
		}
		if (_normalized(settings->globalize_path(scene_path)) == path) {
			data.set_scene_modified_time(i, FileAccess::get_modified_time(path));
			return;
		}
	}
#else
	(void)p_absolute;
#endif
}

bool is_script_text_path(const String &p_logical) {
	const String extension = p_logical.get_extension().to_lower();
	return extension == "gd" || extension == "cs";
}

bool read_open_script_text(const String &p_logical, String &r_text, bool &r_unsaved) {
	r_unsaved = false;
#ifdef TOOLS_ENABLED
	// ScriptEditor is a main-thread-only editor singleton. workspace.read is
	// declared thread="worker" and may run inside a parallel tool batch, so a
	// worker must fall back to the file on disk instead of touching the editor.
	if (!Thread::is_main_thread()) {
		return false;
	}
	ScriptEditor *script_editor = ScriptEditor::get_singleton();
	if (script_editor == nullptr) {
		return false;
	}
	return script_editor->get_open_text_resource_text(p_logical, r_text, r_unsaved);
#else
	(void)p_logical;
	(void)r_text;
	return false;
#endif
}

bool ensure_open_script_text(const String &p_logical) {
#ifdef TOOLS_ENABLED
	ScriptEditor *script_editor = ScriptEditor::get_singleton();
	if (script_editor == nullptr || !script_editor->ensure_open_text_resource(p_logical)) {
		return false;
	}
	EditorInterface *ei = EditorInterface::get_singleton();
	if (ei != nullptr) {
		// Bring the Script main screen forward so code written by the agent is
		// actually visible instead of landing in a hidden dock.
		ei->set_main_screen_editor("Script");
	}
	return true;
#else
	(void)p_logical;
	return false;
#endif
}

bool flash_open_script_text(const String &p_logical) {
#ifdef TOOLS_ENABLED
	ScriptEditor *script_editor = ScriptEditor::get_singleton();
	return script_editor != nullptr && script_editor->flash_open_text_resource(p_logical);
#else
	(void)p_logical;
	return false;
#endif
}

bool close_clean_script_text(const String &p_logical, bool &r_was_dirty) {
	r_was_dirty = false;
#ifdef TOOLS_ENABLED
	ScriptEditor *script_editor = ScriptEditor::get_singleton();
	return script_editor != nullptr && script_editor->close_clean_text_resource(p_logical, r_was_dirty);
#else
	(void)p_logical;
	return true;
#endif
}

bool write_open_script_text(const String &p_logical, const String &p_text, String &r_error) {
	r_error = String();
#ifdef TOOLS_ENABLED
	ScriptEditor *script_editor = ScriptEditor::get_singleton();
	if (script_editor == nullptr) {
		return false;
	}
	return script_editor->replace_open_text_resource_text(p_logical, p_text, r_error);
#else
	(void)p_logical;
	(void)p_text;
	r_error = "script editor is not available outside an editor build";
	return false;
#endif
}

bool write_script_text_file(const String &p_logical, const String &p_absolute, const String &p_text,
		bool p_bom, bool &r_via_editor, String &r_code, String &r_message) {
	r_via_editor = false;
	r_code = String();
	r_message = String();
	if (is_script_text_path(p_logical)) {
		ensure_open_script_text(p_logical);
		String open_text;
		bool open_unsaved = false;
		if (read_open_script_text(p_logical, open_text, open_unsaved)) {
			String editor_error;
			if (write_open_script_text(p_logical, p_text, editor_error)) {
				r_via_editor = true;
				return true;
			}
			r_code = "write_failed";
			r_message = editor_error.is_empty() ? "script editor write failed" : editor_error;
			return false;
		}
	}
	const String parent = p_absolute.get_base_dir();
	if (!parent.is_empty() && !workspace_util::make_dir_recursive(parent, r_code, r_message)) {
		return false;
	}
	if (!workspace_util::write_file_bytes(p_absolute, workspace_util::text_to_bytes(p_text, p_bom), r_code, r_message)) {
		return false;
	}
	r_code = "ok";
	return true;
}

} // namespace agent
