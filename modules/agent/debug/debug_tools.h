#pragma once

#include "core/tool.h"

namespace agent {

ToolResult tool_test_run(ToolContext &p_ctx);
ToolResult tool_debug_state(ToolContext &p_ctx);
ToolResult tool_debug_control(ToolContext &p_ctx);

} // namespace agent
