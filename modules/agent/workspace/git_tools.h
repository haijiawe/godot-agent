#pragma once

#include "core/tool.h"

namespace agent {

ToolResult tool_git_checkpoint(ToolContext &p_ctx);
ToolResult tool_git_restore(ToolContext &p_ctx);
ToolResult tool_git_status(ToolContext &p_ctx);
ToolResult tool_git_diff(ToolContext &p_ctx);
ToolResult tool_git_log(ToolContext &p_ctx);
ToolResult tool_git_commit(ToolContext &p_ctx);

} // namespace agent
