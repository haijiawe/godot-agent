#pragma once

#include "core/tool.h"

namespace agent {

ToolResult tool_engine_classdb(ToolContext &p_ctx);
ToolResult tool_engine_info(ToolContext &p_ctx);
ToolResult tool_engine_monitor(ToolContext &p_ctx);
ToolResult tool_engine_call(ToolContext &p_ctx);
ToolResult tool_engine_expression(ToolContext &p_ctx);
ToolResult tool_engine_static(ToolContext &p_ctx);
ToolResult tool_engine_object(ToolContext &p_ctx);
ToolResult tool_engine_quit(ToolContext &p_ctx);
ToolResult tool_engine_settings(ToolContext &p_ctx);
ToolResult tool_engine_render(ToolContext &p_ctx);
ToolResult tool_engine_build(ToolContext &p_ctx);
void engine_build_cleanup();
ToolResult tool_engine_relaunch(ToolContext &p_ctx);

} // namespace agent
