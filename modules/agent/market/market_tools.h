#pragma once

#include "core/tool.h"

namespace agent {

// market.search / install / list / uninstall.
//
// This is the install half of a package manager and deliberately not the
// publishing half: an agent that can fetch a plugin, verify its hash and put it
// where the engine looks is useful; an agent that can build and ship archives is
// a release pipeline, which is not what a turn is for.
ToolResult tool_market_search(ToolContext &p_ctx);
ToolResult tool_market_install(ToolContext &p_ctx);
ToolResult tool_market_list(ToolContext &p_ctx);
ToolResult tool_market_uninstall(ToolContext &p_ctx);

} // namespace agent