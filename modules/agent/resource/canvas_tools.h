#pragma once

#include "core/tool.h"

namespace agent {

ToolResult tool_canvas_create(ToolContext &p_ctx);
ToolResult tool_canvas_edit(ToolContext &p_ctx);
ToolResult tool_canvas_inspect(ToolContext &p_ctx);
ToolResult tool_canvas_export(ToolContext &p_ctx);

} // namespace agent
