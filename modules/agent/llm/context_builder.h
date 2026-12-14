#pragma once

// Builds the per-request context window from persisted chat history. Volatile
// editor state is injected separately by LlmAgent as a replaceable runtime
// message. The builder never mutates history: compaction and token accounting
// are request-scoped so the Workbench can still show the full conversation and
// explain exactly what the model did not receive.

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

	Result build(const Array &p_history, const String &p_system_prompt, int p_budget_tokens, const Array &p_tools = Array()) const;

	// Runtime editor state travels as a separate, replaceable user message, not
	// as part of the cacheable system prompt. The hash lets LlmAgent avoid
	// appending a duplicate snapshot when nothing changed.
	static Dictionary runtime_context(const Dictionary &p_ambient);
	static bool is_runtime_context(const Dictionary &p_message);

	// Heuristic from kernel budget.rs: 3 ASCII characters per token (round up),
	// one token per non-ASCII code point. Deliberately high; an under-estimate
	// is what overflows a provider window. Reported as an estimate, not billing.
	static int estimate_tokens(const String &p_text);
	static int estimate_message_tokens(const Dictionary &p_message);
	static int estimate_tool_tokens(const Array &p_tools);
	static const int IMAGE_TOKENS = 2048;
};

} // namespace agent
