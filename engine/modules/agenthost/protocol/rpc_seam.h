/**************************************************************************/
/*  rpc_seam.h                                                            */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GodotAgent                                 */
/*                        https://godotengine.org                         */
/**************************************************************************/

#pragma once

#include "core/templates/vector.h"
#include "core/variant/dictionary.h"

#include <cstdint>

namespace agenthost {

// 本文件是 io/ 与 dispatch/ 之间唯一的耦合点。
//
// 存在的意义：让"传输"和"分发"可以分别实现、分别编译、分别测试。
//   - io/     只负责「字节 → Dictionary」和「Dictionary → 字节」，不认识任何工具名；
//   - dispatch / 只负责「Dictionary → 处理 → Dictionary」，不认识 socket、帧、连接。
//
// 两侧都只依赖本头文件，谁都不 include 对方。这样任何一侧重写都不会拖动另一侧。

// 一个连接的出站口，由 io/ 实现，交给 dispatch / 使用。
class RpcSink {
public:
	virtual ~RpcSink() = default;

	// 把一条已经序列化好的 JSON 文本发给某个连接。p_peer_id 由 io/ 分配且稳定。
	virtual void send_text(int p_peer_id, const String &p_json) = 0;

	// 把一块大载荷按 docs/05 §8 的二进制帧发出去：17 字节头 + 64 KiB 分片。
	// p_stream_id 由 dispatch 分配并写进 JSON 的 __bin__ 字段；客户端按它聚合。
	// 默认空实现，兼容只关心文本的 RpcSink（模板构建、单测）。
	virtual void send_binary(int p_peer_id, uint64_t p_stream_id, const Vector<uint8_t> &p_data) {
		(void)p_peer_id;
		(void)p_stream_id;
		(void)p_data;
	}

	// 主动断开某个连接。p_code 是 WebSocket 关闭码（1000 正常，1008 策略违规）。
	virtual void close_peer(int p_peer_id, int p_code, const String &p_reason) = 0;

	// 当前活着的连接数，用于 dispatcher 自己决定要不要拒新请求（specs/capabilities.toml 的 max_pending）。
	virtual int peer_count() const = 0;
};

// 入站口，由 dispatch / 实现，交给 io/ 调用。
class RpcHandler {
public:
	virtual ~RpcHandler() = default;

	// 处理一条**已经解析好**的 JSON-RPC 消息。
	//
	// 返回值约定：
	//   - 返回**空** Dictionary（isEmpty()）→ 这是通知（notification），不回包；
	//   - 返回非空 Dictionary → 这是完整的一条 JSON-RPC 响应，由 io/ 序列化后发回 p_peer_id。
	//
	// 实现者不需要关心 jsonrpc 字段的转发顺序，io/ 只做序列化，不改语义。
	virtual Dictionary on_message(int p_peer_id, const Dictionary &p_msg) = 0;

	// 连接断开。实现者必须在这里释放该连接持有的全部句柄租约，
	// 否则 specs/capabilities.toml 的 leases 配额会被慢慢吃掉。
	virtual void on_peer_gone(int p_peer_id) = 0;

	// 每帧调用一次，处理上一帧攒下的请求。p_budget_us 是本帧允许消耗的微秒数
	// （见 docs/08-performance.md 的 main_thread_budget_us_per_frame）。
	// 返回本帧**实际**消耗的微秒数，供直方图统计；超预算的请求必须顺延到下一帧。
	virtual uint64_t on_frame(uint64_t p_budget_us) = 0;

	// 该连接是否已经完成协议层握手（agent.hello 返回过 result）。
	//
	// 为什么握手状态归 dispatch 而不是 io：握手成不成的判据是 agent.hello 的
	// **业务结果**（版本是否兼容、能力位是否协商上），那是 dispatch 的判断。
	// io 只据此做门禁（未握手只放行 agent.hello）。
	//
	// 为什么不能靠 on_message 的返回值判断：sink 接上之后，dispatch 走快路径
	// 自己经 sink 回包并返回空 Dictionary（"io 不必回包"），io 从返回值里
	// 看不到 result。早期 io 用 response.has("result") 判握手，于是永远判不成功，
	// 每条连接都在 5s 后被 1008 踢掉（实测 bug）。
	virtual bool peer_handshaked(int p_peer_id) const = 0;
};

} // namespace agenthost