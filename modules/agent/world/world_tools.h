#pragma once

#include "core/tool.h"

namespace agent {

ToolResult tool_navigation_query(ToolContext &p_ctx);
ToolResult tool_navigation_bake(ToolContext &p_ctx);
ToolResult tool_physics_query(ToolContext &p_ctx);
ToolResult tool_physics_mutate(ToolContext &p_ctx);
ToolResult tool_world_query(ToolContext &p_ctx);
ToolResult tool_world_mutate(ToolContext &p_ctx);
ToolResult tool_particles_query(ToolContext &p_ctx);
ToolResult tool_particles_mutate(ToolContext &p_ctx);

} // namespace agent
