#include "subagent_tools.h"

#include "agent_host.h"
#include "core/errors.h"

namespace agent {

namespace {

Vector<String> _strings(const Array &p_values) {
	Vector<String> out;
	for (int i = 0; i < p_values.size(); i++) {
		out.push_back(String(p_values[i]));
	}
	return out;
}

} // namespace

ToolResult tool_agent_spawn(ToolContext &p_ctx) {
	if (p_ctx.host == nullptr) {
		return ToolResult::failure(err::UNSUPPORTED, "AgentHost is not available");
	}
	const String task = String(p_ctx.args.get("task", "")).strip_edges();
	Array roles;
	if (p_ctx.args.get("roles", Variant()).get_type() == Variant::ARRAY) {
		roles = p_ctx.args["roles"];
	}
	const int max_steps = int(p_ctx.args.get("max_steps", 12));
	const int64_t timeout_ms = int64_t(p_ctx.args.get("timeout_ms", 300000));
	// G412 handoff: the parent's own artifacts travel with the work order. Both
	// lists are derived from this session (staged writes plus paths named in
	// successful path-shaped calls), so the member sees what upstream already
	// produced even when the dispatcher forgot to write it down.
	const Dictionary handoff = p_ctx.host->session_handoff(p_ctx.session_id);
	const Array changed = handoff.get("changed", Array());
	const Array touched = handoff.get("touched", Array());
	String task_with_handoff = task;
	if (!changed.is_empty() || !touched.is_empty()) {
		task_with_handoff += "\n\n[handoff / 上游产物]\n";
		if (!changed.is_empty()) {
			task_with_handoff += "written, not yet applied: " + String(", ").join(_strings(changed)) + "\n";
		}
		if (!touched.is_empty()) {
			task_with_handoff += "paths this session used: " + String(", ").join(_strings(touched)) + "\n";
		}
		task_with_handoff += "Read these first. Stay inside your role's scope; ask before editing anything else.";
	}
	if (p_ctx.dry_run) {
		Dictionary preview;
		preview["would_spawn"] = true;
		preview["read_only"] = true;
		preview["roles"] = roles;
		preview["max_steps"] = max_steps;
		preview["timeout_ms"] = timeout_ms;
		preview["task_chars"] = task.length();
		preview["handoff"] = handoff;
		preview["task_chars_with_handoff"] = task_with_handoff.length();
		return ToolResult::success(preview);
	}
	const Dictionary result = p_ctx.host->llm_subagent_spawn(p_ctx.chat_id, p_ctx.session_id, task_with_handoff, roles, max_steps, timeout_ms);
	Dictionary data = result.duplicate();
	data["handoff"] = handoff;
	if (!bool(result.get("ok", false))) {
		return ToolResult::failure(String(result.get("code", err::INTERNAL)), String(result.get("message", "subagent spawn failed")), data);
	}
	return ToolResult::success(data);
}

ToolResult tool_agent_wait(ToolContext &p_ctx) {
	if (p_ctx.host == nullptr) {
		return ToolResult::failure(err::UNSUPPORTED, "AgentHost is not available");
	}
	const String child_id = String(p_ctx.args.get("child_id", "")).strip_edges();
	if (child_id.is_empty()) {
		return ToolResult::failure(err::INVALID_PARAMS, "child_id is required");
	}
	const int wait_ms = int(p_ctx.args.get("timeout_ms", 0));
	const Dictionary result = wait_ms > 0
			? p_ctx.host->llm_subagent_wait_for(p_ctx.chat_id, child_id, wait_ms)
			: p_ctx.host->llm_subagent_wait(p_ctx.chat_id, child_id);
	if (!bool(result.get("ok", false))) {
		return ToolResult::failure(String(result.get("code", err::NOT_FOUND)), String(result.get("message", "subagent not found")), result);
	}
	return ToolResult::success(result);
}

ToolResult tool_agent_cancel(ToolContext &p_ctx) {
	if (p_ctx.host == nullptr) {
		return ToolResult::failure(err::UNSUPPORTED, "AgentHost is not available");
	}
	const String child_id = String(p_ctx.args.get("child_id", "")).strip_edges();
	if (child_id.is_empty()) {
		return ToolResult::failure(err::INVALID_PARAMS, "child_id is required");
	}
	if (p_ctx.dry_run) {
		Dictionary preview;
		preview["would_cancel"] = child_id;
		return ToolResult::success(preview);
	}
	const Dictionary result = p_ctx.host->llm_subagent_cancel(p_ctx.chat_id, child_id, String(p_ctx.args.get("reason", "")));
	if (!bool(result.get("ok", false))) {
		return ToolResult::failure(String(result.get("code", err::NOT_FOUND)), String(result.get("message", "subagent not found")), result);
	}
	return ToolResult::success(result);
}

ToolResult tool_agent_team(ToolContext &p_ctx) {
	if (p_ctx.host == nullptr) {
		return ToolResult::failure(err::UNSUPPORTED, "AgentHost is not available");
	}
	const String action = String(p_ctx.args.get("action", "status")).strip_edges().to_lower();
	if (action != "roster" && action != "catalog" && action != "spawn" && action != "enqueue" && action != "status" && action != "report" && action != "approve" && action != "cancel" && action != "auto_resume") {
		Dictionary data;
		data["action"] = action;
		data["expected"] = "roster|catalog|spawn|enqueue|status|report|approve|cancel|auto_resume";
		return ToolResult::failure(err::INVALID_PARAMS, "unknown agent.team action", data);
	}
	if (action == "auto_resume") {
		const bool enabled = bool(p_ctx.args.get("auto_resume", true));
		if (p_ctx.dry_run) {
			Dictionary preview;
			preview["would_set_auto_resume"] = enabled;
			return ToolResult::success(preview);
		}
		const Dictionary result = p_ctx.host->llm_team_auto_resume(p_ctx.chat_id, enabled);
		if (!bool(result.get("ok", false))) {
			return ToolResult::failure(String(result.get("code", err::PRECONDITION_FAILED)), String(result.get("message", "team auto resume failed")), result);
		}
		return ToolResult::success(result);
	}
	if (action == "roster" || action == "status") {
		const Dictionary result = p_ctx.host->llm_team_status(p_ctx.chat_id);
		if (!bool(result.get("ok", false))) {
			return ToolResult::failure(String(result.get("code", err::PRECONDITION_FAILED)), String(result.get("message", "team status failed")), result);
		}
		return ToolResult::success(result);
	}
	if (action == "catalog") {
		const Dictionary roster = p_ctx.host->llm_team_status(p_ctx.chat_id);
		if (!bool(roster.get("ok", false))) {
			return ToolResult::failure(String(roster.get("code", err::PRECONDITION_FAILED)), String(roster.get("message", "team catalog failed")), roster);
		}
		Dictionary out;
		out["ok"] = true;
		out["code"] = err::OK;
		out["preset"] = roster.get("preset", "");
		out["team_name"] = roster.get("team_name", "");
		out["lead_role"] = roster.get("lead_role", "");
		out["lead"] = roster.get("lead", Dictionary());
		Array members;
		const Array source = roster.get("members", Array());
		for (int i = 0; i < source.size(); i++) {
			if (source[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary member = source[i];
			Dictionary item;
			item["name"] = member.get("name", "");
			item["label"] = member.get("label", "");
			item["description"] = member.get("description", "");
			members.push_back(item);
		}
		out["members"] = members;
		out["member_count"] = members.size();
		out["note"] = TTR("This is a condensed role catalog with role names, labels, and responsibilities; pick a role, then use spawn/enqueue. roster returns the full tool allowlist. Execution roles (qa/performance/level/art/godot, etc.) must actually run the game, capture screenshots, or write the project; when spawning them, set write=true and put the needed tools in write_tools (for example [\"workspace.write\",\"workspace.apply_patch\",\"changes.keep\"] or [\"playtest.run\",\"runtime.capture\"]), otherwise the member can only inspect statically. Every write/execution by a member pauses for lead approval via agent.team action=approve; pass timeout_ms to agent.wait to block for real progress, approve immediately when it returns pending_write, and do not spin.");
		return ToolResult::success(out);
	}
	if (action == "report") {
		const Dictionary result = p_ctx.host->llm_team_report(p_ctx.chat_id);
		if (!bool(result.get("ok", false))) {
			return ToolResult::failure(String(result.get("code", err::PRECONDITION_FAILED)), String(result.get("message", "team report failed")), result);
		}
		return ToolResult::success(result);
	}
	if (action == "approve") {
		const String child_id = String(p_ctx.args.get("child_id", "")).strip_edges();
		if (child_id.is_empty()) {
			return ToolResult::failure(err::INVALID_PARAMS, "child_id is required for agent.team action=approve");
		}
		const bool approve = bool(p_ctx.args.get("approve", true));
		const String reason = String(p_ctx.args.get("reason", ""));
		if (p_ctx.dry_run) {
			Dictionary preview;
			preview["would_approve"] = approve ? child_id : String();
			preview["would_reject"] = approve ? String() : child_id;
			preview["actor"] = "team_lead";
			return ToolResult::success(preview);
		}
		const Dictionary result = p_ctx.host->llm_team_approve(p_ctx.chat_id, child_id, approve, reason);
		if (!bool(result.get("ok", false))) {
			return ToolResult::failure(String(result.get("code", err::PRECONDITION_FAILED)), String(result.get("message", "team approval failed")), result);
		}
		return ToolResult::success(result);
	}
	if (action == "cancel") {
		const String child_id = String(p_ctx.args.get("child_id", "")).strip_edges();
		const String task_id = String(p_ctx.args.get("task_id", "")).strip_edges();
		if (p_ctx.dry_run) {
			Dictionary preview;
			if (!task_id.is_empty()) {
				preview["would_cancel_task"] = task_id;
			} else {
				preview["would_cancel"] = child_id.is_empty() ? TTR("All running members and the pending queue") : child_id;
			}
			return ToolResult::success(preview);
		}
		const Dictionary result = p_ctx.host->llm_team_cancel(p_ctx.chat_id, child_id, task_id);
		if (!bool(result.get("ok", false))) {
			return ToolResult::failure(String(result.get("code", err::NOT_FOUND)), String(result.get("message", "team cancel failed")), result);
		}
		return ToolResult::success(result);
	}

	const Variant tasks_value = p_ctx.args.get("tasks", Variant());
	if (tasks_value.get_type() != Variant::ARRAY) {
		return ToolResult::failure(err::INVALID_PARAMS, "tasks must be an array of {role, task} objects");
	}
	const Array tasks = tasks_value;
	const bool enqueue = action == "enqueue";
	const int max_tasks = enqueue ? 16 : 4;
	if (tasks.is_empty() || tasks.size() > max_tasks) {
		return ToolResult::failure(err::INVALID_PARAMS, enqueue ? "tasks must have 1..16 entries for enqueue" : "tasks must have 1..4 entries for spawn");
	}
	const int max_steps = int(p_ctx.args.get("max_steps", 12));
	const int64_t timeout_ms = int64_t(p_ctx.args.get("timeout_ms", 300000));
	Array roles;
	int write_count = 0;
	for (int i = 0; i < tasks.size(); i++) {
		if (tasks[i].get_type() != Variant::DICTIONARY) {
			return ToolResult::failure(err::INVALID_PARAMS, "each team task must be an object");
		}
		const Dictionary task = tasks[i];
		const String role = String(task.get("role", "")).strip_edges();
		const String text = String(task.get("task", "")).strip_edges();
		if (role.is_empty() || text.is_empty()) {
			return ToolResult::failure(err::INVALID_PARAMS, "each team task needs role and task");
		}
		const bool write = bool(task.get("write", false));
		if (write) {
			write_count++;
		} else if (!Array(task.get("write_tools", Array())).is_empty() || !Array(task.get("write_paths", Array())).is_empty()) {
			return ToolResult::failure(err::INVALID_PARAMS, "write_tools/write_paths require write=true");
		}
		roles.push_back(role);
	}
	if (p_ctx.dry_run) {
		const Dictionary roster = p_ctx.host->llm_team_status(p_ctx.chat_id);
		if (!bool(roster.get("ok", false))) {
			return ToolResult::failure(String(roster.get("code", err::PRECONDITION_FAILED)), String(roster.get("message", "team status failed")), roster);
		}
		const Array members = roster.get("members", Array());
		for (int i = 0; i < roles.size(); i++) {
			const String role = String(roles[i]);
			if (role == "admin" || role == "orchestrator") {
				Dictionary data;
				data["role"] = role;
				return ToolResult::failure(err::POLICY_DENIED, "admin and orchestrator cannot be spawned as team members", data);
			}
			bool known = false;
			for (int j = 0; j < members.size(); j++) {
				if (members[j].get_type() == Variant::DICTIONARY && String(Dictionary(members[j]).get("name", "")) == role) {
					known = true;
					break;
				}
			}
			if (!known) {
				Dictionary data;
				data["role"] = role;
				data["available"] = members;
				return ToolResult::failure(err::INVALID_PARAMS, "unknown team role", data);
			}
		}
		Dictionary preview;
		if (enqueue) {
			preview["would_enqueue"] = tasks.size();
			preview["auto_dispatch"] = true;
		} else {
			preview["would_spawn"] = tasks.size();
		}
		preview["roles"] = roles;
		preview["max_steps"] = max_steps;
		preview["timeout_ms"] = timeout_ms;
		preview["read_only"] = write_count == 0;
		preview["write_count"] = write_count;
		if (write_count > 0) {
			preview["approval"] = TTR("The lead must approve each write with agent.team action=approve");
		}
		return ToolResult::success(preview);
	}
	const Dictionary result = enqueue
			? p_ctx.host->llm_team_enqueue(p_ctx.chat_id, p_ctx.session_id, tasks, max_steps, timeout_ms)
			: p_ctx.host->llm_team_spawn(p_ctx.chat_id, p_ctx.session_id, tasks, max_steps, timeout_ms);
	if (!bool(result.get("ok", false))) {
		return ToolResult::failure(String(result.get("code", err::INTERNAL)), String(result.get("message", enqueue ? "team enqueue failed" : "team spawn failed")), result);
	}
	return ToolResult::success(result);
}

} // namespace agent
