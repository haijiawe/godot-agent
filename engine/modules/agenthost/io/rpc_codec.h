// rpc_codec.h — JSON-RPC 2.0 的纯逻辑层：文本 → 消息，消息 → 响应字典。
//
// 为什么把它从 ws_server 里拆出来：
//   1. 这一层**不碰任何 socket / 引擎对象**，只有 String/Dictionary/Array，
//      所以可以单独编译、单独喂人造输入测（见 io/README.md 的"怎么验"）。
//   2. 传输层（ws_server）只关心"连接活着没有、预算够不够"，
//      协议层（本文件）只关心"这条消息合法不合法、错误怎么回"。
//      两者混在一个 .cpp 里，第一次改协议就会顺手改坏连接状态机。
//
// 取舍（有意识做的，不是忘了）：
//   - 解析用引擎自带的 JSON（core/io/json.h 的 JSON::parse）。它内部走 char32_t，
//     大文档有额外开销；M1 的帧都在 KB 级，够用。M4 若实测 JSON 解析进不了预算，
//     再换自带解析器，接口不变（本文件对外只有 decode_frame / encode_*）。
//   - 不做"流式解析"：WebSocket 已经是整帧投递，帧边界就是消息边界。
//
// 本文件**不认识**任何工具名、能力位、场景对象。它只认识 JSON-RPC 的形状。

#pragma once

#include "core/io/json.h"
#include "core/string/ustring.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"
#include "core/variant/variant.h"
#include "protocol/errors.h"

namespace agenthost {
namespace io {

// 一条消息的分类。Invalid = 结构上就不是合法 JSON-RPC，应当立刻回 invalid_request。
enum class MsgKind {
	Request, // 有 id：必须回一条响应
	Notification, // 无 id：永不回包
	Invalid, // 结构非法：回一条 id=null 的错误
};

struct ParsedMessage {
	MsgKind kind = MsgKind::Invalid;

	// 原始 Dictionary，原样交给 RpcHandler::on_message()。
	// 保留原始对象而不是把字段重新拼一遍：客户端多带的字段由 dispatch 决定忽略还是用，
	// io 层不做"我认为你不需要这个字段"的裁剪。
	Dictionary raw;

	Variant id; // 仅 Request 有意义
	bool has_id = false;
	String method;
	Dictionary params;

	// kind == Invalid 时的原因
	rpc::ErrorCode error = rpc::ErrorCode::InvalidRequest;
	Dictionary error_data;
};

// 一帧的解析结果。
struct ParsedFrame {
	bool batch = false; // 顶层是数组
	int count = 0; // 顶层消息数（数组长度，或单条消息的 1）

	// 整帧级失败：此时 messages 为空，只需回一条 frame_error（id = null）。
	bool frame_failed = false;
	rpc::ErrorCode frame_error = rpc::ErrorCode::InvalidRequest;
	Dictionary frame_error_data;

	// batch == false 时大小恒为 1。
	Vector<ParsedMessage> messages;
};

// 批量上限。取值同 specs/capabilities.toml 的 [quotas] max_batch_size。
//
// 注意（留给 lead 的发现）：这个数字**目前没有**出现在 protocol/errors.gen.h 里——
// gen-protocol.py 只导出了 [connection] 与 [frames] 的标量，没导出 [quotas]。
// 于是"64"在 C++ 侧必须手抄一份，两处会漂。建议 M2 让生成器把 quotas 也导成
// kMaxBatchSize 之类常量，本文件改成引用它；在那之前这里是唯一的 C++ 侧来源。
inline constexpr int kMaxBatchSize = 64;

// 顶层的挂载键名常量（只是为了让拼写错误在编译期暴露，故用 constexpr 而不是字面量散落）。
inline constexpr const char *kFieldJsonRpc = "jsonrpc";
inline constexpr const char *kFieldId = "id";
inline constexpr const char *kFieldMethod = "method";
inline constexpr const char *kFieldParams = "params";
inline constexpr const char *kFieldResult = "result";
inline constexpr const char *kFieldError = "error";
inline constexpr const char *kFieldCode = "code";
inline constexpr const char *kFieldMessage = "message";
inline constexpr const char *kFieldData = "data";
inline constexpr const char *kFieldHint = "hint";
inline constexpr const char *kFieldReason = "reason";

// ---------------------------------------------------------------------------
// 解析
// ---------------------------------------------------------------------------

// 把一条 WebSocket 文本帧解析成消息列表。
// 永不崩溃、永不对输入做假设：任何坏输入都会变成 frame_failed / MsgKind::Invalid。
ParsedFrame decode_frame(const String &p_text);

// 单条消息的分类与字段提取。decode_frame 内部用，也单独暴露给自测用。
ParsedMessage decode_message(const Variant &p_value);

// ---------------------------------------------------------------------------
// 编码
// ---------------------------------------------------------------------------

// 成功响应：{"jsonrpc":"2.0","id":<id>,"result":<result>}
Dictionary encode_result(const Variant &p_id, const Dictionary &p_result);

// 错误响应：{"jsonrpc":"2.0","id":<id 或 null>,"error":{code,message,data}}
//
// p_detail 拼在 message 后面（docs/05-protocol.md:138 的形状 "invalid_params: node.set"），
// 用来告诉人"是哪个工具/哪个字段"，机器要判断的东西放 p_data。
// data **一定存在**（哪怕空对象），因为 docs/05-protocol.md:131 要求"错误对象必须带 data"。
Dictionary encode_error(const Variant &p_id, rpc::ErrorCode p_code,
		const Dictionary &p_data = Dictionary(), const String &p_detail = String());

// 服务端 → 客户端的通知（事件、进度）。params 为空时也照样带一个空对象，
// 免得客户端每条都要判 has("params")。
Dictionary encode_notification(const String &p_method, const Dictionary &p_params);

// 拼错误对象的 message 字段（含 p_detail 后缀）。供 dispatch 复用，避免它自己拼。
String error_message(rpc::ErrorCode p_code, const String &p_detail = String());

} // namespace io
} // namespace agenthost