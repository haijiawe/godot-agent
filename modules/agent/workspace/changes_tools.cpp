#include "workspace/changes_tools.h"

#include "agent_host.h"

namespace agent {

namespace {

int _pending_count(AgentHost *p_host, const String &p_session_id) {
	if (p_host == nullptr || p_session_id.is_empty()) {
		return 0;
	}
	return p_host->list_staged_files(p_session_id).size();
}

} // namespace

// These act on the calling session, not on the chat's LLM session: an external
// client or a sub-agent stages under its own session id and must be able to
// finish that work itself. The dock's 保留 button still uses the chat-level
// llm_keep_writes(), which also records UndoRedo.
ToolResult tool_changes_keep(ToolContext &p_ctx) {
	AgentHost *host = p_ctx.host;
	if (host == nullptr) {
		return ToolResult::failure("precondition_failed", "agent host is not available");
	}
	if (p_ctx.session_id.is_empty()) {
		return ToolResult::failure("precondition_failed", "changes.keep needs a session; pass session_id");
	}

	Dictionary data;
	data["dry_run"] = p_ctx.dry_run;
	data["pending_before"] = _pending_count(host, p_ctx.session_id);
	if (p_ctx.dry_run) {
		return ToolResult::success(data);
	}

	const Dictionary result = host->apply_staged_files(p_ctx.session_id);
	if (!bool(result.get("ok", false))) {
		Dictionary failure_data;
		failure_data["applied"] = 0;
		failure_data["files"] = result.get("files", Array());
		failure_data["conflicts"] = result.get("conflicts", Array());
		failure_data["pending"] = _pending_count(host, p_ctx.session_id);
		failure_data["fix"] = "a staged change no longer matches the project; fix the conflict and call changes.keep again, or changes.revert";
		return ToolResult::failure(String(result.get("code", "write_failed")),
				String(result.get("message", "could not apply staged changes")), failure_data);
	}

	data["applied"] = result.get("applied", 0);
	data["files"] = result.get("files", Array());
	data["pending"] = _pending_count(host, p_ctx.session_id);
	return ToolResult::success(data);
}

ToolResult tool_changes_revert(ToolContext &p_ctx) {
	AgentHost *host = p_ctx.host;
	if (host == nullptr) {
		return ToolResult::failure("precondition_failed", "agent host is not available");
	}
	if (p_ctx.session_id.is_empty()) {
		return ToolResult::failure("precondition_failed", "changes.revert needs a session; pass session_id");
	}

	Dictionary data;
	data["dry_run"] = p_ctx.dry_run;
	data["pending_before"] = _pending_count(host, p_ctx.session_id);
	if (p_ctx.dry_run) {
		return ToolResult::success(data);
	}

	const Dictionary result = host->discard_staged_files(p_ctx.session_id);
	data["reverted"] = result.get("discarded", 0);
	data["pending"] = _pending_count(host, p_ctx.session_id);
	return ToolResult::success(data);
}

} // namespace agent
