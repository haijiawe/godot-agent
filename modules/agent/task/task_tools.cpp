#include "task/task_tools.h"

#include "agent_host.h"

namespace agent {

ToolResult tool_task_plan(ToolContext &p_ctx) {
	return p_ctx.host->get_task_store().plan(p_ctx.session_id, p_ctx.args, p_ctx.dry_run);
}

ToolResult tool_task_status(ToolContext &p_ctx) {
	return p_ctx.host->get_task_store().status(p_ctx.session_id, p_ctx.args);
}

ToolResult tool_task_verify(ToolContext &p_ctx) {
	return p_ctx.host->get_task_store().verify(p_ctx.session_id, p_ctx.args, p_ctx.dry_run);
}

ToolResult tool_task_cleanup(ToolContext &p_ctx) {
	return p_ctx.host->get_task_store().cleanup(p_ctx.args, p_ctx.dry_run);
}

} // namespace agent
