// rpc_codec.cpp — JSON-RPC 2.0 的编解码实现。见 rpc_codec.h 的设计说明。
//
// 本文件只依赖 core/（JSON、String、Dictionary），不依赖 websocket / scene / editor。
// 所以它能被一个独立 TU 编进来做真实断言测试，不需要起引擎。

#include "rpc_codec.h"

#include "core/io/json.h"
#include "core/math/math_funcs.h"

namespace agenthost {
namespace io {

namespace {

// 造一条"结构非法"的消息。raw 保留原始对象（可能为空），方便 dispatch 打日志时分得清
// "客户端连 jsonrpc 都没给"和"给了个错的"。
ParsedMessage make_invalid(rpc::ErrorCode p_code, const char *p_reason,
		const Dictionary &p_raw = Dictionary()) {
	ParsedMessage m;
	m.kind = MsgKind::Invalid;
	m.error = p_code;
	m.raw = p_raw;
	m.error_data = Dictionary();
	m.error_data[kFieldReason] = String::utf8(p_reason);
	return m;
}

Variant dict_get(const Dictionary &p_dict, const char *p_key) {
	return p_dict.get(p_key, Variant());
}

} // namespace

String error_message(rpc::ErrorCode p_code, const String &p_detail) {
	// 名字来自生成物（errors.gen.h 的 error_name），不在这里手写字符串：
	// 错误码一旦在 specs 里改名，这里自动跟着变。
	String base = String::utf8(rpc::error_name(p_code));
	if (p_detail.is_empty()) {
		return base;
	}
	// 形状见 docs/05-protocol.md:138 的 "invalid_params: node.set"。
	return base + ": " + p_detail;
}

ParsedMessage decode_message(const Variant &p_value) {
	// 数组元素/顶层值必须是对象。给标量（"hi"、42）说明客户端写错了，
	// 不是我们解析器的问题，所以是 invalid_request 而不是 parse_error。
	if (p_value.get_type() != Variant::DICTIONARY) {
		ParsedMessage m = make_invalid(rpc::ErrorCode::InvalidRequest, "message_not_object");
		return m;
	}

	const Dictionary raw = p_value;

	// 1) jsonrpc 必须是字符串 "2.0"。
	//    这里不接受缺省：JSON-RPC 2.0 要求该字段存在，缺了就是 1.0 风格的消息，
	//    与其猜它想干什么，不如直接说清楚。
	const Variant jv = dict_get(raw, kFieldJsonRpc);
	if (jv.get_type() != Variant::STRING || String(jv) != rpc::kWireVersion) {
		ParsedMessage m = make_invalid(rpc::ErrorCode::InvalidRequest, "bad_jsonrpc", raw);
		return m;
	}

	ParsedMessage m;
	m.raw = raw;

	// 2) id：字符串 / 整数 / 浮点 / null 合法；数组和对象是 spec 明确禁止的。
	//    注意 null 也算"有 id"——要回一条 id=null 的响应，而不是当成通知吞掉。
	if (raw.has(kFieldId)) {
		const Variant idv = raw[kFieldId];
		const Variant::Type t = idv.get_type();
		if (t != Variant::STRING && t != Variant::INT && t != Variant::FLOAT && t != Variant::NIL) {
			ParsedMessage bad = make_invalid(rpc::ErrorCode::InvalidRequest, "bad_id_type", raw);
			return bad;
		}
		m.has_id = true;
		m.id = idv;
	}

	// 3) method 必须是字符串。没有 method 的合法形状只有"客户端发来的响应"，
	//    而 M1 的服务端从不发起请求，所以一律拒（M3 起若实现服务端→客户端请求，
	//    这里的判断要放宽，那时再改，现在不要预留空分支）。
	const Variant mv = dict_get(raw, kFieldMethod);
	if (mv.get_type() != Variant::STRING) {
		ParsedMessage bad = make_invalid(rpc::ErrorCode::InvalidRequest, "missing_method", raw);
		bad.has_id = m.has_id;
		bad.id = m.id;
		return bad;
	}
	m.method = String(mv);

	// 4) params：缺省/null = 空对象；必须是**具名对象**。
	//    docs/05-protocol.md:205 明确"全部用具名对象，不用位置参数"，
	//    所以数组形式的 params 在这里就拒掉，不要等 dispatch 里再 dealing。
	if (raw.has(kFieldParams)) {
		const Variant pv = raw[kFieldParams];
		const Variant::Type t = pv.get_type();
		if (t == Variant::DICTIONARY) {
			m.params = Dictionary(pv);
		} else if (t == Variant::NIL) {
			// 显式 null 等价于"没有参数"。
		} else {
			ParsedMessage bad = make_invalid(rpc::ErrorCode::InvalidParams, "params_must_be_object", raw);
			bad.has_id = m.has_id;
			bad.id = m.id;
			bad.method = m.method;
			return bad;
		}
	}

	m.kind = m.has_id ? MsgKind::Request : MsgKind::Notification;
	return m;
}

// 把 JSON 里的整数浮点还原成 INT。
//
// 为什么必须做：Godot 的 JSON 解析器把**所有**数字都解析成 double
// （core/io/json.cpp:393 `double number = String::to_float(...)`，
//  :395/:396 写进 TK_NUMBER，:448/:449 再 `r_value = r_token.value`）。
// 于是客户端发的 `"id": 1` 到这里是 float 1.0、`"depth": 2` 也是 float 2.0。
// 后果（实测）：
//   - id 校验要求整数或字符串 → 每条请求都被判 -32600；
//   - 工具参数里的整数（depth/limit）在 dispatch 的类型检查里同样对不上。
// 修在**入口一次**，而不是让每个校验点都去理解"float 也可能是整数"：
// 那样每个新校验点都要重复一遍这个知识，且必然有人漏掉。
//
// 只转换**值恰好是整数**的浮点：position.x = 1.5 仍是 float，语义不变。
// 超过 2^53 的整数在 double 里已经不精确，转换没有额外损失。
static Variant _normalize_json_numbers(const Variant &p_value) {
	switch (p_value.get_type()) {
		case Variant::DICTIONARY: {
			const Dictionary in = p_value;
			Dictionary out;
			for (const KeyValue<Variant, Variant> &kv : in) {
				out[kv.key] = _normalize_json_numbers(kv.value);
			}
			return out;
		}
		case Variant::ARRAY: {
			const Array in = p_value;
			Array out;
			out.resize(in.size());
			for (int i = 0; i < in.size(); i++) {
				out[i] = _normalize_json_numbers(in[i]);
			}
			return out;
		}
		case Variant::FLOAT: {
			const double d = p_value;
			const double rounded = Math::round(d);
			// 上界 2^53：double 能精确表示的整数上限，超出后取整无意义。
			if (d == rounded && Math::abs(d) <= 9007199254740992.0) {
				return Variant((int64_t)rounded);
			}
			return p_value;
		}
		default:
			return p_value;
	}
}

ParsedFrame decode_frame(const String &p_text) {
	ParsedFrame frame;

	// 体积检查先用**字符数**而不是 utf8 字节数：字符数 ≤ 字节数，所以"字符数超限"
	// 必然"字节数超限"——只会漏报不会误判，却省掉一次 utf8() 编码分配。
	// （漏报的那部分由 WebSocketPeer 自己的 inbound_buffer_size 兜底，见 ws_server.h。）
	if ((int64_t)p_text.length() > (int64_t)rpc::kMaxFrameBytes) {
		frame.frame_failed = true;
		frame.frame_error = rpc::ErrorCode::InvalidRequest;
		frame.frame_error_data = Dictionary();
		frame.frame_error_data[kFieldReason] = String("frame_too_large");
		frame.frame_error_data["limit_bytes"] = (int64_t)rpc::kMaxFrameBytes;
		return frame;
	}

	// 空帧：不是合法 JSON，按 parse_error 回。单独判是因为
	// JSON::parse("") 的错误消息在不同版本里措辞不一致，不值得依赖。
	if (p_text.strip_edges().is_empty()) {
		frame.frame_failed = true;
		frame.frame_error = rpc::ErrorCode::ParseError;
		frame.frame_error_data = Dictionary();
		frame.frame_error_data[kFieldReason] = String("empty_frame");
		return frame;
	}

	Ref<JSON> json;
	json.instantiate();
	if (json.is_null()) {
		// 理论上不会发生；真的发生了说明引擎坏了，不能假装解析成功。
		frame.frame_failed = true;
		frame.frame_error = rpc::ErrorCode::InternalError;
		frame.frame_error_data = Dictionary();
		frame.frame_error_data[kFieldReason] = String("json_alloc_failed");
		return frame;
	}

	if (json->parse(p_text) != OK) {
		frame.frame_failed = true;
		frame.frame_error = rpc::ErrorCode::ParseError;
		frame.frame_error_data = Dictionary();
		// 行号和原始错误消息一起带上：客户端拿它能直接定位自己发的那条帧，
		// 只给 "parse error" 等于让人去猜。
		frame.frame_error_data["line"] = json->get_error_line();
		frame.frame_error_data[kFieldMessage] = json->get_error_message();
		return frame;
	}

	// 数字归一化必须在分类之前：has_id/id/params 都从这棵树上读。
	const Variant v = _normalize_json_numbers(json->get_data());

	if (v.get_type() == Variant::ARRAY) {
		frame.batch = true;
		const Array arr = v;
		frame.count = arr.size();

		// 空批量是 spec 明确禁止的（JSON-RPC 2.0 §6）。
		if (frame.count == 0) {
			frame.frame_failed = true;
			frame.frame_error = rpc::ErrorCode::InvalidRequest;
			frame.frame_error_data = Dictionary();
			frame.frame_error_data[kFieldReason] = String("empty_batch");
			return frame;
		}

		// 超上限：整帧拒，而不是"执行前 64 条"。理由——批量是一个 undo 事务
		// （docs/05-protocol.md:217），执行一半再报错会留下"撤不撤"两难。
		if (frame.count > kMaxBatchSize) {
			frame.frame_failed = true;
			frame.frame_error = rpc::ErrorCode::QuotaExceeded;
			frame.frame_error_data = Dictionary();
			frame.frame_error_data[kFieldReason] = String("batch_too_large");
			frame.frame_error_data["limit"] = kMaxBatchSize;
			frame.frame_error_data["count"] = frame.count;
			return frame;
		}

		frame.messages.resize(frame.count);
		for (int i = 0; i < frame.count; i++) {
			frame.messages.write[i] = decode_message(arr[i]);
		}
		return frame;
	}

	if (v.get_type() == Variant::DICTIONARY) {
		frame.count = 1;
		frame.messages.resize(1);
		frame.messages.write[0] = decode_message(v);
		return frame;
	}

	// 顶层是标量（"" / 42 / true）：不是单条消息也不是批量。
	frame.frame_failed = true;
	frame.frame_error = rpc::ErrorCode::InvalidRequest;
	frame.frame_error_data = Dictionary();
	frame.frame_error_data[kFieldReason] = String("not_object_or_array");
	return frame;
}

Dictionary encode_result(const Variant &p_id, const Dictionary &p_result) {
	Dictionary out;
	out[kFieldJsonRpc] = String::utf8(rpc::kWireVersion);
	out[kFieldId] = p_id;
	out[kFieldResult] = p_result;
	return out;
}

Dictionary encode_error(const Variant &p_id, rpc::ErrorCode p_code,
		const Dictionary &p_data, const String &p_detail) {
	// data 一律存在（docs/05-protocol.md:131）。生成物给了 hint 就补进去，
	// 调用方已经写了 hint 就用调用方的——dispatch 比生成表更懂"这次错在哪"。
	Dictionary data = p_data;
	const String hint = String::utf8(rpc::error_hint(p_code));
	if (!hint.is_empty() && !data.has(kFieldHint)) {
		data[kFieldHint] = hint;
	}

	Dictionary err;
	err[kFieldCode] = rpc::wire_code(p_code);
	err[kFieldMessage] = error_message(p_code, p_detail);
	err[kFieldData] = data;

	Dictionary out;
	out[kFieldJsonRpc] = String::utf8(rpc::kWireVersion);
	out[kFieldId] = p_id;
	out[kFieldError] = err;
	return out;
}

Dictionary encode_notification(const String &p_method, const Dictionary &p_params) {
	Dictionary out;
	out[kFieldJsonRpc] = String::utf8(rpc::kWireVersion);
	out[kFieldMethod] = p_method;
	out[kFieldParams] = p_params;
	return out;
}

} // namespace io
} // namespace agenthost