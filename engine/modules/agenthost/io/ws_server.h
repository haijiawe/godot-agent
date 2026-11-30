// ws_server.h — agenthost 模块的传输层：TCP 监听 + WebSocket 握手 + 帧泵。
//
// 职责边界（与 protocol/rpc_seam.h 的分工一致）：
//   io/     ：字节 → Dictionary（rpc_codec），连接状态、超时、配额、预算
//   dispatch/：Dictionary → 处理 → Dictionary，不认识 socket
//
// **线程模型（硬约束）**：本类有两种运行模式，由构造函数参数一次性决定，
// 运行中不可切换（A/B 对比靠两次启动，不靠热切换——热切换会让"哪一侧拥有
// socket"这件事在运行期变化，是竞态的最大来源）。
//
//   1. 主线程模式（默认，M1–M3 的行为）：
//      一切都在主线程。每帧由 SceneTree 的 process_frame 驱动 poll()，
//      里面 accept + 轮询每个 peer + 解帧 + 分发 + 写回，全部同步完成。
//      这条路径的代码是"已验证过"的，M4 的重构对它只做字段搬迁，不改语义。
//
//   2. IO 线程模式（--agent-io-thread 开启）：
//      本类自己起一个 Thread，**独占** TCPServer 与全部 WebSocketPeer：
//      收连接、poll、读帧、解帧（JSON→Dictionary）都在那个线程里；
//      解好的帧经 MessageQueue 投给主线程，主线程只跑 handler->on_message()；
//      响应不直接写 socket，而是进 outbox，由 IO 线程排空后写出。
//
// 为什么值得多一个线程：主线程模式下"读请求"和"写响应"都各要等一次主循环的
// 帧边界（headless 编辑器每帧还被 add_frame_delay 按 low_processor_mode_sleep_usec
// 睡 6900 µs，见 platform/windows/os_windows.cpp:2647），于是客户端测到的 RTT
// 里绝大部分是"等帧"，不是我们的代码。把 socket 挪走之后，只剩"执行工具"这一段
// 需要等帧，写响应不再多等一个帧边界。实测基线见 docs/08-performance.md §2.1。
//
// 独占所有权（这条错了不是慢，是随机内存破坏）：
//   上游 modules/websocket/ 从来不是线程安全的——全目录 grep Thread|Mutex 零命中，
//   WebSocketMultiplayerPeer 与 RemoteDebuggerPeerWebSocket 都在主线程轮询，
//   wslay 的每连接状态也没有锁。所以约定是：
//     "一个 WebSocketPeer 从 accept_stream() 起只由拥有该 Peer 的那个线程调用；
//      跨线程只传值类型（String/Dictionary/Variant 的引用计数是原子的）。"
//   违反不会有编译错误，只会在运行几十分钟后随机崩。所以 Peer 里记了
//   owner_thread，所有碰 socket 的方法入口都有 DEV_ASSERT（dev_build 才编）。
//
// PIMPL 的理由：Peer 里含 Ref<WebSocketPeer>，而 WebSocketPeer 只在 websocket 模块
// 启用时才存在。把 Peer 藏在 .cpp 里，本头文件就不依赖 websocket 模块——
// 于是 websocket 被关掉时，include 本文件的 TU 仍然编得过（实现在 .cpp 里降级）。

#pragma once

#include "core/io/tcp_server.h"
#include "core/object/ref_counted.h"
#include "core/os/mutex.h"
#include "core/os/thread.h"
#include "core/templates/hash_map.h"
#include "core/templates/local_vector.h"
#include "core/templates/vector.h"
#include "core/variant/dictionary.h"
#include "metrics/histogram.h"
#include "protocol/rpc_seam.h"

#include <atomic>
#include <functional>
#include <cstdint>

namespace agenthost {

namespace io {
struct ParsedFrame;
struct ParsedMessage;
} // namespace io

class WSServer : public RpcSink {
public:
	// p_io_thread：是否把 socket I/O 放到独立线程（--agent-io-thread）。
	// 构造时定，运行期不变；线程真正启动失败会降级回主线程模式并在 stats 里
	// 如实标 io_thread:false（不崩、也不假装成功）。
	explicit WSServer(bool p_io_thread = false);
	virtual ~WSServer() override;

