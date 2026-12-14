#pragma once

#include "core/tool.h"

namespace agent {

ToolResult tool_editor_scene_tabs(ToolContext &p_ctx);
ToolResult tool_editor_script_state(ToolContext &p_ctx);
ToolResult tool_resource_import_queue(ToolContext &p_ctx);
ToolResult tool_editor_run_state(ToolContext &p_ctx);

} // namespace agent
