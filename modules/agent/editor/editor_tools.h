#pragma once

#include "core/tool.h"

namespace agent {

ToolResult tool_editor_open(ToolContext &p_ctx);
ToolResult tool_editor_selection(ToolContext &p_ctx);
ToolResult tool_editor_undo(ToolContext &p_ctx);

} // namespace agent
