/**************************************************************************/
/*  context_builder.h                                                     */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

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

	// A7: the 3 ASCII chars/token above only approximates a real tokenizer.
	// Each provider usage.prompt_tokens report calibrates chars-per-token for
	// ASCII text (the term most providers compress differently); CJK stays at
	// one token per character. The default 3.0 keeps estimates byte-identical
	// to the raw heuristic until a report arrives.
	struct TokenCounts {
		int ascii_chars = 0;
		int non_ascii_chars = 0;
		// Per-message (4), per-tool (8) and image tokens. Fixed costs that do
		// not scale with chars-per-token.
		int overhead_tokens = 0;
	};
	// Same breakdown estimate_message_tokens/estimate_tool_tokens use, so a
	// calibration observation compares like with like.
	static TokenCounts count_request(const Array &p_messages, const Array &p_tools);
	static double calibrated_chars_per_token();
	static void observe_prompt_usage(const TokenCounts &p_counts, int p_actual_tokens);
	static void reset_token_calibration();
};

} // namespace agent
