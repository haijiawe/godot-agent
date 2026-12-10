#pragma once

#include "core/tool.h"

namespace agent {

// G292: the review overlay is a transport-level gate, not an instruction to
// the model. An agent that stages writes must be able to finish the job with a
// tool call instead of discovering and clicking the dock's 保留 button.
ToolResult tool_changes_keep(ToolContext &p_ctx);
ToolResult tool_changes_revert(ToolContext &p_ctx);

} // namespace agent
