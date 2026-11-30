#pragma once

#include "core/tool.h"

namespace agent {

ToolResult tool_git_checkpoint(ToolContext &p_ctx);
ToolResult tool_git_restore(ToolContext &p_ctx);

} // namespace agent