	// 开始监听。p_bind_address 默认 "*"（所有网卡）；
	// 只想给本机 agent 用就传 "127.0.0.1"——默认值故意与 TCPServer 一致，
	// 收敛到本机是 docs/07-safety-undo.md 的策略，不该由传输层替用户决定。
	// 返回值：OK / ERR_ALREADY_IN_USE（端口被占）/ ERR_UNAVAILABLE（websocket 模块没编进来）。
	// IO 线程模式下，本方法顺带把 IO 线程起起来（监听成功之后才起：
	// 端口没绑上就没必要有个线程空转）。
	Error listen(uint16_t p_port, const String &p_bind_address = "*");

	// 立刻断开所有连接并停止监听。幂等。
	// 会为每个连接回调一次 RpcHandler::on_peer_gone()（dispatch 靠它释放句柄租约），
	// 但**不会**等待 WebSocket 关闭帧发完——优雅关闭是 M6 的事，M1 要的是"退出时不留半开连接"。
	// IO 线程模式下内部按"请求停 → 等线程真退出 → 再由主线程释放 peer"的顺序做，
	// 顺序反了会崩在退出时（见 docs/04-architecture.md 的关闭顺序）。
	void stop();

	// 只请求 IO 线程退出，不等它。给需要"先广播、后收尸"的调用方用。
	void request_stop();
	// 等 IO 线程真退出（内部 wait_to_finish + delete Thread）。幂等。
	// **必须在主线程调用**，且调用前应先 request_stop()。
	void wait_for_stop();

	bool is_listening() const;
	int get_local_port() const;

	// IO 线程是否真的在跑（= 请求开启 且 线程创建成功）。false 表示当前是主线程模式。
	bool is_io_thread_running() const;

	// handler 的生命周期由调用者管（通常是 AgentHost）。传 nullptr 解除绑定。
	// 必须在 handler 析构之前调 stop() 或 set_handler(nullptr)。
	void set_handler(RpcHandler *p_handler);
	RpcHandler *get_handler() const;

	// 线程无关方法的旁路（见 dispatch/README.md 的「快路径」一节）。
	// 返回 true = 本帧已被旁路处理（r_json_out 非空则还要回包），io 不再把它交给主线程。
	//
	// 为什么入口必须开在 io/ 而不是 dispatch/：帧是 io 解析的，也只有 io 知道
	// 自己此刻跑在哪个线程上。dispatch 只提供"这个方法能不能离线处理"的判断与实现。
	//
	// 只有 IO 线程模式会调它，主线程模式下恒不被调用（所以不必额外加开关）。
	using OffThreadHandler = std::function<bool(int p_peer_id, const Dictionary &p_msg, String &r_json_out)>;
	void set_off_thread_handler(OffThreadHandler p_handler);
	bool has_off_thread_handler() const;

	// 每帧调一次。p_budget_us 是本帧允许消耗的微秒数（docs/08-performance.md 的
	// main_thread_budget_us_per_frame，默认 4000）。**绝不会超预算很多**：
	// 最坏情况是"一个单位的工作就已经超了"，所以超额量上界是单个 peer 一次泵的成本。
	// 返回本帧实际消耗的微秒数，供直方图统计。
	//
	// IO 线程模式下这一帧只做两件事：回收 IO 线程交回来的死连接（回调
	// on_peer_gone）、把剩余预算交给 dispatch。不碰 socket、不解帧。
	uint64_t poll(uint64_t p_budget_us);

	// RpcSink 实现（dispatch 通过这些方法把响应/事件送出去）。
	// 注意：**这两个方法在 IO 线程模式下只入队，不碰 socket**——它们由主线程
	// （dispatch 在 on_message 里走快路径）调用，而 socket 归 IO 线程。
	void send_text(int p_peer_id, const String &p_json) override;
	// 大载荷旁路：按 64 KiB 切片，每片一帧（首片 blob_start、中间 blob_chunk、
	// 末片后补一帧空 payload 的 blob_end）。多字节整数一律大端。
	void send_binary(int p_peer_id, uint64_t p_stream_id, const Vector<uint8_t> &p_data) override;
	void close_peer(int p_peer_id, int p_code, const String &p_reason) override;
	int peer_count() const override;

