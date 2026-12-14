#include "goal/goal_tools.h"

#include "agent_host.h"
#include "goal/goal_model.h"

namespace agent {

namespace {

Dictionary _with_goal(Dictionary p_payload, const Dictionary &p_state) {
	// The tool result carries the folded goal under `goal` so the model sees the
	// same numbers the driver will act on, not a promise about what it wrote.
	p_payload["goal"] = p_state.get("goal", Dictionary());
	return p_payload;
}

} // namespace

ToolResult tool_goal_start(ToolContext &p_ctx) {
	const String text = String(p_ctx.args.get("text", "")).strip_edges();
	const int max_rounds = int(p_ctx.args.get("max_rounds", GOAL_DEFAULT_MAX_ROUNDS));
	if (text.is_empty()) {
		return ToolResult::failure("bad_args", "text is required: say what to keep working on");
	}
	if (max_rounds < 1 || max_rounds > 50) {
		return ToolResult::failure("bad_args", "max_rounds must be between 1 and 50");
	}
	if (p_ctx.host == nullptr) {
		return ToolResult::failure("unsupported", "no host");
	}
	Dictionary out = p_ctx.host->goal_start(p_ctx.chat_id, text, max_rounds);
	if (!bool(out.get("ok", false))) {
		const String code = String(out.get("code", "goal_failed"));
		return ToolResult::failure(code, String(out.get("message", "could not start the goal")), out);
	}
	Dictionary data;
	data["goal"] = out.get("goal", Dictionary());
	data["note"] = "the turn loop opens the next round automatically when this turn ends; call goal.end when the work is finished or blocked";
	return ToolResult::success(data);
}

ToolResult tool_goal_status(ToolContext &p_ctx) {
	if (p_ctx.host == nullptr) {
		return ToolResult::failure("unsupported", "no host");
	}
	Dictionary out = p_ctx.host->goal_state(p_ctx.chat_id);
	if (!bool(out.get("ok", false))) {
		return ToolResult::failure(String(out.get("code", "goal_failed")), String(out.get("message", "")), out);
	}
	const Dictionary goal = out.get("goal", Dictionary());
	if (!bool(goal.get("present", false))) {
		// Absent is a fact, not an error: the model needs to be able to ask
		// "is there a goal?" without being told something broke.
		Dictionary data;
		data["present"] = false;
		data["message"] = "no goal in this chat";
		return ToolResult::success(data);
	}
	Dictionary data;
	data["present"] = true;
	data["goal"] = goal;
	return ToolResult::success(data);
}

ToolResult tool_goal_end(ToolContext &p_ctx) {
	const String reason = String(p_ctx.args.get("reason", "complete")).strip_edges();
	const String note = String(p_ctx.args.get("note", "")).strip_edges();
	GoalStopReason parsed = GoalStopReason::Complete;
	if (!goal_stop_reason_parse(reason, parsed) || parsed == GoalStopReason::Exhausted) {
		// `exhausted` is ours to write when the budget runs out; a model asking
		// to end has one of the three human reasons.
		return ToolResult::failure("bad_args", "reason must be complete, blocked or cancelled");
	}
	if (p_ctx.host == nullptr) {
		return ToolResult::failure("unsupported", "no host");
	}
	Dictionary out = p_ctx.host->goal_end(p_ctx.chat_id, reason, note);
	if (!bool(out.get("ok", false))) {
		return ToolResult::failure(String(out.get("code", "goal_failed")), String(out.get("message", "")), out);
	}
	Dictionary data;
	data["goal"] = out.get("goal", Dictionary());
	return ToolResult::success(data);
}

} // namespace agent