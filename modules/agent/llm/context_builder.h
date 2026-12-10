#pragma once

// Builds the per-request context window from persisted chat history plus the
// current editor snapshot. The builder never mutates history: trimming and
// token accounting are request-scoped so the Workbench can still show the full
// conversation and explain exactly what the model did not receive.

#include "core/string/ustring.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"
#include "core/variant/variant.h"

namespace agent {

class ContextBuilder {
public:
	struct Result {
		Array messages;
		Dictionary info;
	};

	Result build(const Array &p_history, const Dictionary &p_ambient, const String &p_system_prompt, int p_budget_tokens) const;

	// Heuristic: ~4 ASCII characters per token, one token per non-ASCII code
	// point. This is intentionally conservative for Chinese prompts and is
	// reported as an estimate, not as provider billing data.
	static int estimate_tokens(const String &p_text);
	static int estimate_message_tokens(const Dictionary &p_message);
};

} // namespace agent
