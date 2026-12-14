#pragma once

#include "core/tool.h"

namespace agent {

// Static reference integrity for scenes and the scripts attached to them.
//
// `scene.validate` answers one question the rest of the surface cannot: after a
// node is renamed, moved or deleted, which `$Path`, `get_node("...")`,
// `%Unique` and `[connection]` still point somewhere? Nothing else in the module
// resolves those literals against a scene tree, so a rename silently breaks
// every script that names the node until the game runs.
ToolResult tool_scene_validate(ToolContext &p_ctx);

} // namespace agent