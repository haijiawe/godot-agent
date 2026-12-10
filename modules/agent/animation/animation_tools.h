#pragma once

#include "core/tool.h"

namespace agent {

ToolResult tool_animation_query(ToolContext &p_ctx);
ToolResult tool_animation_mutate(ToolContext &p_ctx);
ToolResult tool_animation_playback(ToolContext &p_ctx);
ToolResult tool_animation_tree_query(ToolContext &p_ctx);
ToolResult tool_animation_tree(ToolContext &p_ctx);
ToolResult tool_animation_tree_graph(ToolContext &p_ctx);

} // namespace agent
