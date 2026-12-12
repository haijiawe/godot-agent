#pragma once

#include "core/string/ustring.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"

namespace agent {

// Every tool that changes the project has a visible counterpart in the editor:
// a node to select, a script to open, a file to reveal, a scene tab to focus. Without
// this layer the agent's work exists only on disk and in its own chat panel, and
// the editor the user is looking at never moves. This runs the counterpart after a
// successful call and reports which editor actions actually happened.
namespace EditorPresentation {

// Applies the editor-visible side effect of a finished tool call.
// Returns an array of {kind, target, ok} dictionaries, one per attempted action,
// so the dock can show "opened script", "selected node", "revealed file" next to
// the tool row instead of only a file path.
Array apply(const String &p_tool, const Dictionary &p_args, const Dictionary &p_result);

} // namespace EditorPresentation

} // namespace agent
