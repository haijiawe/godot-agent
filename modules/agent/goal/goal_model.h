#pragma once

#include "core/string/ustring.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"

namespace agent {

// The goal is the operator saying "keep going until this is done". Its state
// lives in the session log, never in memory alone: a harness that restarts
// mid-goal has to answer "was I still working on something, and how many rounds
// in?" by reading the same file it already replays. So `goal/created`,
// `goal/continued` and `goal/ended` are the state, and `goal_fold()` is the
// state machine. Nothing here holds a lock, a thread or a timer, which is what
// makes the whole lifecycle testable by pushing events into an array.

// A continuation loop with no bound spends money until someone notices. Ten
// rounds is enough for "finish the refactor" and small enough that the worst
// case is a bill the operator can read in one line.
const int GOAL_DEFAULT_MAX_ROUNDS = 10;

// A constant, not a formatted string built from a counter: two runs over the
// same log must produce byte-identical prompts.
extern const char *const GOAL_CONTINUATION_PROMPT;

enum class GoalStatus {
	Active,
	Complete,
	Blocked,
	Cancelled,
	Exhausted,
};

String goal_status_name(GoalStatus p_status);
bool goal_status_parse(const String &p_text, GoalStatus &r_status);

enum class GoalStopReason {
	Complete,
	Blocked,
	Cancelled,
	Exhausted,
};

String goal_stop_reason_name(GoalStopReason p_reason);
bool goal_stop_reason_parse(const String &p_text, GoalStopReason &r_reason);
GoalStatus goal_status_of(GoalStopReason p_reason);

// One goal, as folded from the log.
struct Goal {
	String id;
	String text;
	int max_rounds = GOAL_DEFAULT_MAX_ROUNDS;
	// Continuation rounds the log has opened. Counted in the log, so a restart
	// resumes at the same number instead of starting the budget over.
	int rounds = 0;
	// How many times the goal advanced. Two readers that folded the same goal
	// see the same number and can agree on which of them writes the next round.
	int64_t revision = 0;
	GoalStatus status = GoalStatus::Active;

	bool is_open() const { return status == GoalStatus::Active; }
};

struct GoalDecision {
	bool keep_going = false;
	int round = 0;
	GoalStopReason stop_reason = GoalStopReason::Complete;
};

Goal goal_new(const String &p_id, const String &p_text, int p_max_rounds);
// Reject a goal the loop could only fail at quietly (empty text, zero budget).
bool goal_validate(const Goal &p_goal, String &r_error);

// Fold the live goal out of a journal event array (`events()` shape: `type` plus
// payload in `data`). The most recent `goal/created` wins; events that name a
// different goal are ignored on purpose, so an older goal's trailing
// `goal/ended` cannot end the one that replaced it. Unreadable payloads are
// skipped rather than refused: a line from a future version must not take the
// reader down. `r_found` reports whether any goal exists at all.
Goal goal_fold(const Array &p_events, bool &r_found);

// Should the loop open another round, and which one? The budget is checked here
// rather than by the caller so that "a continuation round is bounded" is a
// property of this module, testable without a turn loop.
GoalDecision goal_next_action(const Goal &p_goal);

// The text fed back to the model to open a continuation round.
String goal_continuation_prompt(const Goal &p_goal);

// The payload of a `goal/created` row.
Dictionary goal_created_payload(const Goal &p_goal);
// The payload of the next `goal/continued` row: the round it opens and the
// revision it claims. A writer that skips the revision check lets two entries
// continue the same goal at once, and the log then counts two rounds for one
// turn of work.
Dictionary goal_continued_payload(const Goal &p_goal, int p_round);
Dictionary goal_ended_payload(const Goal &p_goal, GoalStopReason p_reason, const String &p_note);

// A one-line human summary for tool output and the UI.
String goal_describe(const Goal &p_goal);
// The decision in words: "continue round 3" / "stopped: exhausted".
String goal_decision_name(const GoalDecision &p_decision);

} // namespace agent