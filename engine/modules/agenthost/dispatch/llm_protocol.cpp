// 纯函数实现，设计理由见 llm_protocol.h 开头。

#include "llm_protocol.h"

#include "core/io/json.h"

namespace agenthost {

Dictionary LlmConfig::describe() const {
	Dictionary out;
	out["endpoint"] = endpoint;
	out["model"] = model;
	// 只报"有没有 key"，绝不回显内容：这个字典会进 RPC 回包、进日志、进面板，
	// 任何一处泄漏等于把用户的钱包发出去。
	out["api_key_set"] = !api_key.is_empty();
	out["max_steps"] = max_steps;
	out["max_tokens"] = max_tokens;
	out["timeout_sec"] = timeout_sec;
	out["configured"] = is_configured();
	return out;
}

void LlmToolCallAccumulator::clear() {
	pending.clear();
}

void LlmToolCallAccumulator::ingest(const Vector<Dictionary> &p_deltas) {
	for (int i = 0; i < p_deltas.size(); i++) {
		const Dictionary &delta = p_deltas[i];
		int index = int(delta.get("index", 0));
		if (index < 0) {
			index = 0;
		}
		while (pending.size() <= index) {
			pending.push_back(Pending());
		}
		// Vector<T> 只有 const 的 operator[]，写访问必须走 write 代理。
		Pending &slot = pending.write[index];

		if (delta.has("id")) {
			const Variant id_value = delta["id"];
			if (id_value.get_type() == Variant::STRING && slot.id.is_empty()) {
				slot.id = String(id_value);
			}
		}
		if (!delta.has("function")) {
			continue;
		}
		const Variant fn_value = delta["function"];
		if (fn_value.get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary fn = fn_value;
		if (fn.has("name")) {
			const Variant name_value = fn["name"];
			if (name_value.get_type() == Variant::STRING && slot.name.is_empty()) {
				slot.name = String(name_value);
			}
		}
		if (fn.has("arguments")) {
			const Variant args_value = fn["arguments"];
			if (args_value.get_type() == Variant::STRING) {
				// 分片是**字符串追加**，不是替换：只写 `slot.arguments = args`
				// 会只剩最后一片，得到的是一段截断的 JSON。
				slot.arguments += String(args_value);
			}
		}
	}
}

Array LlmToolCallAccumulator::finish() const {
	Array out;
	for (int i = 0; i < pending.size(); i++) {
		const Pending &slot = pending[i];
		if (slot.name.is_empty()) {
			continue; // 半截调用（只有 id 没有名字）没法执行，丢掉
		}
		Dictionary call;
		call["id"] = slot.id.is_empty() ? String("call_") + itos(i) : slot.id;
		call["name"] = slot.name;
		call["raw"] = slot.arguments;

		Dictionary args;
		if (!slot.arguments.strip_edges().is_empty()) {
			const Variant parsed = JSON::parse_string(slot.arguments);
			if (parsed.get_type() == Variant::DICTIONARY) {
				args = parsed;
			}
		}
		call["arguments"] = args;
		out.push_back(call);
	}
	return out;
}

String build_chat_request(const LlmConfig &p_config, const Array &p_messages, const Array &p_tools) {
	Dictionary body;
	body["model"] = p_config.model;
	body["messages"] = p_messages;
	body["stream"] = true;
	// include_usage：不加的话最后一片只有 finish_reason，拿不到 token 数，
	// 面板上就没法显示"这次花了多少"。有的兼容实现忽略它，所以调用方
	// 必须把"没有 usage"当成正常情况。
	Dictionary stream_options;
	stream_options["include_usage"] = true;
	body["stream_options"] = stream_options;
	if (p_config.max_tokens > 0) {
		body["max_tokens"] = p_config.max_tokens;
	}
	if (!p_tools.is_empty()) {
		body["tools"] = p_tools;
		body["tool_choice"] = "auto";
	}
	return JSON::stringify(body);
}

String tool_result_to_content(bool p_ok, const Variant &p_result, int p_code, const String &p_message, const Dictionary &p_data) {
	Dictionary envelope;
	envelope["ok"] = p_ok;
	if (p_ok) {
		envelope["result"] = p_result;
	} else {
		Dictionary error;
		error["code"] = p_code;
		error["message"] = p_message;
		if (!p_data.is_empty()) {
			error["data"] = p_data;
		}
		envelope["error"] = error;
	}

	String text = JSON::stringify(envelope, "", false);
	// 结果太大会把上下文吃光：一次 scene.tree.get 深度够深就是几万字。
	// 截断时限与 Python 版验收脚本一致（6000），并在尾部说明"被截断了"，
	// 否则模型会以为看到的就是全部。
	constexpr int kMaxContent = 6000;
	if (text.length() > kMaxContent) {
		text = text.substr(0, kMaxContent) + String::utf8("\n…（结果已截断，共 ") + itos(text.length()) + String::utf8(" 字符。需要更多请缩小参数范围，例如用 depth 或 filter 限制）");
	}
	return text;
}

} // namespace agenthost