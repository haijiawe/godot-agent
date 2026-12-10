#pragma once

#include "core/tool.h"

namespace agent {

ToolResult tool_scene_query(ToolContext &p_ctx);
void invalidate_scene_cache(const String &p_path = String());
void clear_scene_cache();

} // namespace agent
