#pragma once

#include "core/tool.h"

namespace agent {

// Registers the data-driven plugin surface. Plugin manifests are scanned from
// res://.agent/plugins and user://agent/plugins on every call, so adding or
// editing a plugin does not require rebuilding the editor.
void register_plugin_tools(ToolRegistry &r_registry);

ToolResult tool_plugin_list(ToolContext &p_ctx);
ToolResult tool_plugin_call(ToolContext &p_ctx);

} // namespace agent
