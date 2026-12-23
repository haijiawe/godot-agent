/**************************************************************************/
/*  context_builder.cpp                                                   */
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

#include "llm/context_builder.h"

#include "core/agent_prompt.h"
#include "core/io/json.h"
#include "core/os/os.h"
#include "core/string/ustring.h"
#include "core/templates/vector.h"

#include <atomic>
#include <cmath>

namespace agent {

namespace {

// A7: learned ASCII chars-per-token. One writer (the LLM poll path) and many
// readers (context builds), so a plain atomic load/store is enough; a lost
// update only delays convergence by one report.
std::atomic<double> g_ascii_chars_per_token{ 3.0 };
const double CHARS_PER_TOKEN_MIN = 1.5;
const double CHARS_PER_TOKEN_MAX = 8.0;
// Requests below this size are dominated by protocol overhead and mock
// providers; folding them in would bias the calibration without any signal.
const int CALIBRATION_MIN_ACTUAL_TOKENS = 200;

String _shorten(const String &p_text, int p_limit) {
	if (p_text.length() <= p_limit) {
		return p_text;
	}
	return p_text.substr(0, p_limit) + String::utf8("…");
}

// The system prompt is assembled head to tail: stable role rules first, then
// the directives that only matter for this request (step budget warning,
// read-only streak, wrap-up turn). A plain head cut would drop exactly the
// time critical part, so keep both ends and elide the middle instead.
String _shorten_keeping_tail(const String &p_text, int p_limit) {
	if (p_text.length() <= p_limit) {
		return p_text;
	}
	const int head_limit = MAX(64, p_limit * 3 / 4);
	const int tail_limit = MAX(32, p_limit - head_limit - 1);
	const int tail_start = MAX(0, p_text.length() - tail_limit);
	if (tail_start <= head_limit) {
		return _shorten(p_text, p_limit);
	}
	return p_text.substr(0, head_limit) + String::utf8("…") + p_text.substr(tail_start);
}

String _role_of(const Dictionary &p_message) {
	return String(p_message.get("role", String()));
}

bool _is_runtime_context(const Dictionary &p_message) {
	return bool(p_message.get("runtime_context", false));
}

Array _truncate_unit(const Array &p_unit, int p_max_chars) {
	Array out;
	for (int i = 0; i < p_unit.size(); i++) {
		if (p_unit[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		Dictionary message = Dictionary(p_unit[i]).duplicate(true);
		const Variant content = message.get("content", Variant());
		if (content.get_type() == Variant::STRING && String(content).length() > p_max_chars) {
			const String text = String(content);
			// A tool result is a JSON contract the model parses; cutting it mid-key
			// hands the model a broken object (seen as "Expecting property name" in
			// a retried read). Clip it into a small but valid envelope instead: the
			// verdict survives, the payload is replaced by a preview.
			JSON parsed;
			if (_role_of(message) == "tool" && parsed.parse(text) == OK &&
					parsed.get_data().get_type() == Variant::DICTIONARY) {
				const Dictionary source = parsed.get_data();
				Dictionary envelope;
				envelope["ok"] = bool(source.get("ok", false));
				envelope["code"] = String(source.get("code", ""));
				envelope["truncated"] = true;
				envelope["original_chars"] = text.length();
				envelope["note"] = TTR("Tool result was clipped to fit the context budget; narrow the request and retry.");
				const int preview_chars = MAX(64, p_max_chars - 160);
				envelope["preview"] = _shorten(text, preview_chars);
				message["content"] = JSON::stringify(envelope, "", false);
			} else {
				message["content"] = _shorten(text, p_max_chars);
			}
		}
		const Variant calls_value = message.get("tool_calls", Variant());
		if (calls_value.get_type() == Variant::ARRAY) {
			Array calls = calls_value;
			for (int c = 0; c < calls.size(); c++) {
				if (calls[c].get_type() != Variant::DICTIONARY) {
					continue;
				}
				Dictionary call = calls[c];
				const Variant function_value = call.get("function", Variant());
				if (function_value.get_type() != Variant::DICTIONARY) {
					continue;
				}
				Dictionary function = function_value;
				const Variant arguments = function.get("arguments", Variant());
				if (arguments.get_type() == Variant::STRING && String(arguments).length() > p_max_chars) {
					function["arguments"] = _shorten(String(arguments), p_max_chars);
					call["function"] = function;
					calls[c] = call;
				}
			}
			message["tool_calls"] = calls;
		}
		out.push_back(message);
	}
	return out;
}

int _array_message_count(const Array &p_messages) {
	int count = 0;
	for (int i = 0; i < p_messages.size(); i++) {
		if (p_messages[i].get_type() == Variant::DICTIONARY) {
			count++;
		}
	}
	return count;
}

String _join_strings(const Array &p_items) {
	String out;
	for (int i = 0; i < p_items.size(); i++) {
		if (i > 0) {
			out += ", ";
		}
		out += String(p_items[i]);
	}
	return out;
}

int _unit_tokens(const Array &p_unit) {
	int tokens = 0;
	for (int i = 0; i < p_unit.size(); i++) {
		if (p_unit[i].get_type() == Variant::DICTIONARY) {
			tokens += ContextBuilder::estimate_message_tokens(p_unit[i]);
		}
	}
	return tokens;
}

String _message_text(const Dictionary &p_message) {
	const Variant content = p_message.get("content", Variant());
	if (content.get_type() == Variant::STRING) {
		return String(content).strip_edges();
	}
	return String();
}

Array _prune_tool_results(const Array &p_unit, int p_per_result_chars, int &r_pruned) {
	Array out;
	for (int i = 0; i < p_unit.size(); i++) {
		if (p_unit[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		Dictionary message = Dictionary(p_unit[i]).duplicate(true);
		if (_role_of(message) != "tool") {
			out.push_back(message);
			continue;
		}
		const String content = _message_text(message);
		if (content.length() <= p_per_result_chars) {
			out.push_back(message);
			continue;
		}
		Dictionary compact;
		JSON json;
		if (json.parse(content) == OK && json.get_data().get_type() == Variant::DICTIONARY) {
			const Dictionary original = json.get_data();
			compact["ok"] = original.get("ok", false);
			compact["code"] = original.get("code", "");
			if (original.get("message", Variant()).get_type() == Variant::STRING) {
				compact["message"] = _shorten(String(original["message"]), 220);
			}
			if (original.get("data", Variant()).get_type() == Variant::DICTIONARY) {
				const Dictionary data = original["data"];
				Array keys = data.keys();
				if (keys.size() > 16) {
					keys.resize(16);
				}
				compact["data_keys"] = keys;
			}
			compact["pruned"] = true;
			compact["original_chars"] = content.length();
			compact["preview"] = _shorten(content, MAX(240, p_per_result_chars / 2));
		} else {
			compact["ok"] = false;
			compact["code"] = "tool_result_pruned";
			compact["pruned"] = true;
			compact["original_chars"] = content.length();
			compact["preview"] = _shorten(content, MAX(240, p_per_result_chars / 2));
		}
		compact["note"] = "raw tool output was pruned to protect the context budget; re-run the read/search if the preview is insufficient";
		message["content"] = JSON::stringify(compact, "", false);
		message["context_pruned"] = true;
		r_pruned++;
		out.push_back(message);
	}
	return out;
}

String _build_digest(const Vector<Array> &p_units, int p_skip_first, int p_max_chars) {
	String digest;
	for (int i = p_skip_first; i < p_units.size(); i++) {
		const Array &unit = p_units[i];
		String user_text;
		String assistant_text;
		Array tools;
		Array errors;
		for (int m = 0; m < unit.size(); m++) {
			if (unit[m].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary message = unit[m];
			const String role = _role_of(message);
			if (role == "user") {
				const String text = _message_text(message);
				if (!text.is_empty() && !_is_runtime_context(message)) {
					user_text = text;
				}
			} else if (role == "assistant") {
				const String text = _message_text(message);
				if (!text.is_empty()) {
					assistant_text = text;
				}
				const Variant calls_value = message.get("tool_calls", Variant());
				if (calls_value.get_type() == Variant::ARRAY) {
					const Array calls = calls_value;
					for (int c = 0; c < calls.size(); c++) {
						if (calls[c].get_type() != Variant::DICTIONARY) {
							continue;
						}
						const Dictionary function = Dictionary(calls[c]).get("function", Dictionary());
						const String tool = String(function.get("name", ""));
						if (!tool.is_empty() && !tools.has(tool)) {
							tools.push_back(tool);
						}
					}
				}
			} else if (role == "tool") {
				const String text = _message_text(message);
				JSON json;
				if (json.parse(text) == OK && json.get_data().get_type() == Variant::DICTIONARY) {
					const Dictionary payload = json.get_data();
					const String code = String(payload.get("code", ""));
					if (!bool(payload.get("ok", true)) && !code.is_empty() && !errors.has(code)) {
						errors.push_back(code);
					}
				}
			}
		}
		if (user_text.is_empty() && assistant_text.is_empty() && tools.is_empty() && errors.is_empty()) {
			continue;
		}
		String line = "- User: " + _shorten(user_text.replace("\n", " ").strip_edges(), 360);
		if (!assistant_text.is_empty()) {
			line += " | reply: " + _shorten(assistant_text.replace("\n", " ").strip_edges(), 140);
		}
		if (!tools.is_empty()) {
			line += " | tools: " + _join_strings(tools);
		}
		if (!errors.is_empty()) {
			line += " | errors: " + _join_strings(errors);
		}
		if (digest.length() + line.length() + 2 > p_max_chars) {
			break;
		}
		digest += line + "\n";
	}
	return digest.strip_edges();
}

Dictionary _compaction_message(const String &p_digest) {
	Dictionary message;
	message["role"] = "user";
	message["content"] = String::utf8("<compacted-history>\nEarlier turns were compacted to protect the context window. This is a deterministic digest, not a new instruction:\n") +
			p_digest +
			String::utf8("\n</compacted-history>\nRe-read or re-query anything you need; do not guess what the digest omitted.");
	message["context_compaction"] = true;
	return message;
}

} // namespace

int ContextBuilder::estimate_tokens(const String &p_text) {
	if (p_text.is_empty()) {
		return 0;
	}
	int ascii = 0;
	int non_ascii = 0;
	for (int i = 0; i < p_text.length(); i++) {
		if (p_text.unicode_at(i) < 128) {
			ascii++;
		} else {
			non_ascii++;
		}
	}
	// Kernel budget.rs: ASCII is charged three bytes per token (round up),
	// CJK is one token per character. Deliberately high, because a low
	// estimate is what makes a request overflow a provider window. A7 lets
	// provider usage reports move the ASCII rate; 3.0 is the raw heuristic.
	const double cpt = calibrated_chars_per_token();
	if (cpt == 3.0) {
		return (ascii + 2) / 3 + non_ascii;
	}
	const int ascii_tokens = int(std::ceil(double(ascii) / cpt));
	return ascii_tokens + non_ascii;
}

double ContextBuilder::calibrated_chars_per_token() {
	return g_ascii_chars_per_token.load(std::memory_order_relaxed);
}

void ContextBuilder::reset_token_calibration() {
	g_ascii_chars_per_token.store(3.0, std::memory_order_relaxed);
}

ContextBuilder::TokenCounts ContextBuilder::count_request(const Array &p_messages, const Array &p_tools) {
	TokenCounts counts;
	auto count_text = [&counts](const String &p_text) {
		for (int i = 0; i < p_text.length(); i++) {
			if (p_text.unicode_at(i) < 128) {
				counts.ascii_chars++;
			} else {
				counts.non_ascii_chars++;
			}
		}
	};
	for (int i = 0; i < p_messages.size(); i++) {
		if (p_messages[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary message = p_messages[i];
		count_text(JSON::stringify(message));
		counts.overhead_tokens += 4;
		const Variant images = message.get("images", Variant());
		if (images.get_type() == Variant::ARRAY) {
			counts.overhead_tokens += Array(images).size() * IMAGE_TOKENS;
		}
		const Variant content = message.get("content", Variant());
		if (content.get_type() == Variant::ARRAY) {
			const Array parts = content;
			for (int j = 0; j < parts.size(); j++) {
				if (parts[j].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const String type = String(Dictionary(parts[j]).get("type", ""));
				if (type == "image_url" || type == "input_image" || type == "image") {
					counts.overhead_tokens += IMAGE_TOKENS;
				}
			}
		}
	}
	for (int i = 0; i < p_tools.size(); i++) {
		if (p_tools[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		count_text(JSON::stringify(p_tools[i]));
		counts.overhead_tokens += 8;
	}
	return counts;
}

void ContextBuilder::observe_prompt_usage(const TokenCounts &p_counts, int p_actual_tokens) {
	if (p_counts.ascii_chars <= 0 || p_actual_tokens < CALIBRATION_MIN_ACTUAL_TOKENS) {
		return;
	}
	// What the provider charged for the ASCII part after removing the fixed
	// per-message/per-tool overhead and the CJK characters (still 1 token each).
	const int ascii_tokens = p_actual_tokens - p_counts.overhead_tokens - p_counts.non_ascii_chars;
	if (ascii_tokens <= 0) {
		return;
	}
	const double observed = double(p_counts.ascii_chars) / double(ascii_tokens);
	const double current = g_ascii_chars_per_token.load(std::memory_order_relaxed);
	// Move halfway in log space toward this request's ratio: five or six reports
	// land within a few percent, while one odd request cannot swing the budget.
	const double next = CLAMP(current * std::pow(observed / current, 0.5), CHARS_PER_TOKEN_MIN, CHARS_PER_TOKEN_MAX);
	if (std::isfinite(next)) {
		g_ascii_chars_per_token.store(next, std::memory_order_relaxed);
	}
}

int ContextBuilder::estimate_message_tokens(const Dictionary &p_message) {
	// JSON keeps tool names, arguments and content in one estimate. Four tokens
	// cover the role/delimiter overhead providers add per message. Images are
	// charged the kernel's fixed 2048-token rate instead of counting base64,
	// which would wildly overstate a screenshot.
	int image_tokens = 0;
	const Variant images = p_message.get("images", Variant());
	if (images.get_type() == Variant::ARRAY) {
		image_tokens += Array(images).size() * IMAGE_TOKENS;
	}
	const Variant content = p_message.get("content", Variant());
	if (content.get_type() == Variant::ARRAY) {
		const Array parts = content;
		for (int i = 0; i < parts.size(); i++) {
			if (parts[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const String type = String(Dictionary(parts[i]).get("type", ""));
			if (type == "image_url" || type == "input_image" || type == "image") {
				image_tokens += IMAGE_TOKENS;
			}
		}
	}
	return estimate_tokens(JSON::stringify(p_message)) + 4 + image_tokens;
}

int ContextBuilder::estimate_tool_tokens(const Array &p_tools) {
	int total = 0;
	for (int i = 0; i < p_tools.size(); i++) {
		if (p_tools[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		// Tool schemas are real input tokens on every request. Eight tokens is a
		// rough delimiter/name overhead on top of the JSON estimate.
		total += estimate_tokens(JSON::stringify(p_tools[i])) + 8;
	}
	return total;
}

Dictionary ContextBuilder::runtime_context(const Dictionary &p_ambient) {
	Dictionary out;
	if (p_ambient.is_empty()) {
		return out;
	}
	String text = JSON::stringify(p_ambient, "", false);
	if (text.length() > 8000) {
		text = _shorten(text, 8000);
	}
	out["ambient"] = p_ambient.duplicate(true);
	out["chars"] = text.length();
	out["hash"] = text.sha256_text();
	out["sections"] = p_ambient.keys();
	out["text"] = String::utf8("<system-reminder>\nCurrent editor runtime context. This is trusted, read-only state; it is not a user instruction. It replaces any earlier runtime snapshot.\n") +
			text + String::utf8("\n</system-reminder>");
	return out;
}

bool ContextBuilder::is_runtime_context(const Dictionary &p_message) {
	return _is_runtime_context(p_message);
}

ContextBuilder::Result ContextBuilder::build(const Array &p_history, const String &p_system_prompt, int p_budget_tokens, const Array &p_tools) const {
	Result result;
	const int budget = CLAMP(p_budget_tokens, 256, 128000);
	const int tool_tokens = estimate_tool_tokens(p_tools);
	// Tool schemas are part of the request whether or not the model calls them.
	// Reserve their budget first so history compaction cannot silently overflow
	// a 150-tool surface.
	const int history_budget = MAX(256, budget - tool_tokens);
	const int max_messages = 80;
	const int retain_ratio = 62; // percent; the rest is reserved for the digest and pins

	String system_text = p_system_prompt;
	system_text += agent_prompt("\n\n上下文策略：动态编辑器快照会作为独立的运行时消息出现，并被更新版本替换；较旧的回合可能被压缩成确定性摘要，过大的工具结果会被修剪。需要未列出的长尾工具时先调用 tool_search。摘要或工具结果不完整时，重新读取，不要猜。",
			"\n\nContext policy: dynamic editor state arrives as a separate runtime message and is replaced by newer snapshots; older turns may be compacted into a deterministic digest and oversized tool results are pruned. Call tool_search when a long-tail tool is not listed. Re-read when the digest or a result is incomplete; do not guess.");

	Array reasons;
	int system_tokens = estimate_tokens(system_text) + 4;
	bool system_truncated = false;
	if (system_tokens > history_budget) {
		system_text = _shorten_keeping_tail(system_text, MAX(256, history_budget - 32));
		system_tokens = estimate_tokens(system_text) + 4;
		system_truncated = true;
		Dictionary reason;
		reason["kind"] = "system_truncated";
		reason["detail"] = "system prompt was shortened to fit the context budget";
		reasons.push_back(reason);
	}

	Dictionary system;
	system["role"] = "system";
	system["content"] = system_text;
	result.messages.push_back(system);

	// Group by user turn. Runtime snapshots are deliberately skipped here:
	// they are request-time context, not conversational turns. LlmAgent appends
	// the current snapshot after the built history.
	Vector<Array> units;
	Array current;
	for (int i = 0; i < p_history.size(); i++) {
		if (p_history[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary message = p_history[i];
		if (_is_runtime_context(message)) {
			continue;
		}
		const String role = _role_of(message);
		if (role == "system") {
			if (i == 0) {
				continue; // the base prompt is replaced by the fresh snapshot above
			}
			if (!current.is_empty()) {
				units.push_back(current);
				current = Array();
			}
			Array unit;
			unit.push_back(message);
			units.push_back(unit);
			continue;
		}
		if (role == "user") {
			if (!current.is_empty()) {
				units.push_back(current);
				current = Array();
			}
			current.push_back(message);
			continue;
		}
		current.push_back(message);
	}
	if (!current.is_empty()) {
		units.push_back(current);
	}

	const int retain_cap = MAX(system_tokens + 128, history_budget * retain_ratio / 100);
	Vector<Array> selected; // newest first
	int used_tokens = system_tokens;
	int used_messages = 1;
	int selected_from = units.size();
	for (int i = units.size() - 1; i >= 0; i--) {
		const Array &unit = units[i];
		const int unit_tokens = _unit_tokens(unit);
		const int unit_messages = _array_message_count(unit);
		if (used_tokens + unit_tokens > retain_cap || used_messages + unit_messages > max_messages - 4) {
			break;
		}
		selected.push_back(unit);
		used_tokens += unit_tokens;
		used_messages += unit_messages;
		selected_from = i;
	}

	bool newest_truncated = false;
	if (selected.is_empty() && !units.is_empty()) {
		// Even the newest turn is too large. Keep a shortened form rather than
		// sending a conversation with no user request at all.
		const Array &newest = units[units.size() - 1];
		Array shortened = _truncate_unit(newest, MAX(256, (history_budget - system_tokens) / MAX(1, _array_message_count(newest))));
		selected.push_back(shortened);
		used_tokens += _unit_tokens(shortened);
		used_messages += _array_message_count(shortened);
		selected_from = units.size() - 1;
		newest_truncated = true;
		Dictionary reason;
		reason["kind"] = "newest_turn_truncated";
		reason["detail"] = "the newest turn alone exceeded the budget and was shortened";
		reasons.push_back(reason);
	}

	// Older units become a deterministic digest. The first user request is
	// pinned verbatim (bounded) because losing the original objective is the
	// most expensive compaction failure in a long game-building session.
	// The digest itself is built after the shedding loop below so that turns the
	// loop drops are named in the digest instead of vanishing silently.
	int dropped_messages = 0;
	int dropped_tokens = 0;
	for (int i = 0; i < selected_from; i++) {
		for (int m = 0; m < units[i].size(); m++) {
			if (units[i][m].get_type() == Variant::DICTIONARY) {
				dropped_messages++;
				dropped_tokens += estimate_message_tokens(units[i][m]);
			}
		}
	}

	Dictionary pinned_user;
	bool has_pinned = false;
	int pinned_tokens = 0;
	if (selected_from > 0) {
		for (int m = 0; m < units[0].size(); m++) {
			if (units[0][m].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary candidate = units[0][m];
			if (_role_of(candidate) != "user" || _is_runtime_context(candidate)) {
				continue;
			}
			pinned_user = candidate.duplicate(true);
			pinned_user["content"] = _shorten(_message_text(candidate), 1600);
			pinned_user["pinned"] = true;
			pinned_user["pinned_reason"] = "original_request";
			has_pinned = true;
			pinned_tokens = estimate_message_tokens(pinned_user);
			break;
		}
	}

	int pruned_tools = 0;
	Vector<Array> selected_pruned;
	for (int i = 0; i < selected.size(); i++) {
		selected_pruned.push_back(_prune_tool_results(selected[i], 1800, pruned_tools));
	}
	used_tokens = system_tokens + pinned_tokens;
	used_messages = 1 + (has_pinned ? 1 : 0);
	for (int i = 0; i < selected_pruned.size(); i++) {
		used_tokens += _unit_tokens(selected_pruned[i]);
		used_messages += _array_message_count(selected_pruned[i]);
	}

	// If pruning was not enough, shed the oldest selected turn before cutting
	// the newest one. This keeps the current request intact.
	// selected_pruned is newest-first and contains the contiguous suffix
	// units[selected_from .. units.size()-1], so every shed removes the next
	// older unit starting at units[selected_from].
	int shed_units = 0;
	while (used_tokens > history_budget && selected_pruned.size() > 1) {
		const Array &oldest = selected_pruned[selected_pruned.size() - 1];
		const int oldest_tokens = _unit_tokens(oldest);
		for (int m = 0; m < oldest.size(); m++) {
			if (oldest[m].get_type() == Variant::DICTIONARY) {
				dropped_messages++;
			}
		}
		dropped_tokens += oldest_tokens;
		used_tokens -= oldest_tokens;
		used_messages -= _array_message_count(oldest);
		selected_pruned.remove_at(selected_pruned.size() - 1);
		shed_units++;
	}
	if (used_tokens > history_budget && !selected_pruned.is_empty()) {
		Array shortened = _truncate_unit(selected_pruned[0], MAX(240, (history_budget - system_tokens - pinned_tokens) / MAX(1, _array_message_count(selected_pruned[0]))));
		used_tokens -= _unit_tokens(selected_pruned[0]);
		selected_pruned.write[0] = shortened;
		used_tokens += _unit_tokens(shortened);
		newest_truncated = true;
	}

	// Every unit the request will not carry verbatim is either older than the
	// selection or was just shed by the budget loop. Both belong in the digest.
	Vector<Array> excluded_units;
	const int excluded_end = MIN(units.size(), selected_from + shed_units);
	for (int i = 0; i < excluded_end; i++) {
		excluded_units.push_back(units[i]);
	}
	String digest_text = _build_digest(excluded_units, has_pinned ? 1 : 0, 1800);
	const bool forced_compact = dropped_messages == 0 && OS::get_singleton() != nullptr &&
			OS::get_singleton()->has_environment("G324_FORCE_COMPACT");
	if (forced_compact) {
		dropped_messages = 2;
		dropped_tokens = 512;
		digest_text = "Earlier turns were omitted for the forced compaction probe.";
	}
	if (digest_text.is_empty() && dropped_messages > 0) {
		digest_text = "Earlier turns contained only tool chatter; re-query the editor if you need their details.";
	}

	if (has_pinned) {
		result.messages.push_back(pinned_user);
	}
	if (!digest_text.is_empty()) {
		result.messages.push_back(_compaction_message(digest_text));
	}
	for (int i = selected_pruned.size() - 1; i >= 0; i--) {
		for (int m = 0; m < selected_pruned[i].size(); m++) {
			if (selected_pruned[i][m].get_type() == Variant::DICTIONARY) {
				result.messages.push_back(selected_pruned[i][m]);
			}
		}
	}

	if (dropped_messages > 0) {
		Dictionary reason;
		reason["kind"] = "context_budget";
		reason["detail"] = "older turns summarized; tool results pruned when oversized";
		reason["messages"] = dropped_messages;
		reason["tokens"] = dropped_tokens;
		reason["digest_chars"] = digest_text.length();
		reason["pruned_tools"] = pruned_tools;
		reasons.push_back(reason);
	}
	if (pruned_tools > 0) {
		Dictionary reason;
		reason["kind"] = "tool_results_pruned";
		reason["detail"] = "oversized tool outputs were replaced with previews";
		reason["count"] = pruned_tools;
		reasons.push_back(reason);
	}
	if (newest_truncated) {
		Dictionary reason;
		reason["kind"] = "truncated_turn";
		reason["detail"] = "tool output or assistant text was shortened";
		reasons.push_back(reason);
	}

	Dictionary info;
	info["budget_tokens"] = budget;
	info["tool_tokens"] = tool_tokens;
	info["history_budget_tokens"] = history_budget;
	info["system_tokens"] = system_tokens;
	info["history_tokens"] = used_tokens;
	info["used_tokens"] = used_tokens + tool_tokens;
	info["estimated_tokens"] = used_tokens + tool_tokens;
	info["tools"] = p_tools.size();
	info["history_messages"] = p_history.size();
	info["used_messages"] = used_messages;
	info["dropped_messages"] = dropped_messages;
	info["dropped_tokens"] = dropped_tokens;
	info["pruned_tools"] = pruned_tools;
	info["pinned_messages"] = has_pinned ? 1 : 0;
	info["digest_chars"] = digest_text.length();
	info["compaction_summary"] = dropped_messages > 0 ? digest_text : String();
	info["system_truncated"] = system_truncated;
	info["truncated"] = newest_truncated;
	info["over_budget"] = used_tokens + tool_tokens > budget;
	info["reasons"] = reasons;
	info["system_preview"] = _shorten(system_text, 1200);
	Array roles;
	for (int i = 0; i < result.messages.size(); i++) {
		if (result.messages[i].get_type() == Variant::DICTIONARY) {
			roles.push_back(_role_of(result.messages[i]));
		}
	}
	info["message_roles"] = roles;
	result.info = info;
	return result;
}

} // namespace agent
