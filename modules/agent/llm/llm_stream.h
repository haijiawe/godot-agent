/**************************************************************************/
/*  llm_stream.h                                                          */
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

// 一次 HTTPS POST + Server-Sent Events 流的读取器。
//
// 为什么自己写而不复用 scene/main/http_request.h（HTTPRequest 节点）：
//   HTTPRequest 把整个响应体攒完才发 `request_completed`，而模型回包是 SSE
//   流（一行一个 `data: {...}`），要边收边解析：正文要能一条条吐给面板，
//   tool_calls 的 arguments 更是**按分片拼接**的（首片带 id 与函数名，后续片
//   只在 arguments 后面追加字符串），攒到最后再解析等于把增量解析重写一遍。
//   HTTPClient 提供 `read_response_body_chunk()`，正好是增量读。
//
// 线程模型（G122）：网络与 SSE 解析在 `LlmStream` 自己的 worker 线程里跑。
//   主线程只通过 begin()/cancel() 发命令，通过 poll()/take_deltas()/
//   get_phase() 读状态；所有共享状态由 state_mutex 保护。这样模型调用
//   再慢也不会占住编辑器主线程，也不再需要"每帧 poll 一次"来推进网络。
//   HTTPClient 在 begin() 里由主线程创建；connect_to_host() 与随后的轮询、
//   读取、关闭全部由 worker 线程负责。慢 DNS 或不可达网关因此不会冻结编辑器。
//   主线程不再访问它，cancel() 也要先 join worker 才 close()——这是所有权
//   移交，不是跨线程并发访问。

#include "core/crypto/crypto.h"
#include "core/io/http_client.h"
#include "core/os/thread.h"
#include "core/string/ustring.h"
#include "core/templates/vector.h"
#include "core/variant/dictionary.h"

#include <atomic>
#include <mutex>

namespace agent {

// 一片 SSE 增量。一次 poll 可能产出 0 片或多片（一个 TCP 分片里常带好几行）。
struct LlmStreamDelta {
	// 本片正文增量。可能为空（只有 tool_calls 的片）。
	String text;
	// 本片的思考增量（DeepSeek/OpenAI 的 reasoning_content、Anthropic 的
	// thinking_delta）。与正文分开累积：面板用它渲染 Think 行，正文不混入。
	String thinking;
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

	enum Protocol {
		PROTOCOL_OPENAI,
		PROTOCOL_ANTHROPIC,
	};

	LlmStream();
	~LlmStream();

	// 发起一次流式请求。p_url 必须是 https://host[:port]/path 或 http://。
	// 返回 OK 表示"已经排队开始连"，不是"已经成功"——成功要看 poll 后的 phase。
	Error begin(const String &p_url, const PackedStringArray &p_headers, const String &p_body, double p_timeout_sec, Protocol p_protocol = PROTOCOL_OPENAI);

	// 推进一步。主线程调用；worker 已经结束时回收线程，否则立即返回。
	void poll();

	void cancel();

	Phase get_phase() const;
	bool is_active() const;

	// 取走积累的增量（取走后内部清空：调用方每帧必须消费掉，
	// 否则内存会随着一次长回答一直涨）。
	Vector<LlmStreamDelta> take_deltas();

	int get_http_status() const;
	// 失败原因（phase == PHASE_FAILED 时非空）。人读中文，可以直接进工具回包。
	String get_error() const;

private:
	static void _thread_entry(void *p_user);
	void _run();
	void _poll_once();
	void _fail(const String &p_reason);
	void _feed(const uint8_t *p_data, int p_size);
	void _consume_line(const String &p_line, Vector<LlmStreamDelta> &r_out);
	void _consume_anthropic_event(const Dictionary &p_event, Vector<LlmStreamDelta> &r_out);
	bool _parse_url(const String &p_url, String &r_host, int &r_port, String &r_path, bool &r_tls);
	String _error_body_string() const;

	Thread thread;
	std::atomic<bool> cancel_requested{ false };
	// A6: bumped by the worker whenever a poll produced progress (phase change or
	// bytes received). _run() reads it to back the poll sleep off 1 → 16 ms while
	// the stream is quiet, so an idle connection costs almost no CPU.
	std::atomic<uint64_t> progress_seq{ 0 };
	mutable std::recursive_mutex state_mutex;

	Phase phase = PHASE_IDLE;
	Protocol protocol = PROTOCOL_OPENAI;
	Ref<HTTPClient> client;
	// connect_to_host() 参数由 begin() 填入，由 worker 线程在 _run() 开头使用。
	String connect_host;
	int connect_port = 0;
	Ref<TLSOptions> connect_options;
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
	PackedByteArray error_body_bytes;
	double timeout_sec = 0;
	uint64_t deadline_usec = 0;
	// 握手阶段的独立预算（见 kConnectTimeoutSec）。0 表示不判定。
	uint64_t connect_deadline_usec = 0;
};

} // namespace agent
