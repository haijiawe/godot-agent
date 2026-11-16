// ws_server.cpp — TCP 监听 + WebSocket 握手 + 帧泵的实现。
//
// 设计说明见 ws_server.h。这里只重复四条最容易写错的约束：
//
//   1. **一个 WebSocketPeer 只能被一个线程碰**。上游 modules/websocket/ 里
//      grep Thread|Mutex 是零命中——它不是线程安全的，只是从来没人跨线程用它。
//      所以本文件用"独占所有权 + 断言"代替锁：Peer::owner_thread 记下 accept 它的
//      线程，所有碰 socket 的方法入口都有 DEV_ASSERT。违反了不会编译报错，
//      只会在跑几十分钟后随机崩（这类 bug 极难归因，所以断言比注释重要）。
//
//   2. **绝不阻塞**。所有 socket 操作都是非阻塞的（TCPServer 只做 take_connection，
//      没有 accept 阻塞；WebSocketPeer 只做 poll/get_packet，不等待）。
//      主线程模式下每帧有微秒预算，用完就停、下帧继续，游标 cursor 保证不会饿死
//      后面的连接；IO 线程模式下每次循环也有预算，剩下的时间睡 kIoIdleSleepUs。
//
//   3. **get_packet 返回的 buffer 在下一次 get_packet 之后失效**
//      （core/io/packet_peer.h:57）。所以拿到 buf 必须立刻拷成 String，
//      不能存指针——websocket_multiplayer_peer.cpp:385 的 memcpy 就是同一个原因。
//
//   4. **跨线程只传值类型**。String / Dictionary / Variant / ParsedFrame 的拷贝
//      都是安全的（引用计数本身是原子的），但任何 Node*/Object*/Ref<WebSocketPeer>
//      都不能出现在跨线程队列里。outbox 里的 OutMsg 全部是 String + int，
//      inbox 里的 InboundCallable 持有的是 ParsedFrame（纯 Dictionary/Vector/String）。
//
// 两种模式的差别只在这几处，读代码时先找 io_thread 判断：
//   - 谁 accept / poll / 读包 / 解帧 / 写回（主线程 vs IO 线程）
//   - 读到一帧之后：原地处理 vs 解帧投递
//   - close_peer / send_text：直接作用到 socket vs 进 outbox
//   - 死连接回收：poll 末尾直接 memdelete vs 交回主线程 memdelete

#include "ws_server.h"

#include "rpc_codec.h"

#include "protocol/errors.h"

#include "core/error/error_macros.h"
#include "core/io/json.h"
#include "core/object/message_queue.h"
#include "core/os/memory.h"
#include "core/os/os.h"
#include "core/os/thread.h"
#include "core/string/ustring.h"
#include "core/variant/callable.h"

#include "modules/modules_enabled.gen.h" // For websocket.

#ifdef MODULE_WEBSOCKET_ENABLED

#include "modules/websocket/websocket_peer.h"

#endif

namespace agenthost {

#ifdef MODULE_WEBSOCKET_ENABLED

namespace {

// 慢客户端保护：出站缓冲堆到这么多还没发出去，说明对面根本不读。
// 继续堆会把引擎的内存吃光（一条 2 MB 的截图 × 不断重试就能吃满），
// 所以直接断开，而不是无限缓存。16 MiB 是"能容忍一次大截图在途"的量级。
constexpr int kMaxOutboundBufferedBytes = 16 * 1024 * 1024;

// 每次 poll 最多收几个新连接。accept 队列被灌满时，一次 poll 不能把整帧预算吃掉：
// 收连接是便宜的，但每个新连接都要做一次 HTTP 握手解析，成本不是零。
constexpr int kMaxAcceptsPerPoll = 8;

// IO 线程每轮循环的时间上限。它不跟引擎的帧同步，所以这个值决定的是
// "一轮最多占用 CPU 多久"，而不是"一帧"。
// 2000 µs：比主线程的 4000 µs 预算小一半，留出余量给同机的其它线程；
// 超过这个值就先把剩下的活留给下一轮（peers 只有 ≤4 个，实际上很少触发）。
constexpr int kIoLoopBudgetUs = 2000;

// IO 线程空转时的睡眠粒度。为什么不睡更长：睡多久就等于响应迟到多久。
// 200 µs 的代价是空转占 CPU ≈ 0（OS::delay_usec 是真睡眠），
// 换来的是"响应写出不再等主线程的帧边界"——这正是开 IO 线程的全部意义
// （实测主线程一帧 7 ms 量级，见 docs/08-performance.md §2.1）。
constexpr int kIoIdleSleepUs = 200;

uint64_t now_msec() {
	return OS::get_singleton()->get_ticks_msec();
}

uint64_t now_usec() {
	return OS::get_singleton()->get_ticks_usec();
}

} // namespace

// 临时诊断开关。排查"帧到底有没有到"这类问题时，用 /DAGENTHOST_DEBUG_IO 编一次：
// 每收到一包、每次进入 _process_message 都打一行。
//
// 为什么要有这个开关而不是直接留 print_line：这些打印走 stdout，
// 每个连接每轮都可能触发，--headless 下会明显拖慢主循环，
// 而且会把真正的 WARN/ERROR 埋掉（排查时最常见的就是被自己的日志淹没）。
// 默认编译为空语句，零运行时开销，也零日志噪音。
#ifdef AGENTHOST_DEBUG_IO
#define AGENTHOST_DBG(...) print_line(vformat(__VA_ARGS__))
#else
#define AGENTHOST_DBG(...) ((void)0)
#endif

// ---------------------------------------------------------------------------
// Peer：一个连接的全部 socket 侧状态。只在 .cpp 里定义，头文件不需要知道 websocket 的存在。
//
// 字段归属（IO 线程模式下这一节是唯一的安全依据）：
//   ws / draining / retired / accepted_ms / last_rx_ms / close_code / close_reason
//       → **拥有该 socket 的线程**（主线程模式=主线程；IO 线程模式=IO 线程）
//   main.*
//       → 主线程模式：主线程（这就是它的全部状态）
//       → IO 线程模式：**只有 main.handshaked 被 IO 线程读写**（超时判定要用），
//         其余字段不用（主线程的权威副本在 WSServer::main_peers 里）。
//         这个"部分字段归另一侧"的安排不优雅，但比维护两套超时逻辑安全：
//         超时必须贴着 socket 生命周期，而权限判定必须贴着 dispatch。
// ---------------------------------------------------------------------------
struct WSServer::Peer {
	int id = 0;
	Ref<WebSocketPeer> ws;

	// 主线程侧的协议状态（主线程模式下用；IO 线程模式见上面的字段归属说明）
	MainPeer main;

	bool draining = false; // 已决定关闭：不再读输入，等 CLOSED
	bool retired = false; // 待回收（主线程模式在本帧 poll 末尾，IO 线程模式交给主线程）
	uint64_t accepted_ms = 0; // 连上（accept）时刻，握手超时从这时算起
	uint64_t last_rx_ms = 0; // 最后一次收到帧，空闲超时从这时算起

	int close_code = 0;
	String close_reason;

	// 独占所有权的记录。谁 accept 的，谁就是这个线程；此后碰 socket 一律断言。
	Thread::ID owner_thread = 0;
};

// ---------------------------------------------------------------------------
// InboundCallable：IO 线程把一帧交给主线程的载体。
//
// 为什么不用 Callable::bind 传参数：那要求把 ParsedFrame 编码成 Variant
// （每个字段一次 Variant 分配 + 一次字典插入），而这个帧在 IO 线程上
// 已经是 C++ 结构体。直接持有结构体 = 零转换，也让"IO 线程只解帧、
// 主线程只执行"这个分工在类型上就成立（主线程拿到的不是字节）。
//
// 为什么能塞进 MessageQueue：core/object/message_queue.cpp:114-117 对
// "get_object_id() 为空且 is_valid() 为真"的 Callable 会置 FLAG_NULL_IS_OK，
// flush 时允许执行（:258-267）。这正是为 CallableCustom 留的口子。
// ---------------------------------------------------------------------------
class WSServer::InboundCallable : public CallableCustom {
public:
	InboundCallable(const Ref<WSServer::InboxHub> &p_hub, int p_peer_id, uint64_t p_recv_ms, const io::ParsedFrame &p_frame) :
			hub(p_hub), peer_id(p_peer_id), recv_ms(p_recv_ms), frame(p_frame) {}

