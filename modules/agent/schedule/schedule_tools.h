#pragma once

#include "core/tool.h"

namespace agent {

// schedule.add / list / due / mark_run / run_now / pause / remove. The library
// only answers "what is due"; delivering the prompt is the host's job (see
// AgentHost::schedule_tick), which is why these tools can be tested against a
// hand-written instant table.
ToolResult tool_schedule_add(ToolContext &p_ctx);
ToolResult tool_schedule_list(ToolContext &p_ctx);
ToolResult tool_schedule_due(ToolContext &p_ctx);
ToolResult tool_schedule_mark_run(ToolContext &p_ctx);
ToolResult tool_schedule_run_now(ToolContext &p_ctx);
ToolResult tool_schedule_pause(ToolContext &p_ctx);
ToolResult tool_schedule_remove(ToolContext &p_ctx);

} // namespace agent