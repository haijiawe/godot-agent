#pragma once

#include "core/tool.h"

namespace agent {

ToolResult tool_runtime_run(ToolContext &p_ctx);
ToolResult tool_runtime_input(ToolContext &p_ctx);
ToolResult tool_runtime_time(ToolContext &p_ctx);
ToolResult tool_runtime_scene(ToolContext &p_ctx);
ToolResult tool_runtime_step(ToolContext &p_ctx);
ToolResult tool_runtime_command(ToolContext &p_ctx);
ToolResult tool_runtime_script(ToolContext &p_ctx);
ToolResult tool_runtime_audio(ToolContext &p_ctx);
ToolResult tool_runtime_animation(ToolContext &p_ctx);
ToolResult tool_runtime_object(ToolContext &p_ctx);
ToolResult tool_runtime_ui(ToolContext &p_ctx);
ToolResult tool_runtime_capture(ToolContext &p_ctx);
ToolResult tool_runtime_pick(ToolContext &p_ctx);
ToolResult tool_runtime_wait(ToolContext &p_ctx);
ToolResult tool_runtime_stats(ToolContext &p_ctx);
ToolResult tool_runtime_multiplayer(ToolContext &p_ctx);
ToolResult tool_runtime_xr(ToolContext &p_ctx);
ToolResult tool_playtest_run(ToolContext &p_ctx);

} // namespace agent
