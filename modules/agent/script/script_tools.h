#pragma once

#include "core/tool.h"

namespace agent {

ToolResult tool_script_run(ToolContext &p_ctx);
ToolResult tool_script_rename_symbol(ToolContext &p_ctx);
ToolResult tool_script_format(ToolContext &p_ctx);

} // namespace agent