	uint32_t hash() const override {
		// 只需要"同一个对象哈希稳定"，不需要抗碰撞：MessageQueue 不做去重。
		const uint64_t base = hub.is_valid() ? (uint64_t)(uintptr_t)hub.ptr() : 0u;
		return (uint32_t)((base * 31u + (uint64_t)peer_id * 131u + recv_ms) & 0xFFFFFFFFu);
	}

	String get_as_text() const override {
		return vformat("<agenthost inbound peer=%d>", peer_id);
	}

	CompareEqualFunc get_compare_equal_func() const override {
		return nullptr;
	}

	CompareLessFunc get_compare_less_func() const override {
		return nullptr;
	}

	ObjectID get_object() const override {
		// 故意返回空 ObjectID：本 Callable 不属于任何 Object。
		// 空 + is_valid()=true 才会让 MessageQueue 走 FLAG_NULL_IS_OK 分支。
		return ObjectID();
	}

	// is_valid() 用基类默认实现（返回 true）。这里显式写出来是为了留下"为什么不能返回 false"：
	// 返回 false 会让 push_callablep 直接失败，帧被静默丢弃。
	bool is_valid() const override {
		return true;
	}

	void call(const Variant **p_arguments, int p_argcount, Variant &r_return_value, Callable::CallError &r_call_error) const override {
		(void)p_arguments;
		(void)p_argcount;
		(void)r_return_value;
		r_call_error.error = Callable::CallError::CALL_OK;
		// **这里已经是主线程**（MessageQueue 只在主循环 flush 时执行）。
		// hub 可能是个孤儿：WSServer 已经析构，stop() 把 server 置成了 nullptr。
		// 那种情况什么都不做——这一帧本来就是一条已死连接的遗物。
		if (!hub.is_valid()) {
			return;
		}
		WSServer *s = hub->server;
		if (s == nullptr) {
			return;
		}
		s->_on_inbound_main(peer_id, recv_ms, frame);
		s->io_inbox_handled.fetch_add(1, std::memory_order_relaxed);
	}

private:
	// 持有引用而不是裸指针：MessageQueue 里可能还排着帧，而 WSServer 已经没了。
	Ref<WSServer::InboxHub> hub;
	int peer_id = 0;
	uint64_t recv_ms = 0;
	io::ParsedFrame frame;
};

// ---------------------------------------------------------------------------
// 生命周期
// ---------------------------------------------------------------------------

WSServer::WSServer(bool p_io_thread) {
	io_thread_requested = p_io_thread;
}

WSServer::~WSServer() {
	// 析构也必须走 stop()：否则 peers 里的 Peer 泄漏，且 dispatch 收不到 on_peer_gone，
	// 句柄租约就永远不释放（specs/capabilities.toml 的 leases 配额会被慢慢吃掉）。
	// stop() 内部会先停 IO 线程再释放 Peer——顺序反了会崩在退出时。
	stop();
}

Error WSServer::listen(uint16_t p_port, const String &p_bind_address) {
	ERR_FAIL_COND_V_MSG(!Thread::is_main_thread(), ERR_UNAVAILABLE,
			"agenthost: WSServer::listen() must be called from the main thread.");

	if (tcp.is_null()) {
		tcp.instantiate();
	}
	ERR_FAIL_COND_V_MSG(tcp.is_null(), ERR_OUT_OF_MEMORY, "agenthost: cannot allocate TCPServer.");

	if (io_listening.load()) {
		return OK; // 幂等：重复 listen 同一个 server 不当错误
	}
	if (io_thread == nullptr && tcp->is_listening()) {
		return OK;
	}

	const Error err = tcp->listen(p_port, IPAddress(p_bind_address));
	if (err != OK) {
		ERR_PRINT(vformat("agenthost: cannot listen on %s:%d (error %d).", p_bind_address, (int)p_port, (int)err));
		return err;
	}
	io_listening.store(true);
	// 把信箱重新挂到本对象上（可能是 stop() 之后再 listen，此时 hub 还在，
	// 上一次 stop() 把 server 置成了 nullptr）。
	if (inbox_hub.is_null()) {
		inbox_hub.instantiate();
	}
	inbox_hub->server = this;

	// 监听成功之后才起线程：端口没绑上就没必要有个线程空转。
	if (io_thread_requested && io_thread == nullptr) {
		io_stop_requested.store(false);
		// 4.8 没有 Thread::create()：自己 memnew 一个 Thread 再 start()。
		// start() 返回线程 ID（UNASSIGNED_ID=0 表示没起来），
		// 成功后这个对象由我们在 wait_for_stop() 里 wait_to_finish() + memdelete。
		Thread *t = memnew(Thread);
		const Thread::ID tid = t->start(WSServer::_io_thread_entry, this);
		if (tid == Thread::UNASSIGNED_ID || !t->is_started()) {
			// 线程创建失败要**如实降级**，不能假装开成功：
			// 后面的 A/B 基准读到 io_thread:true 却拿到主线程模式的数字，
			// 会让人花一整天怀疑"IO 线程没有效果"。
			memdelete(t);
			WARN_PRINT("agenthost: cannot create the I/O thread; falling back to main-thread polling (stats.io_thread will report false).");
		} else {
			io_thread = t;
		}
	}
	return OK;
}

void WSServer::request_stop() {
	io_stop_requested.store(true);
}

void WSServer::wait_for_stop() {
	if (io_thread == nullptr) {
		return;
	}
	// wait_to_finish 会阻塞到 _io_loop() 真正返回。不等到这一步就删 Peer，
	// IO 线程会在下一次 poll() 里访问已释放的 Ref<WebSocketPeer>。
	io_thread->wait_to_finish();
	memdelete(io_thread);
	io_thread = nullptr;
}

void WSServer::stop() {
	// IO 线程模式下，先请求停、再等它真退出。顺序不能反：
	// 线程还在跑的时候由主线程关 socket / 删 Peer 就是典型的 use-after-free。
	const bool was_io = (io_thread != nullptr);

	if (tcp.is_valid()) {
		tcp->stop();
	}
	io_listening.store(false);

	if (was_io) {
		request_stop();
		wait_for_stop();
	}

	// 摘掉信箱：此刻 MessageQueue 里可能还排着已经投递进来的帧，
	// 它们会在本对象析构之后才被 flush。让回调看到 server == nullptr 直接返回，
	// 比让它们拿着裸指针进来更安全（那是退出期的 use-after-free）。
	if (inbox_hub.is_valid()) {
		inbox_hub->server = nullptr;
	}

	// 先处理 IO 线程交回来的死连接：它们的 Peer* 在队列里，且 on_peer_gone 还没回调。
	// 必须在释放存活连接之前做，否则主线程的协议状态（main_peers）会被后面的
	// main_peers.clear() 一起抹掉，requests 计数就查不到了。
	_drain_side_queues();

	// 全部立刻断。这里用 close(-1)：WSLPeer::close() 看到负数会把状态直接置 CLOSED
	// 并 disconnect TCP（wsl_peer.cpp:838-855），不等关闭帧——关机路径不该为了"礼貌"
	// 卡住主线程。优雅关闭是 M6 的事。
	// 注意：线程已经 join 过，所以此刻"主线程碰 socket"是合法的（所有权交回了）。
	for (uint32_t i = 0; i < peers.size(); i++) {
		Peer *p = peers[i];
		if (p == nullptr) {
			continue;
		}
		if (p->ws.is_valid()) {
			p->ws->close(-1, "server stopping");
		}
		// IO 线程模式下请求计数在主线程副本里；主线程模式就在 Peer 里。
		int64_t requests = p->main.requests;
		if (was_io) {
			MainPeer *mp = _find_main_peer(p->id);
			requests = (mp != nullptr) ? mp->requests : 0;
		}
		if (handler != nullptr && requests > 0) {
			handler->on_peer_gone(p->id);
		}
		memdelete(p);
	}
	peers.clear();
	cursor = 0;
	io_peer_count.store(0);
	main_peers.clear();

	// outbox 里还没写出去的响应直接丢：此时连接都已经断了，写也没人收。
	// 但要把计数归零，否则下一次启动的 stats 会带着上一次的残留。
	{
		MutexLock lock(outbox_mutex);
		outbox.clear();
	}
	io_outbox_depth.store(0);
}

bool WSServer::is_listening() const {
	if (io_thread != nullptr) {
		// IO 线程模式下不能问 tcp：IO 线程正在 take_connection()，
		// 主线程读它的 listening 标志是数据竞争（形式上）。自己维护一份原子量。
		return io_listening.load();
	}
	if (io_listening.load()) {
		return true;
	}
	return tcp.is_valid() && tcp->is_listening();
}

int WSServer::get_local_port() const {
	return tcp.is_valid() ? tcp->get_local_port() : 0;
}

bool WSServer::is_io_thread_running() const {
	return io_thread != nullptr;
}

void WSServer::set_handler(RpcHandler *p_handler) {
	handler = p_handler;
}

RpcHandler *WSServer::get_handler() const {
	return handler;
}

// ---------------------------------------------------------------------------
// 每帧泵（主线程模式）/ 每帧取回（IO 线程模式）
// ---------------------------------------------------------------------------

uint64_t WSServer::poll(uint64_t p_budget_us) {
	// 非主线程直接不干活。这里不 ERR_PRINT：万一真有人从别的线程调，
	// 每帧刷一条错误会把日志淹掉，而"什么都不做"本身就是安全的降级。
	if (!Thread::is_main_thread()) {
		return 0;
	}

	// ---- IO 线程模式：主线程这一帧只做两件不碰 socket 的事 ----
	if (io_thread != nullptr) {
		const uint64_t t_start = now_usec();
		_drain_side_queues();
		if (handler != nullptr) {
			const uint64_t elapsed = now_usec() - t_start;
			const uint64_t remaining = (elapsed >= p_budget_us) ? 0 : (p_budget_us - elapsed);
			(void)handler->on_frame(remaining);
		}
		stat_last_poll_us.store(now_usec() - t_start, std::memory_order_relaxed);
		stat_polls.fetch_add(1, std::memory_order_relaxed);
		return stat_last_poll_us.load(std::memory_order_relaxed);
	}

	if (tcp.is_null() || !tcp->is_listening()) {
		return 0;
	}

	const uint64_t t_start = now_usec();
	const uint64_t now = now_msec();

	// ---- 1) 收新连接 ----
	int accepted = 0;
	while (accepted < kMaxAcceptsPerPoll && tcp->is_connection_available()) {
		accept_one(now);
		accepted++;
		if (now_usec() - t_start >= p_budget_us) {
			break;
		}
	}

	// ---- 2) 泵连接 ----
	// 从 cursor 开始轮转。预算用完就停，下帧从停下的地方继续——
	// 这样"某个客户端狂刷请求"不会让排在后面的客户端一直轮不到。
	const int n = (int)peers.size();
	int last_idx = -1;
	for (int i = 0; i < n; i++) {
		const int idx = n > 0 ? (cursor + i) % n : 0;
		last_idx = idx;
		Peer *p = peers[idx];
		if (p == nullptr || p->retired) {
			continue;
		}
		pump_peer(p, now);
		if (now_usec() - t_start >= p_budget_us) {
			break;
		}
	}
	if (n > 0 && last_idx >= 0) {
		cursor = (last_idx + 1) % n;
	} else {
		cursor = 0;
	}

	// ---- 3) 回收 ----
	// 必须在遍历之后统一做：边遍历边删会让 cursor 与下标错位，
	// 而且 pump_peer 里可能正在用这个 Peer*。
	uint32_t write = 0;
	const uint32_t total = peers.size();
	for (uint32_t read = 0; read < total; read++) {
		Peer *p = peers[read];
		bool dead = (p == nullptr) || p->retired;
		if (!dead && p->ws.is_valid() && p->ws->get_ready_state() == WebSocketPeer::STATE_CLOSED) {
			dead = true;
		}
		if (dead) {
			if (p != nullptr) {
				if (p->close_code >= 1008) {
					// 1008 策略违规 / 1009 帧过大 / 1011 内部错误：这些是"异常断开"，
					// 值得留一条 WARN；1000/1001 是正常收尾，不刷日志。
					WARN_PRINT(vformat("agenthost: peer %d closed: %d %s", p->id, p->close_code, p->close_reason));
				}
				// 只有真正跑过 dispatch 的 peer 才回调：从没发过消息的连接，
				// dispatch 那边本来就没有它的任何状态，回调反而要求它"容忍未知 id"。
				if (handler != nullptr && p->main.requests > 0) {
					handler->on_peer_gone(p->id);
				}
				memdelete(p);
			}
			continue;
		}
		peers[write++] = p;
	}
	peers.resize(write);
	if (peers.is_empty()) {
		cursor = 0;
	} else if (cursor >= (int)peers.size()) {
		cursor = 0;
	}

	// ---- 4) 把剩下的预算交给 dispatch ----
	// M1 的 dispatch 是同步的（on_message 直接算完），这里基本是空转；
	// M4 的异步模型下，这一句才是"接着干上一帧没干完的活"的入口。
	if (handler != nullptr) {
		const uint64_t elapsed = now_usec() - t_start;
		const uint64_t remaining = (elapsed >= p_budget_us) ? 0 : (p_budget_us - elapsed);
		// 返回值只用于统计：dispatch 已经拿到 remaining 并自己守约，
		// 这里再算一遍等于把同一个决定做两次。
		(void)handler->on_frame(remaining);
	}

	stat_last_poll_us.store(now_usec() - t_start, std::memory_order_relaxed);
	stat_polls.fetch_add(1, std::memory_order_relaxed);
	return stat_last_poll_us.load(std::memory_order_relaxed);
}

// ---------------------------------------------------------------------------
// IO 线程
// ---------------------------------------------------------------------------

void WSServer::_io_thread_entry(void *p_userdata) {
	// set_name 在 4.8 是 static 的（给**调用者线程**命名），所以只能在被创建的线程里调，
	// 不能在 listen() 里对 Thread 对象调。调试器里能看到名字，排查线程问题时很省事。
	Thread::set_name("agenthost-io");
	WSServer *self = static_cast<WSServer *>(p_userdata);
	if (self == nullptr) {
		return;
	}
	self->_io_loop();
}

void WSServer::_io_loop() {
	while (!io_stop_requested.load(std::memory_order_acquire)) {
		const uint64_t t_start = now_usec();
		const uint64_t now = now_msec();
		bool worked = false;

		// ---- 1) 收新连接 ----
		if (tcp.is_valid()) {
			int accepted = 0;
			while (accepted < kMaxAcceptsPerPoll && tcp->is_connection_available()) {
				accept_one(now);
				accepted++;
				worked = true;
				if (now_usec() - t_start >= (uint64_t)kIoLoopBudgetUs) {
					break;
				}
			}
		}

		// ---- 2) 泵连接 ----
		// 与主线程模式同一套轮转规则：预算用完就停，下一轮从停下的地方继续。
		// 先记下帧计数：这一轮到底读没读到东西，是后面要不要休眠的唯一判据。
		const uint64_t frames_in_before = stat_frames_in.load(std::memory_order_relaxed);
		const int n = (int)peers.size();
		int last_idx = -1;
		for (int i = 0; i < n; i++) {
			const int idx = n > 0 ? (cursor + i) % n : 0;
			last_idx = idx;
			Peer *p = peers[idx];
			if (p == nullptr || p->retired) {
				continue;
			}
			pump_peer(p, now);
			// "有没有干活"由帧计数决定，不能"有 peer 就算干活"：
			// 否则一个空闲客户端连着就永不休眠，白烧一个核。详见下面 worked 的用法。
			if (now_usec() - t_start >= (uint64_t)kIoLoopBudgetUs) {
				break;
			}
		}
		if (n > 0 && last_idx >= 0) {
			cursor = (last_idx + 1) % n;
		} else {
			cursor = 0;
		}
		if (stat_frames_in.load(std::memory_order_relaxed) != frames_in_before) {
			worked = true;
		}

		// ---- 3) 排空出站 ----
		// 放在泵之后：这一轮刚产生的响应能在同一轮写出去，客户端少等一个循环。
		if (_io_drain_outbox()) {
			worked = true;
		}

		// ---- 4) 回收死连接 ----
		_io_sweep();
		if (peers.is_empty()) {
			cursor = 0;
		} else if (cursor >= (int)peers.size()) {
			cursor = 0;
		}

		io_loops.fetch_add(1, std::memory_order_relaxed);
		// polls 在这里也自增：它描述的是"我们被调度了多少次"，
		// 主线程模式是每帧一次，IO 线程模式是每轮循环一次。
		// 两条模式下 frames_in / polls 都能反算出"每轮处理多少帧"。
		stat_polls.fetch_add(1, std::memory_order_relaxed);

		if (!worked) {
			// 真正空转时才睡。只要有任何 socket 活动就不睡——睡了就等于给响应加延迟。
			OS::get_singleton()->delay_usec(kIoIdleSleepUs);
		}
	}

	// 退出前最后排空一次：让已经在 outbox 里的响应尽量写出去。
	// 不做完整关闭握手（那是主线程 stop() 的事，且此刻主线程正在等我们结束）。
	_io_drain_outbox();
}

void WSServer::_io_decode_and_post(Peer *p_peer, const String &p_text, uint64_t p_recv_ms) {
	const uint64_t t0 = now_usec();
	const io::ParsedFrame frame = io::decode_frame(p_text);
	const uint64_t cost = now_usec() - t0;

	// 直方图内部是 std::atomic，可以在 IO 线程写、主线程读（metrics/histogram.h）。
	io_decode_us.observe(cost);
	io_frames_decoded.fetch_add(1, std::memory_order_relaxed);
	_io_publish_inbound(p_peer->id, p_recv_ms, frame);
}

void WSServer::set_off_thread_handler(OffThreadHandler p_handler) {
	off_thread_handler = std::move(p_handler);
}

bool WSServer::has_off_thread_handler() const {
	return off_thread_handler != nullptr;
}

void WSServer::_io_publish_inbound(int p_peer_id, uint64_t p_recv_ms, const io::ParsedFrame &p_frame) {
	// 快路径：线程无关的方法（agent.stats / tools.list / tools.schema）就在这里
	// 直接算完并回包，完全不进主线程队列。
	//
	// 为什么值得：三次 A/B 实测 p50 从 6.99 ms 降到 4.64 ms，但离 3 ms 的验收线
	// 还差一截——因为帧地板还在（headless 下 add_frame_delay 无条件睡 6900 µs）。
	// 把这几条元信息方法整条搬出帧节奏，是唯一能绕开地板的路子。
	//
	// 为什么只接单条 Request/Notification：batch 要逐条按序处理（写操作有依赖），
	// 拆到两个线程就失去了顺序保证；而 batch 在真实流量里占比很低，正确性优先。
	if (off_thread_handler != nullptr && !p_frame.batch && !p_frame.frame_failed && p_frame.count == 1) {
		const io::ParsedMessage &m = p_frame.messages[0];
		if (m.kind == io::MsgKind::Request || m.kind == io::MsgKind::Notification) {
			String fast_json;
			// 返回 false = "这条不是线程无关方法"（或会话还没握手），照常交给主线程。
			if (off_thread_handler(p_peer_id, m.raw, fast_json)) {
				if (!fast_json.is_empty()) {
					OutMsg o;
					o.kind = OutMsg::Text;
					o.peer_id = p_peer_id;
					o.json = fast_json;
					_enqueue_out(o);
				}
				io_inbox_posted.fetch_add(1, std::memory_order_relaxed);
				return;
			}
		}
	}
	// get_main_singleton() 的返回类型是 CallQueue*（MessageQueue 是它的子类，
	// 单例指针故意按基类暴露：调用方只需要 push 能力，不需要 flush 能力）。
	CallQueue *mq = MessageQueue::get_main_singleton();
	if (mq == nullptr) {
		// 没有主消息队列（理论上不会发生：只有主循环会 flush，但单例总是存在）。
		// 丢掉并计数，而不是在这里直接调 handler->on_message()——
		// 那等于在 IO 线程里执行工具，会碰 Node/ClassDB，必崩。
		io_inbox_dropped.fetch_add(1, std::memory_order_relaxed);
		return;
	}

	InboundCallable *item = memnew(InboundCallable(inbox_hub, p_peer_id, p_recv_ms, p_frame));
	// Callable(item) 会 reference() 一次；push 成功就是把它交给队列，
	// push 失败则本作用域的临时 Callable 析构时会 unref 到 0 并 delete item。
	const Error err = mq->push_callablep(Callable(item), nullptr, 0, false);
	if (err != OK) {
		io_inbox_dropped.fetch_add(1, std::memory_order_relaxed);
		return;
	}
	io_inbox_posted.fetch_add(1, std::memory_order_relaxed);
}

bool WSServer::_io_drain_outbox() {
	// 先在无锁的情况下瞄一眼深度：绝大多数轮次这里是 0，
	// 可以完全避开取锁（主线程每帧 poll 时也要抢这把锁）。
	if (io_outbox_depth.load(std::memory_order_acquire) <= 0) {
		return false;
	}

	// 取锁只做"搬走"，socket 写操作在锁外做：
	// 否则一个慢客户端（send_text 里要做帧编码）会把主线程的 send_text 卡住。
	Vector<OutMsg> batch;
	{
		MutexLock lock(outbox_mutex);
		// Vector::size() 返回 int64_t（CowData::Size），这里显式收窄到 uint32_t：
		// 出站队列在同一个进程里由本类的 fetch_add 计数约束，不可能超过 4G 条。
		const uint32_t count = (uint32_t)outbox.size();
		batch.resize(count);
		for (uint32_t i = 0; i < count; i++) {
			batch.write[i] = outbox[i];
		}
		outbox.clear();
		io_outbox_depth.fetch_sub((int64_t)count, std::memory_order_acq_rel);
	}

	if (batch.is_empty()) {
		return false;
	}

	for (int i = 0; i < batch.size(); i++) {
		const OutMsg &msg = batch[i];
		Peer *p = find_peer(msg.peer_id);
		if (p == nullptr) {
			// 连接已经没了：丢弃这条出站消息。包括 Close——
			// 连接都没了还关什么。
			continue;
		}
		switch (msg.kind) {
			case OutMsg::Text: {
				// 已决定关闭的连接不再写：顺序上 Close 一定排在它后面，
				// 但同一条批量响应里可能前面的 Text 已经把连接弄成 draining。
				if (!p->draining) {
					_send_json_locked(p, msg.json);
				}
			} break;
			case OutMsg::Close: {
				_apply_close(p, msg.close_code, msg.close_reason);
			} break;
			case OutMsg::Handshaked: {
				// 协议层握手完成：从这一刻起超时判定改用空闲超时。
				// 这个字段只有 IO 线程读（见 Peer 的字段归属说明）。
				p->main.handshaked = true;
			} break;
		}
	}
	return true;
}

void WSServer::_io_sweep() {
	const uint32_t total = peers.size();
	if (total == 0) {
		io_peer_count.store(0, std::memory_order_relaxed);
		return;
	}

	// 先把死连接摘出来（不能在遍历中直接删：cursor 与下标会错位）。
	LocalVector<Peer *> dead;
	int live = 0;
	uint32_t write = 0;
	for (uint32_t read = 0; read < total; read++) {
		Peer *p = peers[read];
		bool is_dead = (p == nullptr) || p->retired;
		if (!is_dead && p->ws.is_valid() && p->ws->get_ready_state() == WebSocketPeer::STATE_CLOSED) {
			is_dead = true;
		}
		if (is_dead) {
			if (p != nullptr) {
				dead.push_back(p);
			}
			continue;
		}
		if (!p->draining) {
			live++;
		}
		peers[write++] = p;
	}
	peers.resize(write);
	io_peer_count.store(live, std::memory_order_relaxed);

	if (dead.is_empty()) {
		return;
	}

	// 日志在锁外打：WARN_PRINT 会走 stdout（可能很慢），
	// 不该让它持着 side_mutex 把主线程的 poll 挡住。
	for (uint32_t i = 0; i < dead.size(); i++) {
		Peer *p = dead[i];
		if (p->close_code >= 1008) {
			WARN_PRINT(vformat("agenthost: peer %d closed: %d %s", p->id, p->close_code, p->close_reason));
		}
	}

	// 交回主线程：on_peer_gone 会碰 dispatch 的状态，Peer 的 Ref<WebSocketPeer>
	// 析构会碰引擎单例——两件事都必须在主线程做。
	{
		MutexLock lock(side_mutex);
		for (uint32_t i = 0; i < dead.size(); i++) {
			gone_peers.push_back(dead[i]->id);
			retired_peers.push_back(dead[i]);
		}
	}
}

void WSServer::_on_inbound_main(int p_peer_id, uint64_t p_recv_ms, const io::ParsedFrame &p_frame) {
	// 主线程。这里拿到的 p_frame 是 IO 线程解好的结构体副本（引用计数跨线程安全）。
	MainPeer &mp = _main_peer(p_peer_id);
	(void)p_recv_ms; // 空闲/握手超时的计时在 IO 线程侧做，这里不用
	AGENTHOST_DBG("agenthost-dbg: inbound peer=%d msgs=%d batch=%d", p_peer_id, p_frame.messages.size(), p_frame.batch ? 1 : 0);
	_handle_frame(p_peer_id, mp, p_frame);
}

// ---------------------------------------------------------------------------
// 收连接
// ---------------------------------------------------------------------------

void WSServer::accept_one(uint64_t p_now_ms) {
	Ref<StreamPeerTCP> conn = tcp->take_connection();
	if (conn.is_null()) {
		return;
	}

	// create() 用的是默认参数（p_notify_postinitialize = true），与引擎自己的
	// 服务端用法一致（modules/websocket/editor/editor_debugger_server_websocket.cpp:42）。
	Ref<WebSocketPeer> ws = Ref<WebSocketPeer>(WebSocketPeer::create());
	if (ws.is_null()) {
		// websocket 模块编进来了，但驱动工厂没注册（例如 WSLPeer::initialize() 没跑）。
		// 这是构建/初始化问题，不是客户端问题：丢掉连接并留一条警告。
		WARN_PRINT("agenthost: WebSocketPeer::create() returned null; websocket driver not initialized.");
		return; // conn 是 Ref，析构即断开
	}

	// 入站缓冲必须放到协议允许的单帧上限，否则超过驱动默认 64 KiB 的帧
	// 会被直接丢弃，表现为"客户端说发了、服务端说没收到"这种最难查的 bug。
	ws->set_inbound_buffer_size(rpc::kMaxFrameBytes);
	ws->set_outbound_buffer_size(rpc::kMaxFrameBytes);

	// 心跳：WS 层 Ping/Pong（specs/protocol.toml [connection] 的 heartbeat_ms）。
	//
	// 为什么需要它：TCP 半开连接是静默的——客户端进程被杀、网线拔掉，
	// 我们这边的 socket 不会收到任何事件，只能靠"120 s 没数据"这种慢检测。
	// Ping/Pong 是 WebSocket 协议自带的活性检测：wsl_peer.cpp:709 每过一个间隔
	// 就发一次 Ping，上一个 Ping 还没收到 Pong 就直接 close(-1)（硬关）。
	//
	// 为什么和 kIdleTimeoutMs 不冲突：两者管的事不同。
	// heartbeat 判"对面还活着吗"（协议层，必须自动回复，任何合规客户端都自动回 Pong）；
	// idle 判"这个活着的客户端还要不要用"（应用层，60 s 心跳却 120 s 不发请求是正常的：
	// agent 在想事情）。
	//
	// 注意（IO 线程模式）：心跳判定跑在 wslay_event_recv() 之前（wsl_peer.cpp:709 vs :732），
	// 所以它是"按 poll 次数推进"的，主线程停顿超过 2×心跳就会误杀。
	// 开 IO 线程之后这个隐患消失（poll 由 IO 线程按 200 µs 粒度推进），
	// 也正是为什么 heartbeat 可以从 15 s 调回 60 s。
	ws->set_heartbeat_interval((double)rpc::kHeartbeatMs / 1000.0);

	const Error err = ws->accept_stream(conn);
	if (err != OK) {
		// accept_stream 只接受 StreamPeerTCP / StreamPeerTLS，理论上不会失败；
		// 真失败说明这条 TCP 已经不可用，丢掉即可。
		ERR_PRINT(vformat("agenthost: websocket handshake setup failed (error %d).", (int)err));
		return;
	}

	Peer *p = memnew(Peer);
	p->id = next_peer_id++;
	p->owner_thread = Thread::get_caller_id();
	AGENTHOST_DBG("agenthost-dbg: ACCEPT peer=%d t=%d", p->id, (int)p_now_ms);
	p->ws = ws;
	p->accepted_ms = p_now_ms;
	p->last_rx_ms = p_now_ms;
	p->main.id = p->id;
	stat_peers_total.fetch_add(1, std::memory_order_relaxed);

	// 配额：数一下还没进关闭流程的连接。
	int active = 0;
	for (uint32_t i = 0; i < peers.size(); i++) {
		if (peers[i] != nullptr && !peers[i]->draining) {
			active++;
		}
	}
	if (active >= (int)rpc::kMaxPeers) {
		p->draining = true;
		p->close_code = 1008;
		p->close_reason = "too many peers";
		stat_rejected_capacity.fetch_add(1, std::memory_order_relaxed);
		_set_close_reason(p->close_reason);
		WARN_PRINT(vformat("agenthost: refusing peer %d, max_peers=%d reached.", p->id, (int)rpc::kMaxPeers));
		// WS 还没握手完成（CONNECTING），close() 会直接断开 TCP（wsl_peer.cpp:848-855），
		// 客户端会看到连接被拒，而不是"连上了但没人理"。
		p->ws->close(1008, p->close_reason);
		p->retired = true;
	}

	peers.push_back(p);
}

// ---------------------------------------------------------------------------
// 泵一个连接（两种模式共用，差别只在"读到帧之后去哪"与"关闭怎么落地"）
// ---------------------------------------------------------------------------

void WSServer::pump_peer(Peer *p_peer, uint64_t p_now_ms) {
	if (p_peer == nullptr || p_peer->ws.is_null()) {
		if (p_peer != nullptr) {
			retire_peer(p_peer);
		}
		return;
	}

	// 独占所有权断言：碰 socket 之前先确认自己是这个 peer 的主人。
	// 只在 dev_build 生效（DEV_ASSERT），release 构建里零开销。
	DEV_ASSERT(Thread::get_caller_id() == p_peer->owner_thread);

	const bool io_mode = (io_thread != nullptr);

	// poll() 是唯一推动 WebSocket 状态机的地方：它既驱动 HTTP 握手，
	// 也收发帧、处理 ping/pong 与关闭握手。
	p_peer->ws->poll();
	const WebSocketPeer::State state = p_peer->ws->get_ready_state();
	AGENTHOST_DBG("agenthost-dbg: peer=%d state=%d avail=%d handshaked=%d", p_peer->id, (int)state, p_peer->ws->get_available_packet_count(), (int)p_peer->main.handshaked);

	if (state == WebSocketPeer::STATE_CLOSED) {
		retire_peer(p_peer);
		return;
	}
	if (state == WebSocketPeer::STATE_CLOSING) {
		// 关闭帧已经排进发送队列，等驱动发完会自然进入 CLOSED。此时不能再读输入。
		return;
	}

	if (state == WebSocketPeer::STATE_CONNECTING) {
		// HTTP/WS 握手还没完成。超时就直接断开：在 CONNECTING 态调 close()
		// 不会有"半开连接"残留（WSLPeer 会立刻断开 TCP 并置 CLOSED）。
		if (p_now_ms - p_peer->accepted_ms >= (uint64_t)rpc::kHandshakeTimeoutMs) {
			stat_handshake_timeouts.fetch_add(1, std::memory_order_relaxed);
			WARN_PRINT(vformat("agenthost: peer %d: websocket handshake exceeded %d ms; closing.",
					p_peer->id, (int)rpc::kHandshakeTimeoutMs));
			_apply_close(p_peer, 1008, "ws handshake timeout");
			retire_peer(p_peer);
		}
		return;
	}

	// ---- STATE_OPEN ----

	// 已在关闭流程（例如超配额被拒）：不再处理任何输入。
	if (p_peer->draining) {
		return;
	}

	// 协议层握手超时判定**必须放在读包之后**。
	//
	// 反例（真实踩过）：客户端在编辑器还在启动时连上来，收到 101 就立刻发
	// agent.hello；如果这段时间主循环被启动期工作卡住（首帧导入/脚本缓存），
	// 下一帧 poll 已经过去 5 s，于是"超时判定"先于"读包"执行，
	// 把它刚发来的 hello 判成没发，直接 1008 断开——客户端看到的是
	// "握手成功但立刻被踢"，日志里却是 "sent no agent.hello"，
	// 两边证据互相矛盾，极难定位。
	//
	// 正确语义：判据是 **handshaked**，不是"读到过帧"。读到帧但内容不合法时，
	// handle_text 会回 -32700/-32600，那是有信息量的回答；
	// 但如果因此就豁免超时，一个每秒发一包垃圾就能永远占住 max_peers 名额
	// （空闲超时只对已握手的连接生效）——4 条连接就能把合法客户端挡在门外。
	// 所以只要没握手成功，到点就断，发不发垃圾帧都一样。

	int frames_read = 0;

	int available = p_peer->ws->get_available_packet_count();
	while (available-- > 0) {
		if (p_peer->draining || p_peer->ws->get_ready_state() != WebSocketPeer::STATE_OPEN) {
			break;
		}
		const uint8_t *buffer = nullptr;
		int size = 0;
		// 注意第二个参数是 int&，不是 int*：PacketPeer::get_packet(const uint8_t **, int &)。
		const Error err = p_peer->ws->get_packet(&buffer, size);
		if (err != OK || size <= 0 || buffer == nullptr) {
			break;
		}

		p_peer->last_rx_ms = p_now_ms;
		stat_bytes_in.fetch_add((uint64_t)size, std::memory_order_relaxed);
		frames_read++;

		if (!p_peer->ws->was_string_packet()) {
			// 二进制帧是「服务端 → 客户端」的旁路（docs/05-protocol.md §8）。
			// 客户端往上传二进制 M1 不支持：丢弃并计数，但不惩罚连接——
			// 断开反而会让一个写错方向的客户端反复重连。
			stat_dropped_binary.fetch_add(1, std::memory_order_relaxed);
			continue;
		}

		// 必须立刻拷贝：buffer 在下一次 get_packet 后失效。
		const String text = String::utf8((const char *)buffer, size);
		if (text.is_empty() && size > 0) {
			// 不是合法 UTF-8。WebSocket 文本帧按规范必须是 UTF-8，
			// 发这种帧的客户端有 bug：计数后丢弃，不回包（回了它也读不懂）。
			stat_parse_errors.fetch_add(1, std::memory_order_relaxed);
			continue;
		}
		stat_frames_in.fetch_add(1, std::memory_order_relaxed);
		AGENTHOST_DBG("agenthost-dbg: peer=%d PACKET size=%d text=%s", p_peer->id, size, text.substr(0, 60));

		if (io_mode) {
			// IO 线程：解帧（纯 CPU，不碰引擎对象）后投给主线程执行。
			_io_decode_and_post(p_peer, text, p_now_ms);
		} else {
			// 主线程：原地处理。
			handle_text(p_peer, text);
		}
	}

	// 读到过帧也不能豁免：见上面那条注释（否则等于给"发垃圾帧"留一个免死金牌）。
	// frames_read 只用于日志，不参与判定。
	if (!p_peer->main.handshaked &&
			p_now_ms - p_peer->accepted_ms >= (uint64_t)rpc::kHandshakeTimeoutMs) {
		stat_handshake_timeouts.fetch_add(1, std::memory_order_relaxed);
		// 把"我们看到了什么"一起打出来：没有这几个数字，"没收到 hello" 无法区分
		// "客户端没发"、"我们没被调度"、"驱动没解出帧"——三种原因三种修法。
		// frames_read 是这一个连接本帧读到的包数，stat_frames_in 是全局累计；
		// 两者必须分开打，否则会读成"一帧都没收到"或"一直在收到"。
		WARN_PRINT(vformat("agenthost: peer %d sent no agent.hello within %d ms; closing. (polls=%d frames_read=%d frames_in=%d bytes_in=%d)",
				p_peer->id, (int)rpc::kHandshakeTimeoutMs, (int)stat_polls.load(), frames_read, (int)stat_frames_in.load(), (int)stat_bytes_in.load()));
		_apply_close(p_peer, 1008, "agent.hello timeout");
		return;
	}

	// 空闲超时。只对握过手的连接生效：未握手的由上面那条 5 s 握手超时管。
	// IO 线程模式下 main.handshaked 由 outbox 的 Handshaked 消息同步过来，
	// 所以这里读到 true 的时刻可能比主线程晚一轮循环（≤200 µs）——
	// 对 120 s 的超时判定完全无影响。
	if (!p_peer->draining && p_peer->main.handshaked &&
			p_now_ms - p_peer->last_rx_ms >= (uint64_t)rpc::kIdleTimeoutMs) {
		stat_idle_timeouts.fetch_add(1, std::memory_order_relaxed);
		_apply_close(p_peer, 1001, "idle timeout");
	}
}

// ---------------------------------------------------------------------------
// 消息处理（两种模式共用：不碰 socket，出站一律经 send_text/close_peer）
// ---------------------------------------------------------------------------

void WSServer::handle_text(Peer *p_peer, const String &p_text) {
	DEV_ASSERT(Thread::get_caller_id() == p_peer->owner_thread);
	const io::ParsedFrame frame = io::decode_frame(p_text);
	_handle_frame(p_peer->id, p_peer->main, frame);
}

void WSServer::_handle_frame(int p_peer_id, MainPeer &r_main, const io::ParsedFrame &p_frame) {
	if (p_frame.frame_failed) {
		if (p_frame.frame_error == rpc::ErrorCode::ParseError) {
			stat_parse_errors.fetch_add(1, std::memory_order_relaxed);
		}
		// 整帧失败：id 一律 null（连 JSON 都解析不出来，无从知道 id）。
		send_text(p_peer_id, JSON::stringify(io::encode_error(Variant(), p_frame.frame_error, p_frame.frame_error_data)));
		return;
	}

	if (!p_frame.batch) {
		const Dictionary response = _process_message(p_peer_id, r_main, p_frame.messages[0]);
		if (!response.is_empty()) {
			send_text(p_peer_id, JSON::stringify(response));
		}
		_flush_pending_close(p_peer_id, r_main);
		return;
	}

	// 批量：顺序处理（写操作有依赖），把非通知的响应收集成一个数组回。
	// 一个响应都没有 = 整批都是通知 → 按 JSON-RPC 规范不回包。
	Array responses;
	for (int i = 0; i < p_frame.messages.size(); i++) {
		// close_after_reply 时后面的消息一律不执行：
		// 已经判定这条连接违规，继续跑批量的剩余部分等于给了它额外的能力。
		if (r_main.close_requested || r_main.close_after_reply) {
			break;
		}
		const Dictionary response = _process_message(p_peer_id, r_main, p_frame.messages[i]);
		if (!response.is_empty()) {
			responses.push_back(response);
		}
	}
	if (!responses.is_empty()) {
		send_text(p_peer_id, JSON::stringify(responses));
	}
	_flush_pending_close(p_peer_id, r_main);
}

void WSServer::_flush_pending_close(int p_peer_id, MainPeer &r_main) {
	if (!r_main.close_after_reply || r_main.close_requested) {
		return;
	}
	r_main.close_after_reply = false;
	// 1008 = policy violation：协议层拒绝，不是网络错误。
	// 用 1008 而不是 1000，客户端才能区分「我违规了」和「正常再见」。
	//
	// 注意顺序：**先调 close_peer，后置 close_requested**。
	// IO 线程模式的 close_peer 用 close_requested 做去重，先置位会让它判定
	// "已经排过队了"直接返回，于是 Close 永远不入队、连接不会断——
	// 单线程模式没有这道去重所以看不出来，只在 --agent-io-thread 下暴露
	// （M1 的 reply_then_close 断言就是这么抓到的）。
	close_peer(p_peer_id, 1008, "pre-handshake method");
	r_main.close_requested = true;
}

Dictionary WSServer::_process_message(int p_peer_id, MainPeer &r_main, const io::ParsedMessage &p_msg) {
	AGENTHOST_DBG("agenthost-dbg: PM enter peer=%d kind=%d method=%s handler=%d", p_peer_id, (int)p_msg.kind, p_msg.method, handler == nullptr ? 0 : 1);
	const Variant reply_id = p_msg.has_id ? p_msg.id : Variant();

	if (p_msg.kind == io::MsgKind::Invalid) {
		// 消息结构非法：即使它是通知也要回一条 id=null 的错误，
		// 因为"解析不出 id"本身就是错误的一部分（JSON-RPC 2.0 §5）。
		return io::encode_error(reply_id, p_msg.error, p_msg.error_data);
	}

	const bool is_hello = (p_msg.method == rpc::kMethodAgentHello);

	// 未握手的连接只允许调 unauthenticated_methods（当前只有 agent.hello）。
	// 依据 specs/protocol.toml [connection]：pre_handshake_error = -32003
	// (capability_denied)、pre_handshake_policy = "reply_then_close"。
	//
	// 为什么是「回错误 + 断开」而不是「直接断连」：直接断连时客户端拿不到原因，
	// agent 会以为是网络抖动然后重试；回 -32003 它才知道自己漏了握手。
	//
	// 为什么用 capability_denied 而不是 precondition_failed：这一版规范已经定死
	// 用 -32003（tests/integration/test_m1.py 有对应断言）。docs/05-protocol.md:12-14
	// 早期写的是 precondition_failed，规范已改，实现以 specs/protocol.toml 为准。
	if (!r_main.handshaked && !is_hello) {
		stat_pre_handshake_violations.fetch_add(1, std::memory_order_relaxed);
		// 通知按 JSON-RPC 规范不回包，但「违规」这个事实照样要断开。
		r_main.close_after_reply = true;
		if (p_msg.kind == io::MsgKind::Notification) {
			return Dictionary();
		}
		Dictionary data;
		data["need"] = "handshake";
		data["method"] = p_msg.method;
		return io::encode_error(reply_id, rpc::ErrorCode::CapabilityDenied, data);
	}

	if (handler == nullptr) {
		// 还没接线（M1 早期、或 headless 自查）。这是服务端实现缺陷，
		// 但客户端也需要一个明确答复，否则只能等到超时。
		if (p_msg.kind == io::MsgKind::Notification) {
			return Dictionary();
		}
		return io::encode_error(reply_id, rpc::ErrorCode::InternalError, Dictionary(), "no handler bound");
	}

	r_main.requests++;

	// 把**原始** Dictionary 交给 dispatch：io 层不裁剪字段，
	// 客户端多带的东西由 dispatch 决定忽略还是用。
	const Dictionary response = handler->on_message(p_peer_id, p_msg.raw);

	// 握手成功的判据由 dispatch 给（它才知道版本兼容性、能力位协商的结果）。
	// 不能用 response.has("result") 判断：sink 接上之后 dispatch 走快路径自己
	// 经 sink 回包，给 io 的返回值是空 Dictionary，从返回值里根本看不到 result。
	// 早期就是这么写的，导致 handshaked 永远为 false、每条连接 5s 后被 1008 踢掉。
	if (is_hello) {
		const bool now_handshaked = handler->peer_handshaked(p_peer_id);
		if (now_handshaked && !r_main.handshaked && io_thread != nullptr) {
			// IO 线程模式的超时判定在 IO 线程侧，它不知道 dispatch 的结论，
			// 所以必须显式同步过去（否则握手成功的连接会在 5 s 后被当成"没发 hello"踢掉）。
			OutMsg m;
			m.kind = OutMsg::Handshaked;
			m.peer_id = p_peer_id;
			_enqueue_out(m);
		}
		r_main.handshaked = now_handshaked;
		AGENTHOST_DBG("agenthost-dbg: HELLO after on_message resp_empty=%d hs=%d", response.is_empty() ? 1 : 0, r_main.handshaked ? 1 : 0);
	}
	return response;
}

// ---------------------------------------------------------------------------
// 发送与关闭
// ---------------------------------------------------------------------------

bool WSServer::_send_json_locked(Peer *p_peer, const String &p_json) {
	if (p_peer == nullptr || p_peer->ws.is_null()) {
		return false;
	}
	// 独占所有权断言：只有拥有者能碰 socket。
	DEV_ASSERT(Thread::get_caller_id() == p_peer->owner_thread);

	if (p_peer->ws->get_ready_state() != WebSocketPeer::STATE_OPEN) {
		// 已经关了或还在握手：丢掉而不是排队。排队会把"对方永远不会读"的数据
		// 攒在内存里，正是慢客户端问题的来源。
		return false;
	}
	if (p_peer->ws->get_current_outbound_buffered_amount() > kMaxOutboundBufferedBytes) {
		_apply_close(p_peer, 1008, "client too slow");
		return false;
	}

	const Error err = p_peer->ws->send_text(p_json);
	if (err != OK) {
		// 发送失败基本等价于连接已坏，不能在这里重试（会无限循环）。
		_apply_close(p_peer, 1011, "send failed");
		return false;
	}
	stat_frames_out.fetch_add(1, std::memory_order_relaxed);
	stat_bytes_out.fetch_add((uint64_t)p_json.length(), std::memory_order_relaxed);
	return true;
}

void WSServer::_apply_close(Peer *p_peer, int p_code, const String &p_reason) {
	if (p_peer == nullptr || p_peer->ws.is_null()) {
		return;
	}
	if (p_peer->draining) {
		return; // 已经在关闭流程里，不要重复 close
	}
	DEV_ASSERT(Thread::get_caller_id() == p_peer->owner_thread);
	p_peer->draining = true;
	p_peer->close_code = p_code;
	p_peer->close_reason = p_reason;
	_set_close_reason(p_reason);
	// close() 只是把关闭帧排进队列（OPEN 态）或立刻断开（CONNECTING/CLOSED 态）。
	// 真正的 CLOSED 由下一次 poll() 推动，所以这里不能 delete、也不能回调 on_peer_gone。
	p_peer->ws->close(p_code, p_reason);
}

void WSServer::_set_close_reason(const String &p_reason) {
	MutexLock lock(stat_reason_mutex);
	stat_last_close_reason = p_reason;
}

void WSServer::send_text(int p_peer_id, const String &p_json) {
	if (io_thread != nullptr) {
		// IO 线程模式：主线程只排队，socket 归 IO 线程。
		OutMsg m;
		m.kind = OutMsg::Text;
		m.peer_id = p_peer_id;
		m.json = p_json;
		_enqueue_out(m);
		return;
	}
	Peer *p = find_peer(p_peer_id);
	if (p == nullptr) {
		return;
	}
	_send_json_locked(p, p_json);
}

void WSServer::close_peer(int p_peer_id, int p_code, const String &p_reason) {
	if (io_thread != nullptr) {
		// IO 线程模式：排队让 IO 线程去关。
		// 去重在这里做（而不是靠 IO 线程的 draining 判断），原因：同一条批量响应里
		// 可能有多条消息都请求关闭，重复入队没有坏处但会让 stats 的 outbox_depth
		// 虚高，排查时容易误判成"积压"。
		MainPeer *mp = _find_main_peer(p_peer_id);
		if (mp != nullptr) {
			if (mp->close_requested) {
				return;
			}
			mp->close_requested = true;
		}
		OutMsg m;
		m.kind = OutMsg::Close;
		m.peer_id = p_peer_id;
		m.close_code = p_code;
		m.close_reason = p_reason;
		_enqueue_out(m);
		return;
	}
	Peer *p = find_peer(p_peer_id);
	if (p == nullptr || p->ws.is_null()) {
		return;
	}
	_apply_close(p, p_code, p_reason);
}

void WSServer::_enqueue_out(const OutMsg &p_msg) {
	{
		MutexLock lock(outbox_mutex);
		outbox.push_back(p_msg);
	}
	io_outbox_depth.fetch_add(1, std::memory_order_release);
}

int WSServer::peer_count() const {
	if (io_thread != nullptr) {
		// 主线程不能遍历 peers（IO 线程正在改它），读原子计数。
		return io_peer_count.load(std::memory_order_relaxed);
	}
	int count = 0;
	for (uint32_t i = 0; i < peers.size(); i++) {
		if (peers[i] != nullptr && !peers[i]->draining) {
			count++;
		}
	}
	return count;
}

// ---------------------------------------------------------------------------
// 主线程侧
// ---------------------------------------------------------------------------

WSServer::MainPeer &WSServer::_main_peer(int p_peer_id) {
	// HashMap::operator[] 会在缺失时插入默认值。用 HashMap 而不是 LocalVector 的理由：
	// 插入不会让已有的引用失效（节点是独立分配的），而 _process_message 里
	// 拿着 MainPeer& 的期间还可能间接进到这里。
	MainPeer &mp = main_peers[p_peer_id];
	if (mp.id == 0) {
		mp.id = p_peer_id;
	}
	return mp;
}

WSServer::MainPeer *WSServer::_find_main_peer(int p_peer_id) {
	HashMap<int, MainPeer>::Iterator it = main_peers.find(p_peer_id);
	if (it) {
		return &it->value;
	}
	return nullptr;
}

void WSServer::_drain_side_queues() {
	// 从队列里搬出来再处理：处理过程会回调 dispatch（on_peer_gone），
	// 而 dispatch 可能间接再调 peer_count()——持着 side_mutex 做这件事就是死锁。
	LocalVector<int> gone;
	LocalVector<Peer *> retired;
	{
		MutexLock lock(side_mutex);
		for (uint32_t i = 0; i < gone_peers.size(); i++) {
			gone.push_back(gone_peers[i]);
		}
		gone_peers.clear();
		for (uint32_t i = 0; i < retired_peers.size(); i++) {
			retired.push_back(retired_peers[i]);
		}
		retired_peers.clear();
	}

	for (uint32_t i = 0; i < gone.size(); i++) {
		const int id = gone[i];
		MainPeer *mp = _find_main_peer(id);
		const int64_t requests = (mp != nullptr) ? mp->requests : 0;
		// 只有真正跑过 dispatch 的 peer 才回调（与主线程模式同一判据）。
		if (handler != nullptr && requests > 0) {
			handler->on_peer_gone(id);
		}
		main_peers.erase(id);
	}

	// Ref<WebSocketPeer> 的析构会碰引擎单例（引用计数、驱动注册表），
	// 只能在主线程做——这也是为什么 IO 线程只是把指针放进队列，不自己删。
	for (uint32_t i = 0; i < retired.size(); i++) {
		_release_peer(retired[i]);
	}
}

void WSServer::_release_peer(Peer *p_peer) {
	if (p_peer == nullptr) {
		return;
	}
	memdelete(p_peer);
}

// ---------------------------------------------------------------------------
// 内部工具
// ---------------------------------------------------------------------------

WSServer::Peer *WSServer::find_peer(int p_peer_id) const {
	for (uint32_t i = 0; i < peers.size(); i++) {
		if (peers[i] != nullptr && peers[i]->id == p_peer_id) {
			return peers[i];
		}
	}
	return nullptr;
}

int WSServer::find_index(int p_peer_id) const {
	for (uint32_t i = 0; i < peers.size(); i++) {
		if (peers[i] != nullptr && peers[i]->id == p_peer_id) {
			return (int)i;
		}
	}
	return -1;
}

void WSServer::retire_peer(Peer *p_peer) {
	if (p_peer == nullptr) {
		return;
	}
	p_peer->retired = true;
}

Dictionary WSServer::get_stats() const {
	Dictionary stats;
	stats["listening"] = is_listening();
	stats["port"] = get_local_port();
	stats["peers"] = peer_count();
	stats["peers_total"] = (int64_t)stat_peers_total.load(std::memory_order_relaxed);
	stats["frames_in"] = (int64_t)stat_frames_in.load(std::memory_order_relaxed);
	stats["frames_out"] = (int64_t)stat_frames_out.load(std::memory_order_relaxed);
	stats["bytes_in"] = (int64_t)stat_bytes_in.load(std::memory_order_relaxed);
	stats["bytes_out"] = (int64_t)stat_bytes_out.load(std::memory_order_relaxed);
	stats["parse_errors"] = (int64_t)stat_parse_errors.load(std::memory_order_relaxed);
	stats["dropped_binary"] = (int64_t)stat_dropped_binary.load(std::memory_order_relaxed);
	stats["rejected_capacity"] = (int64_t)stat_rejected_capacity.load(std::memory_order_relaxed);
	stats["handshake_timeouts"] = (int64_t)stat_handshake_timeouts.load(std::memory_order_relaxed);
	stats["pre_handshake_violations"] = (int64_t)stat_pre_handshake_violations.load(std::memory_order_relaxed);
	stats["idle_timeouts"] = (int64_t)stat_idle_timeouts.load(std::memory_order_relaxed);
	stats["last_poll_us"] = (int64_t)stat_last_poll_us.load(std::memory_order_relaxed);
	stats["polls"] = (int64_t)stat_polls.load(std::memory_order_relaxed);
	{
		MutexLock lock(stat_reason_mutex);
		stats["last_close_reason"] = stat_last_close_reason;
	}

	// ---- M4：线程化相关的字段 ----
	// 无论开没开都输出，这样 A/B 对比时两边的键集合完全一致
	// （少一个键会让复算脚本 KeyError，而不是"读到一个默认值"）。
	stats["io_thread"] = is_io_thread_running();
	const int64_t posted = io_inbox_posted.load(std::memory_order_relaxed);
	const int64_t handled = io_inbox_handled.load(std::memory_order_relaxed);
	stats["inbox_depth"] = posted - handled; // 投给主线程但还没执行的帧数
	stats["inbox_dropped"] = (int64_t)io_inbox_dropped.load(std::memory_order_relaxed);
	stats["outbox_depth"] = (int64_t)io_outbox_depth.load(std::memory_order_relaxed);
	stats["frames_decoded"] = (int64_t)io_frames_decoded.load(std::memory_order_relaxed);
	stats["io_loops"] = (int64_t)io_loops.load(std::memory_order_relaxed);
	// 解帧耗时只有开了 IO 线程才有值（主线程模式的解帧混在 last_poll_us 里）。
	stats["decode_us_p50"] = (int64_t)io_decode_us.percentile(50.0);
	stats["decode_us_p99"] = (int64_t)io_decode_us.percentile(99.0);
	return stats;
}

#else // !MODULE_WEBSOCKET_ENABLED

// ---------------------------------------------------------------------------
// 降级实现：websocket 模块没编进来。
//
// 为什么要有这一段：Godot 的模块是可以逐个关掉的（scons module_websocket_enabled=no），
// 一个可选模块缺席不应该让另一个模块直接编不过——那会让"我只想编个不带 websocket 的
// 版本"变成连锁故障。所以这里保留完整接口，行为是"明确地说不可用"，
// 而不是"假装监听成功、然后什么也不发生"（后者会让人查到半夜）。
//
// 注意：下面这些桩函数**故意不写参数名**。MSVC /W4 会对未引用的具名参数报 C4100，
// 而这段代码在正常构建里根本不参与编译（正常构建走上面的真实现），
// 所以与其加一堆 (void)param; 不如干脆不命名——语义没损失，噪音也没了。
// ---------------------------------------------------------------------------

WSServer::WSServer(bool p_io_thread) {
	io_thread_requested = p_io_thread;
}

WSServer::~WSServer() = default;

Error WSServer::listen(uint16_t p_port, const String &p_bind_address) {
	WARN_PRINT(vformat("agenthost: this build has the websocket module disabled; cannot listen on %s:%d.",
			p_bind_address, (int)p_port));
	return ERR_UNAVAILABLE;
}

void WSServer::stop() {}

void WSServer::request_stop() {}

void WSServer::wait_for_stop() {}

bool WSServer::is_listening() const {
	return false;
}

int WSServer::get_local_port() const {
	return 0;
}

bool WSServer::is_io_thread_running() const {
	return false;
}

void WSServer::set_handler(RpcHandler *p_handler) {
	handler = p_handler;
}

RpcHandler *WSServer::get_handler() const {
	return handler;
}

uint64_t WSServer::poll(uint64_t /*p_budget_us*/) {
	return 0;
}

void WSServer::send_text(int /*p_peer_id*/, const String & /*p_json*/) {}

void WSServer::close_peer(int /*p_peer_id*/, int /*p_code*/, const String & /*p_reason*/) {}

int WSServer::peer_count() const {
	return 0;
}

Dictionary WSServer::get_stats() const {
	Dictionary stats;
	stats["listening"] = false;
	stats["port"] = 0;
	stats["peers"] = 0;
	stats["websocket_module"] = false;
	// 键集合与真实现保持一致的子集：这里只保证"读 io_thread 不会 KeyError"。
	stats["io_thread"] = false;
	stats["inbox_depth"] = 0;
	stats["inbox_dropped"] = 0;
	stats["outbox_depth"] = 0;
	stats["frames_decoded"] = 0;
	stats["io_loops"] = 0;
	stats["decode_us_p50"] = 0;
	stats["decode_us_p99"] = 0;
	return stats;
}

#endif // MODULE_WEBSOCKET_ENABLED

} // namespace agenthost