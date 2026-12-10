#pragma once

#include "core/tool.h"

namespace agent {

class AgentHost;
class PathSandbox;

// Pure read path: no MainThread-only state, so the external bridge can run it
// on its IO thread for the workspace.read fast path. The caller must have
// already validated p_args against the registered tool schema. When a host and
// session are provided, file reads prefer that session's staged overlay.
ToolResult workspace_read_resolved(const PathSandbox &p_sandbox, const Dictionary &p_args,
		AgentHost *p_host = nullptr, const String &p_session_id = String());
ToolResult tool_workspace_read(ToolContext &p_ctx);

} // namespace agent
