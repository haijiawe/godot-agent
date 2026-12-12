#pragma once

#include "core/tool.h"

namespace agent {

ToolResult tool_project_query(ToolContext &p_ctx);
ToolResult tool_project_acceptance(ToolContext &p_ctx);
ToolResult tool_project_acceptance_scaffold(ToolContext &p_ctx);
ToolResult tool_project_setting(ToolContext &p_ctx);
ToolResult tool_project_plugin(ToolContext &p_ctx);
ToolResult tool_project_input(ToolContext &p_ctx);
ToolResult tool_project_autoload(ToolContext &p_ctx);

ToolResult tool_export_preset(ToolContext &p_ctx);
ToolResult tool_export_run(ToolContext &p_ctx);

} // namespace agent
