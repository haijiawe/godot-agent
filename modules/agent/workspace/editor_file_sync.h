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

} // namespace agent

#endif // AGENT_EDITOR_FILE_SYNC_H