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
	out["vision_mode"] = vision_mode;
	out["max_images_per_step"] = max_images_per_step;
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

namespace {

// 结果太大会把上下文吃光：一次 scene.tree.get 深度够深就是几万字。
// 截断时限与 Python 版验收脚本一致（6000），并在尾部说明"被截断了"，
// 否则模型会以为看到的就是全部。
constexpr int kMaxContent = 6000;

String _truncate_text(const String &p_text) {
	if (p_text.length() <= kMaxContent) {
		return p_text;
	}
	return p_text.substr(0, kMaxContent) + String::utf8("\n…（结果已截断，共 ") + itos(p_text.length()) + String::utf8(" 字符。需要更多请缩小参数范围，例如用 depth 或 filter 限制）");
}

// 截图类工具（render.screenshot / editor_ui.screenshot）的回包形状：
// {base64, width, height, format, bytes, ...}。fs.read 的二进制回包是
// {content, encoding:"base64"}，没有宽高，不会误判成图片。
bool _looks_like_image(const Dictionary &p_result, String &r_format) {
	if (!p_result.has("base64") || !p_result.has("width") || !p_result.has("height")) {
		return false;
	}
	const Variant payload = p_result["base64"];
	if (payload.get_type() != Variant::STRING || String(payload).is_empty()) {
		return false;
	}
	r_format = String(p_result.get("format", "png")).to_lower();
	return true;
}

} // namespace

ToolResultContent tool_result_to_content(bool p_ok, const Variant &p_result, int p_code, const String &p_message, const Dictionary &p_data,
		const String &p_tool_name, bool p_allow_image, const String &p_omit_reason) {
	ToolResultContent out;
	(void)p_tool_name;

	// p_result 是**完整的 RPC 回包**（tools.call 的 cr.value：{ok, result, undo_seq,
	// ms, dry_run}），不是工具自己的 result。之前这里直接再包一层，模型看到的是
	// result.result.*，截图检测也因此永远摸不到 base64。先拆信封，再把有用字段
	// 平铺回一层。
	Variant payload;
	bool has_payload = false;
	bool payload_is_dict = false;
	Dictionary response;
	if (p_ok && p_result.get_type() == Variant::DICTIONARY) {
		response = p_result;
		if (response.has("result")) {
			payload = response["result"];
			has_payload = true;
		} else {
			// 兼容直接传 payload 的调用方（单测/旧调用点）。
			payload = response;
			has_payload = true;
		}
		payload_is_dict = (payload.get_type() == Variant::DICTIONARY);
	}

	Dictionary envelope;
	envelope["ok"] = p_ok;
	if (p_ok) {
		envelope["result"] = has_payload ? payload : p_result;
		if (response.has("undo_seq")) {
			envelope["undo_seq"] = response["undo_seq"];
		}
		if (response.has("ms")) {
			envelope["ms"] = response["ms"];
		}
		if (response.has("dry_run")) {
			envelope["dry_run"] = response["dry_run"];
		}
	} else {
		Dictionary error;
		error["code"] = p_code;
		error["message"] = p_message;
		if (!p_data.is_empty()) {
			error["data"] = p_data;
		}
		envelope["error"] = error;
	}

	if (payload_is_dict) {
		Dictionary payload_dict = payload;
		String format;
		if (_looks_like_image(payload_dict, format)) {
			// 不管发不发图，base64 都必须从文本里摘掉：留在工具消息里会让
			// 一次几十万字符的结果直接吃光上下文，而且模型也读不懂它。
			Dictionary lean = payload_dict.duplicate();
			lean.erase("base64");
			if (p_allow_image) {
				out.has_image = true;
				out.base64 = String(payload_dict["base64"]);
				out.mime = (format == "jpg" || format == "jpeg") ? "image/jpeg" : "image/png";
				out.width = int(payload_dict.get("width", 0));
				out.height = int(payload_dict.get("height", 0));
				lean["image"] = String::utf8("见紧随其后的图片内容块");
			} else {
				lean["image_omitted"] = p_omit_reason.is_empty()
						? String::utf8("图片未发送（vision_mode 或图片预算不允许）")
						: String::utf8("图片未发送：") + p_omit_reason;
			}
			envelope["result"] = lean;
		}
	}

	out.text = _truncate_text(JSON::stringify(envelope, "", false));
	return out;
}

} // namespace agenthost