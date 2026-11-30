#include "runtime/runtime_tool.h"

#include "agent_host.h"
#include "runtime/runtime_manager.h"

namespace agent {

ToolResult tool_runtime_run(ToolContext &p_ctx) {
	if (p_ctx.host == nullptr || p_ctx.host->get_runtime() == nullptr) {
		return ToolResult::failure("runtime_unavailable", "runtime manager is not initialized");
	}
	return p_ctx.host->get_runtime()->run(p_ctx.args, p_ctx.session_id);
}

} // namespace agent
