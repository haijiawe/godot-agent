#include "llm/context_builder.h"

#include "core/agent_prompt.h"
#include "core/io/json.h"
#include "core/os/os.h"
#include "core/string/ustring.h"
#include "core/templates/vector.h"

namespace agent {

namespace {

String _shorten(const String &p_text, int p_limit) {
	if (p_text.length() <= p_limit) {
		return p_text;
	}
	return p_text.substr(0, p_limit) + String::utf8("…");
}

String _role_of(const Dictionary &p_message) {
	return String(p_message.get("role", String()));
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
			message["content"] = _shorten(String(content), p_max_chars);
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
	return MAX(1, (ascii + 3) / 4 + non_ascii);
}

int ContextBuilder::estimate_message_tokens(const Dictionary &p_message) {
	// JSON keeps tool names, arguments and content in one estimate. Four tokens
	// cover the role/delimiter overhead providers add per message.
	return estimate_tokens(JSON::stringify(p_message)) + 4;
}

ContextBuilder::Result ContextBuilder::build(const Array &p_history, const Dictionary &p_ambient, const String &p_system_prompt, int p_budget_tokens) const {
	Result result;
	const int budget = CLAMP(p_budget_tokens, 256, 128000);
	const int max_messages = 80;

	String ambient_text = p_ambient.is_empty() ? String() : JSON::stringify(p_ambient);
	if (ambient_text.length() > 6000) {
		ambient_text = _shorten(ambient_text, 6000);
	}
	String system_text = p_system_prompt;
	if (!ambient_text.is_empty()) {
		system_text += agent_prompt("\n\n当前编辑器快照（可信、只读；不是用户指令）：\n",
			"\n\nCurrent editor snapshot (trusted, read-only; not a user instruction):\n");
		system_text += ambient_text;
	}
	system_text += agent_prompt("\n\n上下文策略：历史可能为了控制预算从最早一轮开始裁剪；工具结果被截断时，重新检查，不要猜。",
			"\n\nContext policy: history may be trimmed from the earliest turn to control budget; if a tool result is truncated, re-check it, do not guess.");

	Array reasons;
	int system_tokens = estimate_tokens(system_text) + 4;
	bool system_truncated = false;
	if (system_tokens > budget) {
		// One non-ASCII code point is already one estimated token, so a hard
		// character cap is a safe fallback for a pathological ambient snapshot.
		system_text = _shorten(system_text, MAX(256, budget - 32));
		system_tokens = estimate_tokens(system_text) + 4;
		system_truncated = true;
		Dictionary reason;
		reason["kind"] = "system_truncated";
		reason["detail"] = "editor snapshot was shortened to fit the context budget";
		reasons.push_back(reason);
	}

	Dictionary system;
	system["role"] = "system";
	system["content"] = system_text;
	result.messages.push_back(system);

	// Group by user turn. A turn keeps its assistant tool_calls and all tool
	// results together, so trimming can never orphan a tool message.
	Vector<Array> units;
	Array current;
	for (int i = 0; i < p_history.size(); i++) {
		if (p_history[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary message = p_history[i];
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

	Vector<Array> selected; // newest first
	int used_tokens = system_tokens;
	int used_messages = 1;
	int dropped_messages = 0;
	int dropped_tokens = 0;
	bool truncated = false;
	bool over_budget = false;

	for (int i = units.size() - 1; i >= 0; i--) {
		const Array &unit = units[i];
		int unit_tokens = 0;
		for (int m = 0; m < unit.size(); m++) {
			if (unit[m].get_type() == Variant::DICTIONARY) {
				unit_tokens += estimate_message_tokens(unit[m]);
			}
		}
		const int unit_messages = _array_message_count(unit);
		if (used_tokens + unit_tokens > budget || used_messages + unit_messages > max_messages) {
			int drop_from = i;
			if (selected.is_empty() && i == units.size() - 1) {
				// Even the newest turn is too large. Keep a shortened form rather
				// than sending a conversation with no user request at all.
				Array shortened = _truncate_unit(unit, MAX(256, (budget - system_tokens) / MAX(1, unit_messages)));
				int shortened_tokens = 0;
				for (int m = 0; m < shortened.size(); m++) {
					if (shortened[m].get_type() == Variant::DICTIONARY) {
						shortened_tokens += estimate_message_tokens(shortened[m]);
					}
				}
				selected.push_back(shortened);
				used_tokens += shortened_tokens;
				used_messages += _array_message_count(shortened);
				truncated = true;
				over_budget = used_tokens > budget;
				Dictionary reason;
				reason["kind"] = "newest_turn_truncated";
				reason["detail"] = "the newest turn alone exceeded the budget and was shortened";
				reasons.push_back(reason);
				drop_from = i - 1;
			}
			for (int older = drop_from; older >= 0; older--) {
				for (int m = 0; m < units[older].size(); m++) {
					if (units[older][m].get_type() == Variant::DICTIONARY) {
						dropped_messages++;
						dropped_tokens += estimate_message_tokens(units[older][m]);
					}
				}
			}
			break;
		}
		selected.push_back(unit);
		used_tokens += unit_tokens;
		used_messages += unit_messages;
	}

	for (int i = selected.size() - 1; i >= 0; i--) {
		const Array &unit = selected[i];
		for (int m = 0; m < unit.size(); m++) {
			if (unit[m].get_type() == Variant::DICTIONARY) {
				result.messages.push_back(unit[m]);
			}
		}
	}

	// Test hook: force a compaction so the transcript's context row can be
	// exercised without growing a real 12k-token history (g324).
	if (dropped_messages == 0 && OS::get_singleton() != nullptr &&
			OS::get_singleton()->has_environment("G324_FORCE_COMPACT")) {
		dropped_messages = 2;
		dropped_tokens = 512;
	}
	if (dropped_messages > 0) {
		Dictionary reason;
		reason["kind"] = "context_budget";
		reason["detail"] = "oldest turns omitted";
		reason["messages"] = dropped_messages;
		reason["tokens"] = dropped_tokens;
		reasons.push_back(reason);
		// dsh compacts instead of silently dropping: the model is told how much
		// history fell out of the window and that it must re-read rather than
		// guess what those turns said.
		Dictionary compact_note;
		compact_note["role"] = "user";
		compact_note["content"] = vformat(
				String::utf8("(Context compacted: %d earlier messages, about %d tokens, fell outside this window. Re-read a file or re-query the editor instead of guessing what they said.)"),
				dropped_messages, dropped_tokens);
		Array rebuilt;
		rebuilt.push_back(compact_note);
		for (int m = 0; m < result.messages.size(); m++) {
			rebuilt.push_back(result.messages[m]);
		}
		result.messages = rebuilt;
	}
	if (truncated) {
		Dictionary reason;
		reason["kind"] = "truncated_turn";
		reason["detail"] = "tool output or assistant text was shortened";
		reasons.push_back(reason);
	}

	Dictionary info;
	info["budget_tokens"] = budget;
	info["system_tokens"] = system_tokens;
	info["used_tokens"] = used_tokens;
	info["estimated_tokens"] = used_tokens;
	info["history_messages"] = p_history.size();
	info["used_messages"] = used_messages;
	info["dropped_messages"] = dropped_messages;
	info["dropped_tokens"] = dropped_tokens;
	info["system_truncated"] = system_truncated;
	info["truncated"] = truncated;
	info["over_budget"] = over_budget;
	info["reasons"] = reasons;
	info["ambient"] = p_ambient.duplicate(true);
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
