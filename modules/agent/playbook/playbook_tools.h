#pragma once

#include "core/tool.h"

namespace agent {

// playbook.list / load / check. A playbook is the "how an expert does it" text
// for one domain: written by hand, shipped compiled in, overridable per project.
// `check` is the part that keeps them honest - it resolves every tool name a
// playbook claims against the live registry and every role against the active
// team policy, so a procedure cannot cite a tool that does not exist.
ToolResult tool_playbook_list(ToolContext &p_ctx);
ToolResult tool_playbook_load(ToolContext &p_ctx);
ToolResult tool_playbook_check(ToolContext &p_ctx);

} // namespace agent