#pragma once

// Converts the raw chat transcript into UI-ready cards. This is intentionally a
// pure projection: it never changes messages and never calls tools, so the same
// transcript can be rendered as cards, text, or an external frontend.

#include "core/variant/array.h"
#include "core/variant/dictionary.h"

namespace agent {

class ChatPresentation {
public:
	// tool_aliases maps provider function names (underscored) to canonical tool
	// names (dotted). Unknown names are shown as-is.
	// tool_capabilities maps canonical tool names to the capability their tool
	// definition declared. A call's capability is what lets the projection state
	// its intent ("edit", "read", "run") instead of guessing from the name.
	static Array build(const Array &p_history, const Dictionary &p_state, const Dictionary &p_task, const Array &p_approvals, const Dictionary &p_tool_aliases, const Dictionary &p_tool_capabilities = Dictionary());
};

} // namespace agent
