#ifndef AGENT_FONT_TOOLS_H
#define AGENT_FONT_TOOLS_H

#include "core/tool.h"

namespace agent {

ToolResult tool_font_query(ToolContext &p_ctx);
ToolResult tool_font_mutate(ToolContext &p_ctx);
ToolResult tool_font_variant(ToolContext &p_ctx);

} // namespace agent

#endif // AGENT_FONT_TOOLS_H
