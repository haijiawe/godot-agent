#pragma once

// Pure projection from the current LLM/task/card state into the read-only model
// consumed by the Workbench execution stage. This file deliberately knows
// nothing about controls, HTTP or tool dispatch: it is safe to unit-test and
// safe to expose through future UI bridges.

#include "core/variant/array.h"
#include "core/variant/dictionary.h"

namespace agent {

class ExecutionPresentation {
public:
	// p_state is LlmAgent::state(), p_task is TaskStore::snapshot(), p_cards is
	// ChatPresentation::build(). p_subagents and p_queue come from AgentHost.
	// p_execution is AgentHost's current before/after evidence snapshot.
	static Dictionary build(const Dictionary &p_state, const Dictionary &p_task,
			const Array &p_cards, const Array &p_subagents, const Array &p_queue,
			const Dictionary &p_execution = Dictionary());
	// Extract full node paths from a tool's arguments (scene.mutate operations,
	// scene.node.* node_path, or a direct parent/name). Used by the visual stage
	// and by the vision loop to overlay boxes on screenshots.
	static Array node_paths_for_args(const Dictionary &p_args);
};

} // namespace agent
