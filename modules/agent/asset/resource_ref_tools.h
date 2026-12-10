#pragma once

#include "core/tool.h"

namespace agent {

ToolResult tool_resource_references(ToolContext &p_ctx);
ToolResult tool_resource_relocate(ToolContext &p_ctx);
ToolResult tool_resource_delete(ToolContext &p_ctx);

} // namespace agent
