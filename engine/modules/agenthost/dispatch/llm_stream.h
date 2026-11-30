#pragma once

// 一次 HTTPS POST + Server-Sent Events 流的非阻塞读取器。
//
// 为什么自己写而不复用 scene/main/http_request.h（HTTPRequest 节点）：
//   HTTPRequest 把整个响应体攒完才发 `request_completed`，而模型回包是 SSE
//   流（一行一个 `data: {...}`），要边收边解析：正文要能一条条吐给面板，
//   tool_calls 的 arguments 更是**按分片拼接**的（首片带 id 与函数名，后续片
//   只在 arguments 后面追加字符串），攒到最后再解析等于把增量解析重写一遍。
//   HTTPClient 提供 `read_response_body_chunk()`，正好是增量读。
//
// 为什么是"每帧 poll 一次"而不是阻塞读：
//   调用方（dispatcher 的 LLM 循环）跑在主线程。一次模型调用要几秒到几十秒，
//   阻塞读会把编辑器整块冻住——这正是本模块一路坚持的"主线程不许阻塞"
//   （见 event/task_queue.h 开头那段）。所以这里是一个状态机：
//   begin() 发起，poll() 每帧推一步，调用方从 deltas() 取已经解析好的增量。
//
// 线程模型：只在主线程使用。内部持有的 HTTPClient 是 Ref，不跨线程。

#include "core/io/http_client.h"
#include "core/string/ustring.h"
#include "core/templates/vector.h"
#include "core/variant/dictionary.h"

namespace agenthost {

// 一片 SSE 增量。一次 poll 可能产出 0 片或多片（一个 TCP 分片里常带好几行）。
struct LlmStreamDelta {
	// 本片正文增量。可能为空（只有 tool_calls 的片）。
	String text;
	// 本片的 tool_call 分片，原样保留 OpenAI 的 delta 形状：
	//   { "index": 0, "id": "call_x", "type": "function",
	//     "function": { "name": "scene_node_create", "arguments": "{\"path\":" } }
	// 拼装是 llm_protocol 的事，这里不猜结构。
	Vector<Dictionary> tool_calls;
	// 本片带的 finish_reason（通常只有最后一片有）。
	String finish_reason;
	// usage 只在 stream_options.include_usage 时出现在最后一片。
	int prompt_tokens = 0;
	int completion_tokens = 0;
	bool has_usage = false;
};

class LlmStream {
public:
	enum Phase {
		PHASE_IDLE,
		PHASE_CONNECTING, // TCP + TLS 握手
		PHASE_REQUESTING, // 已发请求，等首包
		PHASE_READING, // 正在读 SSE
		PHASE_DONE, // 收到 [DONE] 或服务端正常关闭
		PHASE_FAILED,
	};

	LlmStream();
	~LlmStream();

	// 发起一次流式请求。p_url 必须是 https://host[:port]/path 或 http://。
	// 返回 OK 表示"已经排队开始连"，不是"已经成功"——成功要看 poll 后的 phase。
	Error begin(const String &p_url, const PackedStringArray &p_headers, const String &p_body, double p_timeout_sec);

	// 推进一步。非阻塞；可以在同一帧里反复调，直到没有进展（本函数内部限次）。
	void poll();

	void cancel();

	Phase get_phase() const { return phase; }
	bool is_active() const { return phase == PHASE_CONNECTING || phase == PHASE_REQUESTING || phase == PHASE_READING; }

	// 取走积累的增量（取走后内部清空：调用方每帧必须消费掉，
	// 否则内存会随着一次长回答一直涨）。
	Vector<LlmStreamDelta> take_deltas();

	int get_http_status() const { return http_status; }
	// 失败原因（phase == PHASE_FAILED 时非空）。人读中文，可以直接进工具回包。
	const String &get_error() const { return error; }

private:
	void _fail(const String &p_reason);
	void _feed(const uint8_t *p_data, int p_size);
	void _consume_line(const String &p_line, Vector<LlmStreamDelta> &r_out);
	bool _parse_url(const String &p_url, String &r_host, int &r_port, String &r_path, bool &r_tls);

	Phase phase = PHASE_IDLE;
	Ref<HTTPClient> client;
	Vector<LlmStreamDelta> deltas;
	String error;
	String body;
	// 请求路径（"https://h/v1/chat/completions" 里的 "/v1/chat/completions"）。
	// HTTPClient::request() 的第二个参数只要路径，传整条 URL 会被
	// _check_request_url 判成 ERR_INVALID_PARAMETER（真机踩过，见 docs/16-gotchas）。
	String request_path;
	Vector<String> request_headers;
	int http_status = 0;
	// SSE 行缓冲：TCP 分片会在任意字节处切断，必须等到 '\n' 才能把一行
	// 当 UTF-8 字符串解析（切在多字节字符中间会得到替换字节）。
	Vector<uint8_t> line_buffer;
	// 4xx/5xx 的响应体不是 SSE，整段收下来当错误正文（见 llm_stream.cpp 的
	// PHASE_REQUESTING 分支）。混在一起解析会让用户只看到一个状态码。
	bool error_body_mode = false;
	bool body_seen = false;
	String error_body_text;
	double timeout_sec = 0;
	uint64_t deadline_usec = 0;
};

} // namespace agenthost