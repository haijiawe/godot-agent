#pragma once

#include "core/tool.h"

namespace agent {

ToolResult tool_task_plan(ToolContext &p_ctx);
ToolResult tool_task_status(ToolContext &p_ctx);
ToolResult tool_task_verify(ToolContext &p_ctx);
ToolResult tool_task_cleanup(ToolContext &p_ctx);

} // namespace agent
