#pragma once

#include "core/tool.h"

namespace agent {

ToolResult tool_agent_spawn(ToolContext &p_ctx);
ToolResult tool_agent_wait(ToolContext &p_ctx);
ToolResult tool_agent_cancel(ToolContext &p_ctx);
ToolResult tool_agent_team(ToolContext &p_ctx);

} // namespace agent
