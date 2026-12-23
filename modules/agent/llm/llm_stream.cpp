/**************************************************************************/
/*  llm_stream.cpp                                                        */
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

// HTTPS + SSE 的实现。线程模型与设计理由见 llm_stream.h 开头。

#include "llm_stream.h"

#include "core/crypto/crypto.h"
#include "core/io/http_client.h"
#include "core/io/json.h"
#include "core/os/os.h"
#include "core/string/translation_server.h"

#include <chrono>
#include <cstring>
#include <thread>

namespace agent {

// 单帧最多推进几轮 poll：一次 SSE 分片可能带很多行，但每帧的耗时要有个上限，
// 否则"模型在吐字"的时候编辑器帧率会跟着抖。取 8 是经验值——正常流量下
// 一帧 1~2 轮就够，突发分片也能在几帧内消化完。
static constexpr int kMaxPollStepsPerFrame = 8;

// 读的块大小。SSE 每行通常几百字节，4 KB 能一次拿到多行又不至于让
// 单帧读太久。
static constexpr int kReadChunkSize = 4096;

// TCP + TLS 握手的独立预算。请求本身的 deadline 是"模型多久没吐完"的上限
// （常见 120 s），拿来当连接超时等于让一次不存在的端点吃掉整段等待。
static constexpr double kConnectTimeoutSec = 8.0;

LlmStream::LlmStream() {}

LlmStream::~LlmStream() {
	cancel();
}

Error LlmStream::begin(const String &p_url, const PackedStringArray &p_headers, const String &p_body, double p_timeout_sec, Protocol p_protocol) {
	cancel();
	protocol = p_protocol;

	String host;
	String path;
	int port = 0;
	bool tls = true;
	if (!_parse_url(p_url, host, port, path, tls)) {
		std::lock_guard<std::recursive_mutex> lock(state_mutex);
		phase = PHASE_FAILED;
		error = TTR("Not a valid http(s) URL: ") + p_url;
		return ERR_INVALID_PARAMETER;
	}

	client = Ref<HTTPClient>(HTTPClient::create());
	if (client.is_null()) {
		std::lock_guard<std::recursive_mutex> lock(state_mutex);
		phase = PHASE_FAILED;
		error = TTR("Failed to create HTTPClient (is this build missing a network driver?)");
		return ERR_UNAVAILABLE;
	}
	client->set_read_chunk_size(kReadChunkSize);

	Ref<TLSOptions> tls_options;
	if (tls) {
		// TLSOptions::client() 走引擎自带的受信根证书（thirdparty/mbedtls +
		// core/crypto 的 CA 表），所以这里不需要用户提供证书。
		tls_options = TLSOptions::client();
	}
	// connect_to_host() 在 worker 线程里执行（见 _run），这里只移交参数。
	connect_host = host;
	connect_port = port;
	connect_options = tls_options;

	request_headers.clear();
	for (int i = 0; i < p_headers.size(); i++) {
		request_headers.push_back(p_headers[i]);
	}
	body = p_body;
	request_path = path;
	error = String();
	deltas.clear();
	line_buffer.clear();
	body_seen = false;
	http_status = 0;
	error_body_mode = false;
	error_body_bytes.clear();
	timeout_sec = p_timeout_sec;
	deadline_usec = (p_timeout_sec > 0) ? (OS::get_singleton()->get_ticks_usec() + uint64_t(p_timeout_sec * 1000000.0)) : 0;
	// A half-open route (a provider that moved to a new port, or a firewall that
	// drops the SYN) leaves the connect stage spinning until the *whole* request
	// deadline, which can be minutes or, when the caller's own budget is shorter,
	// until the caller gives up with no explanation. Give the handshake its own
	// shorter deadline so a dead endpoint fails fast and the retry (which reads the
	// current config) gets a chance inside the caller's budget.
	const double connect_budget = (p_timeout_sec > 0) ? MIN(p_timeout_sec, kConnectTimeoutSec) : kConnectTimeoutSec;
	connect_deadline_usec = OS::get_singleton()->get_ticks_usec() + uint64_t(connect_budget * 1000000.0);
	{
		std::lock_guard<std::recursive_mutex> lock(state_mutex);
		phase = PHASE_CONNECTING;
	}
	cancel_requested.store(false);
	progress_seq.store(0, std::memory_order_relaxed);
	const Thread::ID id = thread.start(_thread_entry, this);
	if (id == Thread::UNASSIGNED_ID) {
		std::lock_guard<std::recursive_mutex> lock(state_mutex);
		_fail(TTR("Failed to start the LLM network thread"));
		return ERR_CANT_CREATE;
	}
	return OK;
}

void LlmStream::cancel() {
	cancel_requested.store(true);
	if (thread.is_started()) {
		thread.wait_to_finish();
	}
	{
		std::lock_guard<std::recursive_mutex> lock(state_mutex);
		if (client.is_valid()) {
			client->close();
			client.unref();
		}
		phase = PHASE_IDLE;
		line_buffer.clear();
		deltas.clear();
		body_seen = false;
		body = String();
		request_headers.clear();
	}
}

void LlmStream::_thread_entry(void *p_user) {
	static_cast<LlmStream *>(p_user)->_run();
}

void LlmStream::_run() {
	// DNS and the TCP connect block; running them here keeps a slow or
	// unreachable gateway from freezing the editor while the user waits.
	Error connect_error = OK;
	{
		std::lock_guard<std::recursive_mutex> lock(state_mutex);
		if (client.is_null()) {
			_fail(TTR("Failed to create HTTPClient (is this build missing a network driver?)"));
			connect_error = ERR_UNAVAILABLE;
		} else {
			connect_error = client->connect_to_host(connect_host, connect_port, connect_options);
			if (connect_error != OK) {
				_fail(TTR("Failed to connect to {connect_host}:{connect_port} (error {v2})").format(Dictionary({ { "connect_host", connect_host }, { "connect_port", connect_port }, { "v2", int(connect_error) } })));
			}
		}
	}
	if (connect_error != OK) {
		return;
	}
	// A6: adaptive poll backoff. 1 ms while data is moving keeps token latency
	// unchanged; while the stream is quiet (waiting for TCP/TLS, the first token,
	// or a slow gap between deltas) the sleep doubles up to 16 ms. Any progress
	// resets it to 1 ms immediately (see progress_seq).
	static constexpr int kMinPollSleepMs = 1;
	static constexpr int kMaxPollSleepMs = 16;
	uint64_t last_progress = progress_seq.load(std::memory_order_relaxed);
	int sleep_ms = kMinPollSleepMs;
	while (!cancel_requested.load(std::memory_order_relaxed)) {
		if (!is_active()) {
			break;
		}
		_poll_once();
		const uint64_t progress = progress_seq.load(std::memory_order_relaxed);
		if (progress != last_progress) {
			last_progress = progress;
			sleep_ms = kMinPollSleepMs;
		} else {
			sleep_ms = MIN(sleep_ms * 2, kMaxPollSleepMs);
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(sleep_ms));
	}
}

void LlmStream::poll() {
	if (thread.is_started() && !is_active()) {
		thread.wait_to_finish();
	}
}

bool LlmStream::_parse_url(const String &p_url, String &r_host, int &r_port, String &r_path, bool &r_tls) {
	String rest;
	if (p_url.begins_with("https://")) {
		rest = p_url.substr(8);
		r_tls = true;
		r_port = 443;
	} else if (p_url.begins_with("http://")) {
		rest = p_url.substr(7);
		r_tls = false;
		r_port = 80;
	} else {
		return false;
	}

	const int slash = rest.find("/");
	String authority = (slash >= 0) ? rest.substr(0, slash) : rest;
	r_path = (slash >= 0) ? rest.substr(slash) : String("/");

	// 显式端口：http://host:8080/x。IPv6 字面量（[::1]:443）这里不支持——
	// 我们只用公开 API 端点，写完整支持只会让解析器多一段没人走的代码。
	const int colon = authority.find(":");
	if (colon > 0) {
		r_host = authority.substr(0, colon);
		const String port_text = authority.substr(colon + 1);
		const int parsed = int(port_text.to_int());
		if (parsed <= 0 || parsed > 65535) {
			return false;
		}
		r_port = parsed;
	} else {
		r_host = authority;
	}
	return !r_host.is_empty();
}

void LlmStream::_fail(const String &p_reason) {
	std::lock_guard<std::recursive_mutex> lock(state_mutex);
	error = p_reason;
	phase = PHASE_FAILED;
	if (client.is_valid()) {
		client->close();
	}
}

void LlmStream::_poll_once() {
	std::lock_guard<std::recursive_mutex> lock(state_mutex);
	if (!is_active() || client.is_null()) {
		return;
	}

	if (deadline_usec != 0 && OS::get_singleton()->get_ticks_usec() > deadline_usec) {
		_fail(TTR("Request timed out (no completion after %.0f seconds)").replace("%.0f", String::num(timeout_sec, 0)));
		return;
	}
	if (phase == PHASE_CONNECTING && connect_deadline_usec != 0 && OS::get_singleton()->get_ticks_usec() > connect_deadline_usec) {
		_fail(TTR("Connection timed out: the endpoint did not answer the handshake in time"));
		return;
	}

	for (int step = 0; step < kMaxPollStepsPerFrame; step++) {
		if (!is_active() || client.is_null()) {
			return;
		}

		client->poll();
		const HTTPClient::Status status = client->get_status();

		switch (phase) {
			case PHASE_CONNECTING: {
				if (status == HTTPClient::STATUS_CONNECTED) {
					const CharString body_utf8 = body.utf8();
					const Error err = client->request(HTTPClient::METHOD_POST, request_path, request_headers, (const uint8_t *)body_utf8.get_data(), body_utf8.length());
					if (err != OK) {
						_fail(TTR("Failed to send request (error ") + itos(err) + TTR(")"));
						return;
					}
					phase = PHASE_REQUESTING;
					progress_seq.fetch_add(1, std::memory_order_relaxed);
					continue;
				}
				if (status == HTTPClient::STATUS_CANT_RESOLVE) {
					_fail(TTR("DNS resolution failed: cannot reach this address"));
					return;
				}
				if (status == HTTPClient::STATUS_CANT_CONNECT || status == HTTPClient::STATUS_CONNECTION_ERROR) {
					_fail(TTR("Connection failed: refused or unreachable"));
					return;
				}
				if (status == HTTPClient::STATUS_TLS_HANDSHAKE_ERROR) {
					_fail(TTR("TLS handshake failed: certificate validation failed or the peer is not TLS"));
					return;
				}
				return; // 还在连，等下一帧
			}

			case PHASE_REQUESTING: {
				if (status == HTTPClient::STATUS_CONNECTION_ERROR) {
					_fail(TTR("Connection error during request"));
					return;
				}
				if (!client->has_response()) {
					return; // 等服务端首包
				}
				http_status = client->get_response_code();
				phase = PHASE_READING;
				progress_seq.fetch_add(1, std::memory_order_relaxed);
				// 4xx/5xx 的响应体不是 SSE：整段收下来当错误正文，
				// 否则会被 SSE 解析器当成坏行全部丢掉，用户只能看到一个状态码。
				error_body_mode = (http_status >= 400);
				continue;
			}

			case PHASE_READING: {
				// 只有 status == STATUS_BODY 时才有正文可读。别的时候调
				// read_response_body_chunk() 会被引擎断言（`status != STATUS_BODY`
				// → 返回空 PackedByteArray + 一条 ERROR），日志里看着像出错了。
				if (status == HTTPClient::STATUS_BODY) {
					int guard = 0;
					while (true) {
						// 每读一块之后引擎可能已经把状态推成 CONNECTED/DISCONNECTED，
						// 这时再调一次就会命中 `status != STATUS_BODY` 断言并打 ERROR。
						// 所以判断必须放进循环里，不能只在进循环前看一次。
						if (client->get_status() != HTTPClient::STATUS_BODY) {
							break;
						}
						const PackedByteArray chunk = client->read_response_body_chunk();
						if (chunk.size() == 0) {
							break;
						}
						_feed(chunk.ptr(), int(chunk.size()));
						if (++guard > 64) {
							break; // 单个分片过大时让出这一帧
						}
					}
				}
				if (phase != PHASE_READING) {
					return; // 已经被 [DONE] 或错误收尾
				}
				// body 读完且连接还在（keep-alive）时引擎把状态推回 STATUS_CONNECTED。
				// 有些中转不发 [DONE]，这时它是"正常结束"，不是"还在等"。
				if (status == HTTPClient::STATUS_CONNECTED) {
					if (error_body_mode) {
						_fail(String::utf8("HTTP ") + itos(http_status) + String::utf8("：") + _error_body_string());
					} else if (body_seen) {
						phase = PHASE_DONE;
					} else {
						_fail(TTR("The server ended the response without any content"));
					}
					client->close();
					return;
				}
				if (status == HTTPClient::STATUS_DISCONNECTED) {
					// 服务端直接关连接（有些中转不发 [DONE]）：把已经写下的
					// 内容当正常结束。没有内容的空结束才是失败。
					if (error_body_mode) {
						_fail(String::utf8("HTTP ") + itos(http_status) + String::utf8("：") + _error_body_string());
					} else {
						phase = PHASE_DONE;
					}
					client->close();
				}
				if (status == HTTPClient::STATUS_CONNECTION_ERROR) {
					// 读一半断了：已经收到的增量仍然有效（调用方自己判断
					// 是否可用），但这一轮算失败，让上层决定重试。
					_fail(TTR("Connection lost while reading the response"));
				}
				return;
			}

			default:
				return;
		}
	}
}

String LlmStream::_error_body_string() const {
	if (error_body_bytes.is_empty()) {
		return String();
	}
	return String::utf8((const char *)error_body_bytes.ptr(), error_body_bytes.size()).strip_edges();
}

void LlmStream::_feed(const uint8_t *p_data, int p_size) {
	if (p_size > 0) {
		body_seen = true;
		progress_seq.fetch_add(1, std::memory_order_relaxed);
	}
	if (error_body_mode) {
		// Error pages are diagnostic only; cap the retained body so a broken
		// gateway streaming a huge HTML page cannot grow memory without bound.
		static constexpr int kMaxErrorBodyBytes = 64 * 1024;
		const int room = kMaxErrorBodyBytes - int(error_body_bytes.size());
		if (p_size > 0 && room > 0) {
			const int take = MIN(p_size, room);
			const int old_size = error_body_bytes.size();
			error_body_bytes.resize(old_size + take);
			memcpy(error_body_bytes.ptrw() + old_size, p_data, take);
		}
		return;
	}
	for (int i = 0; i < p_size; i++) {
		const uint8_t byte = p_data[i];
		if (byte == '\n') {
			// 去掉行尾 '\r'（SSE 允许 CRLF），空行是事件分隔符，直接跳过。
			int len = int(line_buffer.size());
			if (len > 0 && line_buffer[len - 1] == '\r') {
				len--;
			}
			const String line = String::utf8((const char *)line_buffer.ptr(), len);
			line_buffer.clear();
			if (!line.is_empty() && phase == PHASE_READING) {
				_consume_line(line, deltas);
			}
		} else {
			line_buffer.push_back(byte);
		}
	}
}

void LlmStream::_consume_line(const String &p_line, Vector<LlmStreamDelta> &r_out) {
	if (!p_line.begins_with("data:")) {
		// "event:" / "id:" / 注释行（":" 开头）都不是数据，忽略。
		return;
	}
	const String payload = p_line.substr(5).strip_edges();
	if (payload.is_empty()) {
		return;
	}
	if (payload == "[DONE]") {
		phase = PHASE_DONE;
		if (client.is_valid()) {
			client->close();
		}
		return;
	}

	const Variant parsed = JSON::parse_string(payload);
	if (parsed.get_type() != Variant::DICTIONARY) {
		return; // 心跳或非 JSON 行
	}
	const Dictionary dict = parsed;

	if (protocol == PROTOCOL_ANTHROPIC) {
		_consume_anthropic_event(dict, r_out);
		return;
	}

	if (dict.has("error")) {
		String message = TTR("Model service returned an error");
		const Variant err_value = dict["error"];
		if (err_value.get_type() == Variant::DICTIONARY) {
			const Dictionary err_dict = err_value;
			if (err_dict.has("message")) {
				message = String(err_dict["message"]);
			}
		} else if (err_value.get_type() == Variant::STRING) {
			message = String(err_value);
		}
		_fail(message);
		return;
	}

	if (dict.has("usage")) {
		const Variant usage_value = dict["usage"];
		if (usage_value.get_type() == Variant::DICTIONARY) {
			const Dictionary usage = usage_value;
			if (usage.has("prompt_tokens") || usage.has("completion_tokens")) {
				LlmStreamDelta tail;
				tail.prompt_tokens = int(usage.get("prompt_tokens", 0));
				tail.completion_tokens = int(usage.get("completion_tokens", 0));
				tail.has_usage = true;
				r_out.push_back(tail);
			}
		}
	}

	if (!dict.has("choices")) {
		return;
	}
	const Variant choices_value = dict["choices"];
	if (choices_value.get_type() != Variant::ARRAY) {
		return;
	}
	const Array choices = choices_value;
	for (int i = 0; i < choices.size(); i++) {
		const Variant choice_value = choices[i];
		if (choice_value.get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary choice = choice_value;

		LlmStreamDelta delta;
		if (choice.has("finish_reason")) {
			const Variant finish = choice["finish_reason"];
			if (finish.get_type() == Variant::STRING) {
				delta.finish_reason = String(finish);
			}
		}

		if (choice.has("delta")) {
			const Variant delta_value = choice["delta"];
			if (delta_value.get_type() == Variant::DICTIONARY) {
				const Dictionary delta_dict = delta_value;
				if (delta_dict.has("content")) {
					const Variant content = delta_dict["content"];
					if (content.get_type() == Variant::STRING) {
						delta.text = String(content);
					}
				}
				// DeepSeek and the OpenAI-compatible gateways put the visible
				// deliberation on its own channel; folding it into text would
				// mix the Think row into the answer.
				if (delta_dict.has("reasoning_content")) {
					const Variant reasoning = delta_dict["reasoning_content"];
					if (reasoning.get_type() == Variant::STRING) {
						delta.thinking = String(reasoning);
					}
				}
				if (delta_dict.has("tool_calls")) {
					const Variant calls_value = delta_dict["tool_calls"];
					if (calls_value.get_type() == Variant::ARRAY) {
						const Array calls = calls_value;
						for (int c = 0; c < calls.size(); c++) {
							if (calls[c].get_type() == Variant::DICTIONARY) {
								delta.tool_calls.push_back(Dictionary(calls[c]));
							}
						}
					}
				}
			}
		}

		if (!delta.text.is_empty() || !delta.thinking.is_empty() || !delta.tool_calls.is_empty() || !delta.finish_reason.is_empty()) {
			r_out.push_back(delta);
		}
	}
}

void LlmStream::_consume_anthropic_event(const Dictionary &p_event, Vector<LlmStreamDelta> &r_out) {
	const String type = String(p_event.get("type", ""));

	if (type == "error") {
		String message = TTR("Model service returned an error");
		const Variant error_value = p_event.get("error", Variant());
		if (error_value.get_type() == Variant::DICTIONARY) {
			const Dictionary error_dict = error_value;
			if (error_dict.has("message")) {
				message = String(error_dict["message"]);
			}
		} else if (error_value.get_type() == Variant::STRING) {
			message = String(error_value);
		}
		_fail(message);
		return;
	}

	if (type == "message_start") {
		const Variant message_value = p_event.get("message", Variant());
		if (message_value.get_type() == Variant::DICTIONARY) {
			const Dictionary message = message_value;
			const Variant usage_value = message.get("usage", Variant());
			if (usage_value.get_type() == Variant::DICTIONARY) {
				const Dictionary usage = usage_value;
				const int input_tokens = int(usage.get("input_tokens", 0));
				if (input_tokens > 0) {
					LlmStreamDelta delta;
					delta.prompt_tokens = input_tokens;
					delta.has_usage = true;
					r_out.push_back(delta);
				}
			}
		}
		return;
	}

	if (type == "content_block_start") {
		const int index = int(p_event.get("index", 0));
		const Variant block_value = p_event.get("content_block", Variant());
		if (block_value.get_type() != Variant::DICTIONARY) {
			return;
		}
		const Dictionary block = block_value;
		const String block_type = String(block.get("type", ""));
		if (block_type == "text") {
			const String text = String(block.get("text", ""));
			if (!text.is_empty()) {
				LlmStreamDelta delta;
				delta.text = text;
				r_out.push_back(delta);
			}
		} else if (block_type == "tool_use") {
			Dictionary function;
			function["name"] = String(block.get("name", ""));
			const Variant input = block.get("input", Variant());
			if (input.get_type() == Variant::DICTIONARY && !Dictionary(input).is_empty()) {
				function["arguments"] = JSON::stringify(input);
			} else if (input.get_type() == Variant::STRING) {
				function["arguments"] = String(input);
			}
			if (!String(function["name"]).is_empty()) {
				Dictionary call;
				call["index"] = index;
				call["id"] = String(block.get("id", String("call_") + itos(index)));
				call["type"] = "function";
				call["function"] = function;
				LlmStreamDelta delta;
				delta.tool_calls.push_back(call);
				r_out.push_back(delta);
			}
		}
		return;
	}

	if (type == "content_block_delta") {
		const int index = int(p_event.get("index", 0));
		const Variant delta_value = p_event.get("delta", Variant());
		if (delta_value.get_type() != Variant::DICTIONARY) {
			return;
		}
		const Dictionary delta_dict = delta_value;
		const String delta_type = String(delta_dict.get("type", ""));
		if (delta_type == "text_delta") {
			const String text = String(delta_dict.get("text", ""));
			if (!text.is_empty()) {
				LlmStreamDelta delta;
				delta.text = text;
				r_out.push_back(delta);
			}
		} else if (delta_type == "thinking_delta") {
			// Extended thinking arrives as its own block type; keep it on the
			// thinking channel so the panel can show it under "Think".
			const String thinking = String(delta_dict.get("thinking", ""));
			if (!thinking.is_empty()) {
				LlmStreamDelta delta;
				delta.thinking = thinking;
				r_out.push_back(delta);
			}
		} else if (delta_type == "input_json_delta") {
			const String partial = String(delta_dict.get("partial_json", ""));
			if (!partial.is_empty()) {
				Dictionary function;
				function["arguments"] = partial;
				Dictionary call;
				call["index"] = index;
				call["function"] = function;
				LlmStreamDelta delta;
				delta.tool_calls.push_back(call);
				r_out.push_back(delta);
			}
		}
		return;
	}

	if (type == "message_delta") {
		LlmStreamDelta delta;
		const Variant delta_value = p_event.get("delta", Variant());
		if (delta_value.get_type() == Variant::DICTIONARY) {
			const Dictionary delta_dict = delta_value;
			const String stop_reason = String(delta_dict.get("stop_reason", ""));
			if (!stop_reason.is_empty()) {
				if (stop_reason == "tool_use") {
					delta.finish_reason = "tool_calls";
				} else if (stop_reason == "end_turn" || stop_reason == "stop_sequence") {
					delta.finish_reason = "stop";
				} else if (stop_reason == "max_tokens") {
					delta.finish_reason = "length";
				} else {
					delta.finish_reason = stop_reason;
				}
			}
		}
		const Variant usage_value = p_event.get("usage", Variant());
		if (usage_value.get_type() == Variant::DICTIONARY) {
			const Dictionary usage = usage_value;
			const int output_tokens = int(usage.get("output_tokens", 0));
			if (output_tokens > 0) {
				delta.completion_tokens = output_tokens;
				delta.has_usage = true;
			}
		}
		if (!delta.finish_reason.is_empty() || delta.has_usage) {
			r_out.push_back(delta);
		}
		return;
	}

	if (type == "message_stop") {
		phase = PHASE_DONE;
		if (client.is_valid()) {
			client->close();
		}
	}
}

LlmStream::Phase LlmStream::get_phase() const {
	std::lock_guard<std::recursive_mutex> lock(state_mutex);
	return phase;
}

bool LlmStream::is_active() const {
	std::lock_guard<std::recursive_mutex> lock(state_mutex);
	return phase == PHASE_CONNECTING || phase == PHASE_REQUESTING || phase == PHASE_READING;
}

int LlmStream::get_http_status() const {
	std::lock_guard<std::recursive_mutex> lock(state_mutex);
	return http_status;
}

String LlmStream::get_error() const {
	std::lock_guard<std::recursive_mutex> lock(state_mutex);
	return error;
}

Vector<LlmStreamDelta> LlmStream::take_deltas() {
	std::lock_guard<std::recursive_mutex> lock(state_mutex);
	// Vector 没有 swap：拷贝 + 清空。增量都是小对象（几个 String + 字典数组），
	// 一次复制的量远小于"每帧重新分配整个向量"的代价。
	Vector<LlmStreamDelta> out = deltas;
	deltas.clear();
	return out;
}

} // namespace agent
