// ws_server.h — agenthost 模块的传输层：TCP 监听 + WebSocket 握手 + 帧泵。
//
// 职责边界（与 protocol/rpc_seam.h 的分工一致）：
//   io/     ：字节 → Dictionary（rpc_codec），连接状态、超时、配额、预算
//   dispatch/：Dictionary → 处理 → Dictionary，不认识 socket
//
// **线程模型（硬约束）**：本类的一切方法都必须在主线程调用。
//   TCPServer 与 WebSocketPeer 都不是线程安全的，跨线程调它们等于随机破坏内存。
//   当前是 M1 的"主线程退化版"：每帧在主线程里花一点点时间泵一次；
//   目标态（M4，见 docs/04-architecture.md）把 socket I/O 挪到 IO 线程，
//   由 MessageQueue::push_callablep 把"已解析的消息"编组回主线程。
//   正因为要能这么演进，本类的对外接口（listen/stop/poll/send_text/close_peer）
//   全部是"喂时间片、要结果"的形状，没有一处回调里再调 socket —— M4 换线程时
//   只需要把 poll() 的调用点搬到 IO 线程，接口一行不用改。
//
// PIMPL 的理由：Peer 里含 Ref<WebSocketPeer>，而 WebSocketPeer 只在 websocket 模块
// 启用时才存在。把 Peer 藏在 .cpp 里，本头文件就不依赖 websocket 模块——
// 于是 websocket 被关掉时，include 本文件的 TU 仍然编得过（实现在 .cpp 里降级）。

#pragma once

#include "core/io/tcp_server.h"
#include "core/templates/local_vector.h"
#include "core/variant/dictionary.h"
#include "protocol/rpc_seam.h"

namespace agenthost {

namespace io {
struct ParsedFrame;
struct ParsedMessage;
} // namespace io

class WSServer : public RpcSink {
public:
	WSServer();
	virtual ~WSServer() override;

	// 开始监听。p_bind_address 默认 "*"（所有网卡）；
	// 只想给本机 agent 用就传 "127.0.0.1"——默认值故意与 TCPServer 一致，
	// 收敛到本机是 docs/07-safety-undo.md 的策略，不该由传输层替用户决定。
	// 返回值：OK / ERR_ALREADY_IN_USE（端口被占）/ ERR_UNAVAILABLE（websocket 模块没编进来）。
	Error listen(uint16_t p_port, const String &p_bind_address = "*");

	// 立刻断开所有连接并停止监听。幂等。
	// 会为每个连接回调一次 RpcHandler::on_peer_gone()（dispatch 靠它释放句柄租约），
	// 但**不会**等待 WebSocket 关闭帧发完——优雅关闭是 M6 的事，M1 要的是"退出时不留半开连接"。
	void stop();

	bool is_listening() const;
	int get_local_port() const;

	// handler 的生命周期由调用者管（通常是 AgentHost）。传 nullptr 解除绑定。
	// 必须在 handler 析构之前调 stop() 或 set_handler(nullptr)。
	void set_handler(RpcHandler *p_handler);
	RpcHandler *get_handler() const;

	// 每帧调一次。p_budget_us 是本帧允许消耗的微秒数（docs/08-performance.md 的
	// main_thread_budget_us_per_frame，默认 4000）。**绝不会超预算很多**：
	// 最坏情况是"一个单位的工作就已经超了"，所以超额量上界是单个 peer 一次泵的成本。
	// 返回本帧实际消耗的微秒数，供直方图统计。
	uint64_t poll(uint64_t p_budget_us);

	// RpcSink 实现（dispatch 通过这些方法把响应/事件送出去）。
	void send_text(int p_peer_id, const String &p_json) override;
	void close_peer(int p_peer_id, int p_code, const String &p_reason) override;
	int peer_count() const override;

	// 给 AgentHost::get_stats() 与 metrics/ 用。
	// 键：listening / port / peers / peers_total / frames_in / frames_out /
	//     bytes_in / bytes_out / parse_errors / dropped_binary / rejected_capacity /
	//     handshake_timeouts / pre_handshake_violations / idle_timeouts / last_poll_us / last_close_reason
	Dictionary get_stats() const;

private:
	struct Peer;

	Peer *find_peer(int p_peer_id) const;
	int find_index(int p_peer_id) const;

	// 收一个连接。超过 max_peers 时不拒绝 TCP，而是收下、标记 draining、
	// 握手完再 close(1008)：这样客户端能看到明确的关闭码，而不是"连上了又莫名断开"。
	void accept_one(uint64_t p_now_ms);

	// 泵一个连接：poll socket、读包、跑定时器。
	void pump_peer(Peer *p_peer, uint64_t p_now_ms);

	// 处理一条文本帧（可能是单条消息，也可能是批量）。
	void handle_text(Peer *p_peer, const String &p_text);

	// 处理一条已解析的消息，返回要发回的响应（空 Dictionary = 不回包）。
	Dictionary process_message(Peer *p_peer, const io::ParsedMessage &p_msg);

	// 响应排出去之后再执行「先回包后断开」。必须在 send 之后调用：
	// close() 会把 ready_state 变成 CLOSING，而 send_json() 只写 OPEN 连接。
	void flush_pending_close(Peer *p_peer);

	// 底层的"发一串已经序列化好的 JSON 文本"，含慢客户端保护。成功返回 true。
	bool send_json(Peer *p_peer, const String &p_json);

	// 序列化任意 Variant（Dictionary 响应 / Array 批量响应 / 通知）后发出去。
	bool send_variant(Peer *p_peer, const Variant &p_value);

	// 标记删除并回调 on_peer_gone。真正 delete 在 poll 末尾统一做，
	// 避免遍历过程中删元素。
	void retire_peer(Peer *p_peer);

	Ref<TCPServer> tcp;
	RpcHandler *handler = nullptr;

	// peers 用裸指针 + 显式 memnew/memdelete：Peer 含 Ref<>，不是 Object，
	// 用指针容器最直接，也避免 vector 扩容时 Ref 的拷贝。
	LocalVector<Peer *> peers;
	int next_peer_id = 1;
	int cursor = 0; // 轮转起点：预算不够时下帧从上次停下的 peer 继续，防饿死

	// 统计（只在主线程写，所以不需要原子；直方图由 metrics/ 负责）
	uint64_t stat_peers_total = 0;
	uint64_t stat_frames_in = 0;
	uint64_t stat_frames_out = 0;
	uint64_t stat_bytes_in = 0;
	uint64_t stat_bytes_out = 0;
	uint64_t stat_parse_errors = 0;
	uint64_t stat_dropped_binary = 0;
	uint64_t stat_rejected_capacity = 0;
	uint64_t stat_handshake_timeouts = 0;
	uint64_t stat_pre_handshake_violations = 0;
	uint64_t stat_idle_timeouts = 0;
	uint64_t stat_last_poll_us = 0;
	// poll() 被调用的次数。用来算"引擎每秒给我们多少帧"：
	// frames_in 有数而 polls 很小，说明客户端没问题，是我们被主循环饿死了。
	uint64_t stat_polls = 0;
	String stat_last_close_reason;
};

} // namespace agenthost