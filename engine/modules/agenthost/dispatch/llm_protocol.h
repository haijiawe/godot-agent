#pragma once

// 引擎内 LLM 循环的"协议层"：把对话状态变成 OpenAI chat/completions 的请求体，
// 把 SSE 增量拼成一轮完整的工具调用。
//
// 为什么单独一个文件而不是塞进 dispatcher_llm.cpp：
//   这里全是**纯函数**（没有 Session、没有 Dispatcher、不碰场景），可以在没有
//   网络、没有引擎的情况下单独读一遍就判断对错。真正需要引擎状态的部分
//   （发请求、执行工具、能力位检查）在 dispatch/dispatcher_llm.cpp。
//
// 为什么请求体自己拼而不是 `JSON::stringify` 一个 Dictionary：
//   也可以，但那样字段顺序与"哪些字段被省略"就不可控了（Variant 的 nil 与
//   空数组不同，序列化出来会多出 `"tools":[]`）。这个端点对"多一个空数组"
//   很敏感：某些兼容实现见到空 tools 就当成"没能力"，直接不返回 tool_calls。
//   手工拼一份最小请求，比事后 debug 一个静默降级便宜。

#include "core/string/ustring.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"

namespace agenthost {

// 引擎内 LLM 的配置。**刻意只有一份**，由 runtime 从 EditorSettings 读出来推给
// Dispatcher：dispatch/ 与 llm/ 都不认识 EditorSettings（那两个目录的 forbidden
// 里都有 editor），否则"编辑器层的设置"会渗进协议层。
struct LlmConfig {
	// 例如 https://api.deepseek.com/v1/chat/completions —— 我们要求写**完整**
	// 路径而不是 base：兼容实现的后缀各不相同（/v1/chat/completions、
	// /chat/completions、/v1/messages），猜错一次就是 404，不如让用户写全。
	String endpoint;
	String api_key;
	String model;
	int max_steps = 12;
	int max_tokens = 4096;
	double timeout_sec = 120.0;
	// 图片路由。auto：只把显式截图工具（render.screenshot / editor_ui.screenshot）
	// 的结果转 image_url；always：任何带 base64+宽高的结果都转；never：一律不转，
	// 文本里只留"图未发送"的说明。模型不支持视觉时用 never，避免白烧 token。
	String vision_mode = "auto";
	// 每个模型步最多随请求发几张图。多视角一次要 4 张，默认给 4；超过的图
	// 只在文本里留原因，不静默丢。
	int max_images_per_step = 4;

	bool is_configured() const { return !endpoint.is_empty() && !api_key.is_empty() && !model.is_empty(); }

	// 回给客户端/面板的可见部分。**永远不含 api_key**：只报"配没配"。
	Dictionary describe() const;
};

// 把一轮 SSE 里散落的 tool_call 分片拼成完整调用。
//
// 形状来自 OpenAI 流式协议：第一片给 index/id/type/function.name，后续片只在
// function.arguments 后面追加字符串。**累加顺序不能靠"片到达顺序"**——并行
// 工具调用时不同 index 的片会交错，所以必须按 index 归位。
class LlmToolCallAccumulator {
public:
	void clear();
	void ingest(const Vector<Dictionary> &p_deltas);

	// 拼好的调用：[{ "id": "call_x", "name": "scene_node_create",
	//                "arguments": { ...解析后的字典... }, "raw": "原始 JSON 串" }]
	// arguments 解析失败时 raw 仍然给出，arguments 为空字典——宁可让模型
	// 从错误里学一次，也不要在这里悄悄丢掉一次调用。
	Array finish() const;

	bool is_empty() const { return pending.is_empty(); }

private:
	struct Pending {
		String id;
		String name;
		String arguments;
	};
	// 用 index 做下标；流式协议保证同一 index 的片是有序的。
	Vector<Pending> pending;
};

// 拼一次 chat/completions 请求体。
// p_messages：OpenAI 形状的消息数组（role/content/tool_calls/tool_call_id）。
// p_tools：已经转好的 function 工具数组；空数组时请求体里**不含 tools 字段**。
String build_chat_request(const LlmConfig &p_config, const Array &p_messages, const Array &p_tools);

// 工具结果 → 喂回模型的内容。文本 + 可选图片两段载荷。
//
// 为什么图片不塞在 text 里：截图 base64 是几十万字符，一刀切截断会把 JSON 截成
// 半截（模型解析不了），不截断又会把上下文吃光。图片必须走多模态内容块
// （image_url），文本里只留"有一张图"的说明与尺寸。
//
// 形状选择：OpenAI 的 role=tool 消息只接受文本，图片放 tool 里是各家兼容实现
// 的私约。所以调用方应把 text 放进 tool 消息，再补一条 user 消息装
// [{type:image_url}...]——这条路径在 OpenAI 与兼容端点上都是标准的。
struct ToolResultContent {
	String text; // 喂给 role=tool 的字符串（紧凑 JSON；图片的 base64 已摘掉）
	bool has_image = false;
	String mime; // "image/png" / "image/jpeg"
	String base64; // 原样转载荷，**不截断**
	int width = 0;
	int height = 0;
};

// 工具结果 → 喂回模型的消息文本。改成紧凑 JSON：模型读 JSON 比读"散文 + 冒号"
// 少犯错，而且失败时错误码/修复建议都是结构化字段，直接透传比翻译一遍更准。
// 截图类结果（有 base64 + width + height）不截断图片，文本里摘掉 base64。
//
// p_tool_name / p_allow_image / p_omit_reason 由 dispatcher 按 vision_mode 与
// 图片预算决定：不允许发图时仍然会把 base64 从文本里摘掉（否则几十万字符
// 会直接撑爆工具消息），并在 lean 结果里留 p_omit_reason。
ToolResultContent tool_result_to_content(bool p_ok, const Variant &p_result, int p_code, const String &p_message, const Dictionary &p_data,
		const String &p_tool_name = String(), bool p_allow_image = true, const String &p_omit_reason = String());

} // namespace agenthost