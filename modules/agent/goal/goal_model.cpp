#include "goal/goal_model.h"

#include "core/variant/variant.h"

namespace agent {

const char *const GOAL_CONTINUATION_PROMPT = "继续推进目标：{goal}。给出下一个具体步骤并执行；如果目标已完成，说明完成并停止；如果被阻塞，说明阻塞原因并停止。";

String goal_status_name(GoalStatus p_status) {
	switch (p_status) {
		case GoalStatus::Active:
			return "active";
		case GoalStatus::Complete:
			return "complete";
		case GoalStatus::Blocked:
			return "blocked";
		case GoalStatus::Cancelled:
			return "cancelled";
		case GoalStatus::Exhausted:
			return "exhausted";
	}
	return "active";
}

bool goal_status_parse(const String &p_text, GoalStatus &r_status) {
	if (p_text == "active") {
		r_status = GoalStatus::Active;
	} else if (p_text == "complete") {
		r_status = GoalStatus::Complete;
	} else if (p_text == "blocked") {
		r_status = GoalStatus::Blocked;
	} else if (p_text == "cancelled") {
		r_status = GoalStatus::Cancelled;
	} else if (p_text == "exhausted") {
		r_status = GoalStatus::Exhausted;
	} else {
		return false;
	}
	return true;
}

String goal_stop_reason_name(GoalStopReason p_reason) {
	switch (p_reason) {
		case GoalStopReason::Complete:
			return "complete";
		case GoalStopReason::Blocked:
			return "blocked";
		case GoalStopReason::Cancelled:
			return "cancelled";
		case GoalStopReason::Exhausted:
			return "exhausted";
	}
	return "complete";
}

bool goal_stop_reason_parse(const String &p_text, GoalStopReason &r_reason) {
	// Unknown text is refused, never guessed: a future reason this build does
	// not know must not be read as "complete".
	if (p_text == "complete") {
		r_reason = GoalStopReason::Complete;
	} else if (p_text == "blocked") {
		r_reason = GoalStopReason::Blocked;
	} else if (p_text == "cancelled") {
		r_reason = GoalStopReason::Cancelled;
	} else if (p_text == "exhausted") {
		r_reason = GoalStopReason::Exhausted;
	} else {
		return false;
	}
	return true;
}

GoalStatus goal_status_of(GoalStopReason p_reason) {
	switch (p_reason) {
		case GoalStopReason::Complete:
			return GoalStatus::Complete;
		case GoalStopReason::Blocked:
			return GoalStatus::Blocked;
		case GoalStopReason::Cancelled:
			return GoalStatus::Cancelled;
		case GoalStopReason::Exhausted:
			return GoalStatus::Exhausted;
	}
	return GoalStatus::Cancelled;
}

Goal goal_new(const String &p_id, const String &p_text, int p_max_rounds) {
	Goal goal;
	goal.id = p_id;
	goal.text = p_text;
	goal.max_rounds = p_max_rounds > 0 ? p_max_rounds : GOAL_DEFAULT_MAX_ROUNDS;
	goal.rounds = 0;
	goal.revision = 0;
	goal.status = GoalStatus::Active;
	return goal;
}

bool goal_validate(const Goal &p_goal, String &r_error) {
	if (p_goal.id.strip_edges().is_empty()) {
		r_error = "goal: empty goal id";
		return false;
	}
	if (p_goal.text.strip_edges().is_empty()) {
		r_error = "goal: empty goal text — say what to keep working on";
		return false;
	}
	if (p_goal.max_rounds < 1) {
		r_error = "goal: max_rounds must be at least 1, or the goal can never run";
		return false;
	}
	return true;
}

namespace {

Dictionary _payload_of(const Dictionary &p_record) {
	const Variant data = p_record.get("data", Variant());
	if (data.get_type() == Variant::DICTIONARY) {
		return data;
	}
	const Variant payload = p_record.get("payload", Variant());
	if (payload.get_type() == Variant::DICTIONARY) {
		return payload;
	}
	return Dictionary();
}

} // namespace

Goal goal_fold(const Array &p_events, bool &r_found) {
	r_found = false;
	Goal goal;
	for (int i = 0; i < p_events.size(); i++) {
		if (p_events[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary record = p_events[i];
		const String type = String(record.get("type", ""));
		if (type != "goal/created" && type != "goal/continued" && type != "goal/ended") {
			continue;
		}
		const Dictionary payload = _payload_of(record);
		const String id = String(payload.get("goalId", payload.get("goal_id", "")));
		// Every goal event names its goal; one that cannot is unreadable.
		if (id.is_empty()) {
			continue;
		}
		const int64_t revision = int64_t(payload.get("revision", 0));

		if (type == "goal/created") {
			const String text = String(payload.get("text", ""));
			const int max_rounds = payload.has("maxRounds") ? int(payload.get("maxRounds", GOAL_DEFAULT_MAX_ROUNDS)) : GOAL_DEFAULT_MAX_ROUNDS;
			goal = goal_new(id, text, max_rounds);
			// A log written before the field existed folds to revision 0, which
			// is exactly what a fresh goal has, so an old session resumes.
			goal.revision = revision > 0 ? revision : 0;
			r_found = true;
			continue;
		}
		if (!r_found || goal.id != id) {
			// An older goal's trailing rows must not move the live one.
			continue;
		}
		if (type == "goal/continued") {
			const int round = int(payload.get("round", 0));
			// A continuation we cannot number is still a continuation: ignoring
			// it would report a budget larger than was spent.
			if (round > 0) {
				goal.rounds = MAX(goal.rounds, round);
			}
			goal.revision = MAX(goal.revision, revision);
			continue;
		}
		GoalStopReason reason = GoalStopReason::Complete;
		if (!goal_stop_reason_parse(String(payload.get("reason", "")), reason)) {
			continue;
		}
		goal.status = goal_status_of(reason);
		goal.revision = MAX(goal.revision, revision);
	}
	return goal;
}

GoalDecision goal_next_action(const Goal &p_goal) {
	GoalDecision decision;
	switch (p_goal.status) {
		case GoalStatus::Active: {
			// `rounds` counts the continuation rounds the log has opened, so the
			// turns spent so far is one more than that (the first turn came with
			// `goal/created`). `max_rounds` is a budget of turns, not of
			// continuations: with max 2 the goal gets two turns, and the second is
			// spent by the first continuation. Comparing `rounds` with `max_rounds`
			// would spend one turn more than the operator paid for.
			if (p_goal.rounds + 1 >= p_goal.max_rounds) {
				decision.keep_going = false;
				decision.stop_reason = GoalStopReason::Exhausted;
			} else {
				decision.keep_going = true;
				decision.round = p_goal.rounds + 1;
			}
			return decision;
		}
		case GoalStatus::Complete:
			decision.stop_reason = GoalStopReason::Complete;
			return decision;
		case GoalStatus::Blocked:
			decision.stop_reason = GoalStopReason::Blocked;
			return decision;
		case GoalStatus::Cancelled:
			decision.stop_reason = GoalStopReason::Cancelled;
			return decision;
		case GoalStatus::Exhausted:
			decision.stop_reason = GoalStopReason::Exhausted;
			return decision;
	}
	decision.stop_reason = GoalStopReason::Cancelled;
	return decision;
}

String goal_continuation_prompt(const Goal &p_goal) {
	return String(GOAL_CONTINUATION_PROMPT).replace("{goal}", p_goal.text);
}

Dictionary goal_created_payload(const Goal &p_goal) {
	Dictionary payload;
	payload["goalId"] = p_goal.id;
	payload["text"] = p_goal.text;
	payload["maxRounds"] = p_goal.max_rounds;
	payload["revision"] = p_goal.revision;
	return payload;
}

Dictionary goal_continued_payload(const Goal &p_goal, int p_round) {
	Dictionary payload;
	payload["goalId"] = p_goal.id;
	payload["round"] = p_round;
	payload["revision"] = p_goal.revision + 1;
	return payload;
}

Dictionary goal_ended_payload(const Goal &p_goal, GoalStopReason p_reason, const String &p_note) {
	Dictionary payload;
	payload["goalId"] = p_goal.id;
	payload["reason"] = goal_stop_reason_name(p_reason);
	payload["revision"] = p_goal.revision;
	if (!p_note.strip_edges().is_empty()) {
		payload["note"] = p_note.strip_edges();
	}
	return payload;
}

String goal_describe(const Goal &p_goal) {
	return vformat("#%s %s — %s, turn %d/%d, revision %d", p_goal.id, p_goal.text,
			goal_status_name(p_goal.status), p_goal.rounds + 1, p_goal.max_rounds,
			int(p_goal.revision));
}

String goal_decision_name(const GoalDecision &p_decision) {
	if (p_decision.keep_going) {
		return vformat("continue round %d", p_decision.round);
	}
	return "stop: " + goal_stop_reason_name(p_decision.stop_reason);
}

} // namespace agent