	// 给 AgentHost::get_stats() 与 metrics/ 用。
	// 键：listening / port / peers / peers_total / frames_in / frames_out /
	//     bytes_in / bytes_out / parse_errors / dropped_binary / binary_out / rejected_capacity /
	//     handshake_timeouts / pre_handshake_violations / idle_timeouts /
	//     last_poll_us / last_close_reason / polls /
	//     io_thread / inbox_depth / outbox_depth / frames_decoded /
	//     decode_us_p50 / decode_us_p99 / inbox_dropped / io_loops
	Dictionary get_stats() const;

private:
	// 单连接出站缓冲上限：超过就按 1008 关，宁可断开也不无界吃内存。
	static constexpr int kMaxOutboundBufferedBytes = 16 * 1024 * 1024;
	struct Peer;

	// 主线程侧的协议状态。与 Peer 分开的原因：
	//   Peer 含 Ref<WebSocketPeer>，归"拥有 socket 的那个线程"；
	//   而握手状态、请求计数、待关闭标记是**协议**层的，归主线程。
	// IO 线程模式下两者分属不同线程，共用同一个结构体会让"谁写谁读"变得
	// 无法靠类型看出来。主线程模式（无线程）下 Peer 内嵌一份 MainPeer，
	// 保证两种模式走的是同一份处理逻辑。
	struct MainPeer {
		int id = 0;
		bool handshaked = false; // agent.hello 已成功（协议层，不是 WS 层）
		// 「先回包再断开」：未握手就调别的方法时，必须让客户端收到 -32003。
		// 为什么不在 _process_message 里直接 close_peer()：close() 会让 ready_state
		// 变成 CLOSING，而发送只往 STATE_OPEN 的连接写——先关就回不了包。
		// 所以这里只记账，等响应真的排出去之后才执行关闭。
		bool close_after_reply = false;
		// 已请求关闭（等价于 Peer::draining 在协议层的视角）。批量处理时用它
		// 判定"后面的消息别再执行了"：已经决定断开的连接不该再获得额外能力。
		bool close_requested = false;
		int64_t requests = 0; // 交给 dispatch 处理过的消息数（决定要不要回调 on_peer_gone）
	};

	// 主线程 → IO 线程的出站消息。只含值类型，可以安全跨线程。
	struct OutMsg {
		enum Kind {
			Text, // 一条已经序列化好的 JSON 文本
			Binary, // 一整帧二进制旁路（17 字节头 + payload）
			Close, // 请求关闭某连接（关闭码要按顺序写出去，所以也走队列）
			Handshaked, // 协议层握手已完成（IO 线程据此改用空闲超时判定）
		};
		Kind kind = Text;
		int peer_id = 0;
		String json;
		Vector<uint8_t> bytes;
		int close_code = 0;
		String close_reason;
	};

	// IO 线程 → 主线程的"信箱"。存在的唯一理由是**生命周期**：
	// 帧投进 MessageQueue 之后，它可能在 WSServer 析构之后才被 flush 出来
	// （引擎退出路径上 flush 与模块反初始化没有强顺序）。如果回调里直接拿
	// WSServer*，那一刻就是 use-after-free——崩在退出时，最难复现也最难查。
	//
	// 所以让回调持有一份 InboxHub 的引用（RefCounted，活到最后一个回调跑完），
	// server 指针由**主线程单方面置空**（stop() 里），而回调也在主线程执行：
	// 两者同线程，不存在数据竞争，只存在先后——先 stop() 就什么都不做。
	struct InboxHub : public RefCounted {
		WSServer *server = nullptr;
	};
	Ref<InboxHub> inbox_hub;

	// 把一个已经解好的帧从 IO 线程搬到主线程。
	// 为什么不用 Callable::bind 传 Variant 参数：那样要把 ParsedFrame 重新编码成
	// Dictionary/Array（每个字段一次 Variant 分配 + 一次哈希插入），而它在 IO 线程
	// 已经是 C++ 结构体。直接持有结构体 = 零转换，也让"IO 线程只解帧、主线程只执行"
	// 这个分工在类型上就成立（主线程拿到的不是字节，是消息）。
	class InboundCallable;

	Peer *find_peer(int p_peer_id) const;
	int find_index(int p_peer_id) const;

