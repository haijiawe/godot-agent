#pragma once

#include "core/tool.h"

namespace agent {

ToolResult tool_editor_ui_query(ToolContext &p_ctx);
ToolResult tool_editor_ui_edit(ToolContext &p_ctx);
ToolResult tool_editor_ui_act(ToolContext &p_ctx);

} // namespace agent
