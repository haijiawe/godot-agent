#pragma once

#include "core/tool.h"

namespace agent {

ToolResult tool_sandbox_status(ToolContext &p_ctx);
ToolResult tool_sandbox_probe(ToolContext &p_ctx);

} // namespace agent