	// 主线程侧 per-peer 状态的存取（IO 线程模式下只由主线程碰）。
	MainPeer &_main_peer(int p_peer_id);
	MainPeer *_find_main_peer(int p_peer_id);

	// 收一个连接。超过 max_peers 时不拒绝 TCP，而是收下、标记 draining、
	// 握手完再 close(1008)：这样客户端能看到明确的关闭码，而不是"连上了又莫名断开"。
	// **两种模式共用**：调用它的线程就是当时拥有 socket 的线程，
	// 所以它把 owner_thread 记成调用者，后续对这条连接的所有 socket 操作都必须是同一个线程。
	void accept_one(uint64_t p_now_ms);

	// 泵一个连接：poll socket、读包、跑定时器。**两种模式共用**（调用者必须拥有该 peer）。
	// 唯一的模式差异在"读到一帧之后去哪"：主线程模式在原地处理，
	// IO 线程模式解帧后投给主线程。差异只在这一个分支，其余逻辑完全一致——
	// 这是刻意的：超时/配额/关闭语义绝不能因为换模式而漂移。
	void pump_peer(Peer *p_peer, uint64_t p_now_ms);

	// 处理一条文本帧（可能是单条消息，也可能是批量）。（仅主线程模式入口）
	void handle_text(Peer *p_peer, const String &p_text);

	// 处理的公共路径：两种模式共用。只依赖 peer_id + 主线程侧状态，
	// 出站一律经 send_text()/close_peer()，所以它不知道 socket 在哪。
	void _handle_frame(int p_peer_id, MainPeer &r_main, const io::ParsedFrame &p_frame);

	// 处理一条已解析的消息，返回要发回的响应（空 Dictionary = 不回包）。
	Dictionary _process_message(int p_peer_id, MainPeer &r_main, const io::ParsedMessage &p_msg);

	// 响应排出去之后再执行「先回包后断开」。
	void _flush_pending_close(int p_peer_id, MainPeer &r_main);

	// 底层的"发一串已经序列化好的 JSON 文本"，含慢客户端保护。成功返回 true。
	// 只能在拥有该 peer 的线程上调用。
	bool _send_json_locked(Peer *p_peer, const String &p_json);
	// 发一整帧二进制（已含 17 字节头）。只能在拥有该 peer 的线程上调用。
	bool _send_binary_frame_locked(Peer *p_peer, const Vector<uint8_t> &p_frame);
	// 按 peer_id 发一帧；给不持有 Peer 定义的 TU（io/ws_binary.cpp）用。
	bool _send_binary_frame_by_id(int p_peer_id, const Vector<uint8_t> &p_frame);

	// 真正把 close 作用到 socket 上（只能在拥有该 peer 的线程上调用）。
	void _apply_close(Peer *p_peer, int p_code, const String &p_reason);

	// 释放一个 Peer。只能在主线程、且拥有它的线程已经不再碰它之后调用。
	void _release_peer(Peer *p_peer);

	// 标记删除；真正回收在下一轮统一做，避免遍历过程中删元素。
	void retire_peer(Peer *p_peer);

	// ---- IO 线程侧 ----
	static void _io_thread_entry(void *p_userdata);
	void _io_loop();
	// 解帧 + 投递给主线程。只在 IO 线程上调用。
	// 为什么解帧留在 IO 线程而不是交给主线程做：JSON 解析是纯 CPU 工作
	// （core/io/json.cpp 走 char32_t + Variant，大帧能吃掉几百微秒），
	// 它不碰任何 Object/Node，所以放这里能直接把主线程的尖峰压掉。
	void _io_decode_and_post(Peer *p_peer, const String &p_text, uint64_t p_recv_ms);
	bool _io_drain_outbox();
	void _io_sweep();
	void _io_publish_inbound(int p_peer_id, uint64_t p_recv_ms, const io::ParsedFrame &p_frame);

	// ---- 跨模式共用 ----
	// 由 InboundCallable 在主线程执行：把 IO 线程解好的帧送进公共处理路径。
	void _on_inbound_main(int p_peer_id, uint64_t p_recv_ms, const io::ParsedFrame &p_frame);
	// 记一条"最后关闭原因"。两种模式下写它的线程不同（主线程 / IO 线程），
	// 所以用锁保护；它只供 get_stats() 展示，不参与任何判断。
	void _set_close_reason(const String &p_reason);

