#pragma once

#include "core/tool.h"

namespace agent {

// The `.agent/` design memory (design.md, style.md, assets.toml, decisions.log)
// is injected into every turn but was read-only: an agent that learned *why* a
// decision was made had no way to keep it except rewriting the whole file.
// memory.append adds one entry, refuses the same entry twice, and goes through
// the same review overlay as any other text write.
ToolResult tool_memory_append(ToolContext &p_ctx);

} // namespace agent