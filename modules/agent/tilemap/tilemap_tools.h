#pragma once

#include "core/tool.h"

namespace agent {

ToolResult tool_tilemap_query(ToolContext &p_ctx);
ToolResult tool_tilemap_mutate(ToolContext &p_ctx);
ToolResult tool_tileset_mutate(ToolContext &p_ctx);
ToolResult tool_mesh_library_mutate(ToolContext &p_ctx);
ToolResult tool_gridmap_query(ToolContext &p_ctx);
ToolResult tool_gridmap_mutate(ToolContext &p_ctx);

} // namespace agent