	// ---- 主线程侧 ----
	// 取回 IO 线程交回来的两件事：死连接（要回调 on_peer_gone）与待释放的 Peer
	// （Ref<WebSocketPeer> 的析构必须回主线程做）。
	void _drain_side_queues();
	void _enqueue_out(const OutMsg &p_msg);

	Ref<TCPServer> tcp;
	RpcHandler *handler = nullptr;
	OffThreadHandler off_thread_handler; // 由 AgentHost 注入；只在 IO 线程里读

	// peers 用裸指针 + 显式 memnew/memdelete：Peer 含 Ref<>，不是 Object，
	// 用指针容器最直接，也避免 vector 扩容时 Ref 的拷贝。
	// **所有者**：主线程模式=主线程；IO 线程模式=IO 线程（stop() 收尾阶段除外）。
	LocalVector<Peer *> peers;
	int next_peer_id = 1;
	int cursor = 0; // 轮转起点：预算不够时下帧从上次停下的 peer 继续，防饿死

	// ---- 线程化相关 ----
	bool io_thread_requested = false; // 构造时定
	Thread *io_thread = nullptr; // 非空 = 线程创建成功
	std::atomic<bool> io_stop_requested{ false };
	std::atomic<bool> io_listening{ false }; // 主线程读 is_listening() 用，避免碰 IO 线程的 TCPServer
	std::atomic<int> io_peer_count{ 0 }; // 活连接数（peer_count() 在 IO 线程模式下读它）
	std::atomic<int64_t> io_inbox_posted{ 0 }; // 投给主线程的帧数
	std::atomic<int64_t> io_inbox_handled{ 0 }; // 主线程已执行的帧数
	std::atomic<int64_t> io_inbox_dropped{ 0 }; // 消息队列满了而丢掉的帧数
	std::atomic<int64_t> io_frames_decoded{ 0 };
	std::atomic<int64_t> io_loops{ 0 };
	Histogram io_decode_us; // 解帧耗时（直方图内部是原子的，可跨线程写）

	// outbox：主线程 → IO 线程。无界但计数（满了丢消息比内存涨更糟：
	// agent 会卡在等一个永不到来的响应上）
	mutable Mutex outbox_mutex;
	Vector<OutMsg> outbox;
	std::atomic<int64_t> io_outbox_depth{ 0 };

	// IO 线程 → 主线程的两条回收队列（共用一把锁：两者都是一次取空的小表）
	mutable Mutex side_mutex;
	LocalVector<int> gone_peers;
	LocalVector<Peer *> retired_peers;

	// 主线程侧 per-peer 协议状态（IO 线程模式下与 Peer 分离，见 MainPeer 的注释）
	HashMap<int, MainPeer> main_peers;

	// 统计。主线程模式：只在主线程写，不需要原子。
	// IO 线程模式：frames_in/bytes_in/dropped_binary 等由 IO 线程写、主线程读，
	// 所以统一用 atomic（读侧是 get_stats()，频率极低）。
	std::atomic<uint64_t> stat_peers_total{ 0 };
	std::atomic<uint64_t> stat_frames_in{ 0 };
	std::atomic<uint64_t> stat_frames_out{ 0 };
	std::atomic<uint64_t> stat_bytes_in{ 0 };
	std::atomic<uint64_t> stat_bytes_out{ 0 };
	std::atomic<uint64_t> stat_parse_errors{ 0 };
	std::atomic<uint64_t> stat_dropped_binary{ 0 };
	std::atomic<uint64_t> stat_binary_out{ 0 };
	std::atomic<uint64_t> stat_rejected_capacity{ 0 };
	std::atomic<uint64_t> stat_handshake_timeouts{ 0 };
	std::atomic<uint64_t> stat_pre_handshake_violations{ 0 };
	std::atomic<uint64_t> stat_idle_timeouts{ 0 };
	std::atomic<uint64_t> stat_last_poll_us{ 0 };
	// poll()（主线程模式）或 IO 循环（IO 线程模式）被跑过多少次。用来算
	// "引擎每秒给我们多少帧"：frames_in 有数而 polls 很小，说明我们没被调度。
	std::atomic<uint64_t> stat_polls{ 0 };
	Mutex stat_reason_mutex;
	String stat_last_close_reason;
};

} // namespace agenthost