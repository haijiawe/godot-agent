#pragma once

#include "core/tool.h"

namespace agent {

ToolResult tool_shader_query(ToolContext &p_ctx);
ToolResult tool_shader_validate(ToolContext &p_ctx);
ToolResult tool_shader_mutate(ToolContext &p_ctx);

} // namespace agent
