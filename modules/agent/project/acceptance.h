#pragma once

#include "core/variant/dictionary.h"

namespace agent {

// G295: an acceptance contract is a machine-readable "definition of done" that
// lives inside the project at res://.agent/acceptance.json. It exists because a
// natural-language brief can be ignored: the G293 real-model run registered
// `breakout_state` and then self-tested with `breakout_state`, so its own
// playtest passed while the harness looked for `playtest_state` and saw
// nothing. A contract the tools can check closes that loop for any model.
//
// Shape (all keys optional except one of files/main_scene/commands/source_regex):
// {
//   "name": "breakout",
//   "files": ["breakout/main.tscn"],
//   "main_scene": "res://breakout/main.tscn",
//   "commands": ["playtest_state"],
//   "source_regex": [
//     {"file": "breakout/*.gd", "pattern": "BRICK_ROWS\\s*:?=\\s*4",
//      "why": "砖块必须 4 行", "severity": "warn"}
//   ]
// }
//
// `commands` means: some .gd under the project must call
// register_command("<name>", ...). `source_regex.file` is a path glob relative
// to the project root ("*" does not cross "/", "**" does). `severity` defaults
// to "error"; a "warn" violation is reported but does not flip `ok`.

Dictionary acceptance_load_contract(const String &p_project_root);

// Static check against the contract. Returns
// { present, ok, path, project_root, violations[], errors, warnings,
//   commands_required[], commands_found[] }.
// `ok` is true when the contract is absent or has no error-severity violation,
// so a project without a contract never blocks anyone.
Dictionary acceptance_check(const String &p_project_root);

// Human-readable Chinese one-liner for one violation entry. Kept here so the
// tool output, the playtest preflight and the LLM turn gate render the same
// text.
String acceptance_violation_line(const Dictionary &p_violation);

// G296: the team's "definition of done" also needs an execution, not just
// files. A team lead could ship a scene whose script fails in `_ready`
// (register_command got two arguments instead of three), never run the game,
// and still report success. These two helpers let the host demand a fresh
// successful playtest before an orchestrator may finish:
// - scan_commands: every register_command("<name>", ...) name found in *.gd;
// - newest_source_mtime: newest mtime (unix seconds) of project.godot, *.gd and
//   *.tscn, i.e. "when was the delivered product last touched".
Array acceptance_scan_commands(const String &p_project_root);
double acceptance_newest_source_mtime(const String &p_project_root);
// G296: agents normally rewrite res://project.godot as text, which leaves the
// editor's in-memory ProjectSettings stale. Static checks and playtest scene
// resolution must read the value the game process will actually see.
String acceptance_project_main_scene(const String &p_project_root);

} // namespace agent
