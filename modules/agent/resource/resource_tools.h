#pragma once

#include "core/tool.h"

namespace agent {

ToolResult tool_resource_query(ToolContext &p_ctx);
ToolResult tool_resource_mutate(ToolContext &p_ctx);
ToolResult tool_resource_save(ToolContext &p_ctx);
ToolResult tool_resource_release(ToolContext &p_ctx);
ToolResult tool_resource_import_settings(ToolContext &p_ctx);
ToolResult tool_resource_import_status(ToolContext &p_ctx);

} // namespace agent
