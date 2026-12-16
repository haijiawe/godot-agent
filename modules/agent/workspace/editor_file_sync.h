/**************************************************************************/
/*  editor_file_sync.h                                                    */
/**************************************************************************/
#ifndef AGENT_EDITOR_FILE_SYNC_H
#define AGENT_EDITOR_FILE_SYNC_H

#include "core/string/ustring.h"

namespace agent {

// A tool wrote a file from inside the editor process. The editor's own watcher
// compares file mtimes against stamps it keeps (project settings: last saved
// time, edited scenes: stored modified time), so a write that goes straight to
// disk looks like someone edited the project in another program and the next
// focus-in pops the "Files have been modified outside Godot" modal. Every write
// that can land on a watched file calls this so the stamps follow the write.
void note_written_file(const String &p_absolute);

// Script-editor bridge: when the agent edits a file that is open in the
// ScriptEditor, the editor's own text buffer is the authoritative copy. Reading
// from it lets the agent see unsaved user edits; writing through it (and saving
// through the editor) avoids the "Files have been modified outside Godot"
// modal that fires when a dirty tab's file timestamp changes on disk.
bool is_script_text_path(const String &p_logical);
bool read_open_script_text(const String &p_logical, String &r_text, bool &r_unsaved);
bool ensure_open_script_text(const String &p_logical);
bool flash_open_script_text(const String &p_logical);
bool close_clean_script_text(const String &p_logical, bool &r_was_dirty);
bool write_open_script_text(const String &p_logical, const String &p_text, String &r_error);
// Writes through the ScriptEditor when the file can be hosted there, otherwise
// falls back to a disk write. Creates parent folders as needed.
bool write_script_text_file(const String &p_logical, const String &p_absolute, const String &p_text,
		bool p_bom, bool &r_via_editor, String &r_code, String &r_message);

} // namespace agent

#endif // AGENT_EDITOR_FILE_SYNC_H