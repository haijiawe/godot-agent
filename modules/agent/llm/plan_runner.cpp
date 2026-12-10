#include "llm/plan_runner.h"

namespace agent {

namespace {

Dictionary _result_data(const Dictionary &p_result) {
	const Variant value = p_result.get("data", Variant());
	return value.get_type() == Variant::DICTIONARY ? Dictionary(value) : Dictionary();
}

} // namespace

void PlanRunner::reset() {
	_reset_counters();
	plan_id = String();
	last_state = String();
	stop_reason = String();
	plan_done = false;
}

void PlanRunner::configure(bool p_enabled, int p_max_repair_rounds) {
	enabled = p_enabled;
	max_repair_rounds = CLAMP(p_max_repair_rounds, 0, 12);
}

void PlanRunner::_reset_counters() {
	repair_round = 0;
	verify_prompts = 0;
	nudges = 0;
	stop_reason = String();
	plan_done = false;
	has_pending = false;
	pending_kind = String();
	pending_text = String();
	last_nudge = String();
}

void PlanRunner::_queue(const String &p_kind, const String &p_text) {
	if (has_pending || !stop_reason.is_empty()) {
		return;
	}
	has_pending = true;
	pending_kind = p_kind;
	pending_text = p_text;
}

void PlanRunner::observe(const Dictionary &p_task, const String &p_tool, const Dictionary &p_result) {
	if (!enabled) {
		return;
	}
	if (p_task.is_empty()) {
		if (!plan_id.is_empty()) {
			_reset_counters();
			plan_id = String();
			last_state = String();
		}
		return;
	}

	const String task_id = String(p_task.get("task_id", String()));
	if (!task_id.is_empty() && task_id != plan_id) {
		_reset_counters();
		plan_id = task_id;
		last_state = String();
	}
	const String state = String(p_task.get("state", "planning"));
	const Dictionary data = _result_data(p_result);

	if (state == "done") {
		if (!plan_done) {
			plan_done = true;
			_queue("plan_complete", "The plan is complete. Summarize what changed and cite the verification evidence. Do not call more tools.");
		}
		last_state = state;
		return;
	}

	if (state == "verifying") {
		if (p_tool == "task.verify") {
			if (!bool(p_result.get("ok", false))) {
				if (repair_round < max_repair_rounds) {
					repair_round++;
					_queue("verify_error", "task.verify failed. Read the error, fix the evidence or the implementation, then call task.verify again. Repair round " + itos(repair_round) + "/" + itos(max_repair_rounds) + ".");
				} else {
					stop_reason = "repair_budget_exhausted";
				}
			} else if (String(data.get("status", "")) == "verified") {
				if (repair_round < max_repair_rounds) {
					repair_round++;
					_queue("acceptance_failed", "Some acceptance criteria are still failing. Inspect the failed criteria, repair the implementation, and verify again. Repair round " + itos(repair_round) + "/" + itos(max_repair_rounds) + ".");
				} else {
					stop_reason = "repair_budget_exhausted";
				}
			}
		} else if (last_state != "verifying") {
			verify_prompts++;
			_queue("verify_required", "All plan steps are done. Call task.verify with evidence_call_ids taken from successful step evidence. Do not mark an acceptance criterion passed without evidence.");
		}
	} else if (state == "repairing" || state == "failed") {
		if (last_state != state || !bool(p_result.get("ok", false))) {
			if (repair_round < max_repair_rounds) {
				repair_round++;
				_queue("repair", "One or more plan steps failed. Inspect the failed step and its error code, repair it, then continue. Repair round " + itos(repair_round) + "/" + itos(max_repair_rounds) + ".");
			} else {
				stop_reason = "repair_budget_exhausted";
			}
		}
	}
	last_state = state;
}

Dictionary PlanRunner::before_continue(const Dictionary &p_task) {
	Dictionary out;
	if (!stop_reason.is_empty()) {
		out["action"] = "stop";
		out["reason"] = stop_reason;
		return out;
	}
	if (has_pending) {
		has_pending = false;
		nudges++;
		last_nudge = pending_kind;
		out["action"] = "nudge";
		out["kind"] = pending_kind;
		out["message"] = pending_text;
		return out;
	}
	out["action"] = "continue";
	return out;
}

Dictionary PlanRunner::status(const Dictionary &p_task) const {
	Dictionary out;
	out["enabled"] = enabled;
	out["plan_id"] = plan_id;
	out["state"] = p_task.get("state", String());
	out["repair_round"] = repair_round;
	out["max_repair_rounds"] = max_repair_rounds;
	out["verify_prompts"] = verify_prompts;
	out["nudges"] = nudges;
	out["plan_done"] = plan_done;
	out["stop_reason"] = stop_reason;
	out["last_nudge"] = last_nudge;
	if (!p_task.is_empty()) {
		out["step_count"] = p_task.get("step_count", 0);
		out["acceptance_count"] = p_task.get("acceptance_count", 0);
		out["acceptance_passed"] = p_task.get("acceptance_passed", 0);
	}
	return out;
}

} // namespace agent
