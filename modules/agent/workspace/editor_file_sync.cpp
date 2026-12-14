/**************************************************************************/
/*  editor_file_sync.cpp                                                  */
/**************************************************************************/
#include "workspace/editor_file_sync.h"

#include "core/config/project_settings.h"
#include "core/io/file_access.h"
#include "core/os/os.h"

#ifdef TOOLS_ENABLED
#include "editor/editor_data.h"
#include "editor/editor_node.h"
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

} // namespace agent