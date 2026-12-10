#pragma once

// Plan lifecycle driver for the engine-side LLM loop.
//
// The TaskStore already owns plan state, step evidence and acceptance. This
// class only decides what the agent loop should do next when the plan changes:
// prompt for task.verify, ask for a repair, stop after the repair budget, or
// request the final summary once the plan is done. It never edits the task and
// never calls tools itself.

#include "core/string/ustring.h"
#include "core/variant/dictionary.h"
#include "core/variant/variant.h"

namespace agent {

class PlanRunner {
public:
	void reset();
	void configure(bool p_enabled, int p_max_repair_rounds);

	// Observe one completed tool call against the current TaskStore snapshot.
	// A plan id change resets the local counters but not the task itself.
	void observe(const Dictionary &p_task, const String &p_tool, const Dictionary &p_result);

	// Decide what the tool round should do next. "nudge" inserts one system
	// message before the next model request; "stop" ends auto-continuation.
	Dictionary before_continue(const Dictionary &p_task);

	Dictionary status(const Dictionary &p_task) const;
	bool is_enabled() const { return enabled; }

private:
	void _queue(const String &p_kind, const String &p_text);
	void _reset_counters();

	bool enabled = true;
	int max_repair_rounds = 3;
	String plan_id;
	String last_state;
	int repair_round = 0;
	int verify_prompts = 0;
	int nudges = 0;
	String stop_reason;
	bool plan_done = false;
	bool has_pending = false;
	String pending_kind;
	String pending_text;
	String last_nudge;
};

} // namespace agent
