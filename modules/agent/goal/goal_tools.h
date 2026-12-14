#pragma once

#include "core/tool.h"

namespace agent {

// goal.start / goal.status / goal.end. The goal itself is journal state (see
// goal/goal_model.h); these tools are only the hands that write the three rows.
ToolResult tool_goal_start(ToolContext &p_ctx);
ToolResult tool_goal_status(ToolContext &p_ctx);
ToolResult tool_goal_end(ToolContext &p_ctx);

} // namespace agent