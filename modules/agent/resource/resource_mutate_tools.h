#pragma once

#include "core/tool.h"

namespace agent {

ToolResult tool_image_mutate(ToolContext &p_ctx);
ToolResult tool_mesh_mutate(ToolContext &p_ctx);
ToolResult tool_multimesh_mutate(ToolContext &p_ctx);
ToolResult tool_curve_mutate(ToolContext &p_ctx);

} // namespace agent
