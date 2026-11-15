// ws_server.cpp — TCP 监听 + WebSocket 握手 + 每帧帧泵的实现。
//
// 设计说明见 ws_server.h。这里只重复三条最容易写错的约束：
//
//   1. **全部在主线程**。TCPServer / WebSocketPeer 都没有任何锁，
//      跨线程调 = 随机破坏内存。所以没有 Thread，没有 mutex，
//      也**故意**没有"线程安全"的假象（不加锁比加错锁更安全）。
//
//   2. **绝不阻塞**。所有 socket 操作都是非阻塞的（TCPServer 只做 take_connection，
//      没有 accept 阻塞；WebSocketPeer 只做 poll/get_packet，不等待）。
//      每帧有微秒预算，用完就停、下帧继续，游标 cursor 保证不会饿死后面的连接。
//
//   3. **get_packet 返回的 buffer 在下一次 get_packet 之后失效**
//      （core/io/packet_peer.h:57）。所以拿到 buf 必须立刻拷成 String，
//      不能存指针——websocket_multiplayer_peer.cpp:385 的 memcpy 就是同一个原因。

#include "ws_server.h"

#include "rpc_codec.h"

#include "protocol/errors.h"

#include "core/error/error_macros.h"
#include "core/os/memory.h"
#include "core/os/os.h"
#include "core/os/thread.h"
#include "core/string/ustring.h"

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

uint64_t now_msec() {
	return OS::get_singleton()->get_ticks_msec();
}

} // namespace

// 临时诊断开关。排查"帧到底有没有到"这类问题时，用 /DAGENTHOST_DEBUG_IO 编一次：
// 每收到一包、每次进入 process_message 都打一行。
//
// 为什么要有这个开关而不是直接留 print_line：这些打印走 stdout，
// 每个连接每帧都可能触发，--headless 下会明显拖慢主循环，
// 而且会把真正的 WARN/ERROR 埋掉（排查时最常见的就是被自己的日志淹没）。
// 默认编译为空语句，零运行时开销，也零日志噪音。
#ifdef AGENTHOST_DEBUG_IO
#define AGENTHOST_DBG(...) print_line(vformat(__VA_ARGS__))
#else
#define AGENTHOST_DBG(...) ((void)0)
#endif

// ---------------------------------------------------------------------------
// Peer：一个连接的全部状态。只在 .cpp 里定义，头文件不需要知道 websocket 的存在。
// ---------------------------------------------------------------------------
struct WSServer::Peer {
	int id = 0;
	Ref<WebSocketPeer> ws;

	bool handshaked = false; // agent.hello 已成功（协议层，不是 WS 层）
	bool draining = false; // 已决定关闭：不再读输入，等 CLOSED
	bool retired = false; // 待本轮 poll 末尾回收
	// 「先回包再断开」：未握手就调别的方法时，必须让客户端收到 -32003。
	// 为什么不在 process_message 里直接 close_peer()：close() 会让 ready_state 变成
	// CLOSING，而 send_json() 只往 STATE_OPEN 的连接写——先关就回不了包。
	// 所以这里只记账，由 handle_text() 在响应真的排出去了之后才执行关闭。
	bool close_after_reply = false;

	uint64_t accepted_ms = 0; // 连上（accept）时刻，握手超时从这时算起
	uint64_t last_rx_ms = 0; // 最后一次收到帧，空闲超时从这时算起
	uint64_t requests = 0; // 交给 dispatch 处理过的消息数

	int close_code = 0;
	String close_reason;
};

// ---------------------------------------------------------------------------
// 生命周期
// ---------------------------------------------------------------------------

WSServer::WSServer() = default;

WSServer::~WSServer() {
	// 析构也必须走 stop()：否则 peers 里的 Peer 泄漏，且 dispatch 收不到 on_peer_gone，
	// 句柄租约就永远不释放（specs/capabilities.toml 的 leases 配额会被慢慢吃掉）。
	stop();
}

Error WSServer::listen(uint16_t p_port, const String &p_bind_address) {
	ERR_FAIL_COND_V_MSG(!Thread::is_main_thread(), ERR_UNAVAILABLE,
			"agenthost: WSServer::listen() must be called from the main thread.");

	if (tcp.is_null()) {
		tcp.instantiate();
	}
	ERR_FAIL_COND_V_MSG(tcp.is_null(), ERR_OUT_OF_MEMORY, "agenthost: cannot allocate TCPServer.");

	if (tcp->is_listening()) {
		return OK; // 幂等：重复 listen 同一个 server 不当错误
	}

	const Error err = tcp->listen(p_port, IPAddress(p_bind_address));
	if (err != OK) {
		ERR_PRINT(vformat("agenthost: cannot listen on %s:%d (error %d).", p_bind_address, (int)p_port, (int)err));
		return err;
	}
	return OK;
}

void WSServer::stop() {
	if (tcp.is_valid()) {
		tcp->stop();
	}

	// 全部立刻断。这里用 close(-1)：WSLPeer::close() 看到负数会把状态直接置 CLOSED
	// 并 disconnect TCP（wsl_peer.cpp:838-855），不等关闭帧——关机路径不该为了"礼貌"
	// 卡住主线程。优雅关闭是 M6 的事。
	for (uint32_t i = 0; i < peers.size(); i++) {
		Peer *p = peers[i];
		if (p == nullptr) {
			continue;
		}
		if (p->ws.is_valid()) {
			p->ws->close(-1, "server stopping");
		}
		if (handler != nullptr && p->requests > 0) {
			handler->on_peer_gone(p->id);
		}
		memdelete(p);
	}
	peers.clear();
	cursor = 0;
}

bool WSServer::is_listening() const {
	return tcp.is_valid() && tcp->is_listening();
}

int WSServer::get_local_port() const {
	return tcp.is_valid() ? tcp->get_local_port() : 0;
}

void WSServer::set_handler(RpcHandler *p_handler) {
	handler = p_handler;
}

RpcHandler *WSServer::get_handler() const {
	return handler;
}

// ---------------------------------------------------------------------------
// 每帧泵
// ---------------------------------------------------------------------------

uint64_t WSServer::poll(uint64_t p_budget_us) {
	// 非主线程直接不干活。这里不 ERR_PRINT：万一真有人从别的线程调，
	// 每帧刷一条错误会把日志淹掉，而"什么都不做"本身就是安全的降级。
	if (!Thread::is_main_thread()) {
		return 0;
	}
	if (tcp.is_null() || !tcp->is_listening()) {
		return 0;
	}

	const uint64_t t_start = OS::get_singleton()->get_ticks_usec();
	const uint64_t now = now_msec();

	// ---- 1) 收新连接 ----
	int accepted = 0;
	while (accepted < kMaxAcceptsPerPoll && tcp->is_connection_available()) {
		accept_one(now);
		accepted++;
		if (OS::get_singleton()->get_ticks_usec() - t_start >= p_budget_us) {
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
		if (OS::get_singleton()->get_ticks_usec() - t_start >= p_budget_us) {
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
				if (handler != nullptr && p->requests > 0) {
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
		const uint64_t elapsed = OS::get_singleton()->get_ticks_usec() - t_start;
		const uint64_t remaining = (elapsed >= p_budget_us) ? 0 : (p_budget_us - elapsed);
		// 返回值只用于统计：dispatch 已经拿到 remaining 并自己守约，
		// 这里再算一遍等于把同一个决定做两次。
		(void)handler->on_frame(remaining);
	}

	stat_last_poll_us = OS::get_singleton()->get_ticks_usec() - t_start;
	stat_polls++;
	return stat_last_poll_us;
}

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
	// 所以死连接大约在 2×heartbeat（30 s）内被发现，而不是 120 s。
	//
	// 为什么和 kIdleTimeoutMs(120 s) 不冲突：两者管的事不同。
	// heartbeat 判"对面还活着吗"（协议层，必须自动回复，任何合规客户端都自动回 Pong）；
	// idle 判"这个活着的客户端还要不要用"（应用层，15 s 心跳却 120 s 不发请求是正常的：
	// agent 在想事情）。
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
	AGENTHOST_DBG("agenthost-dbg: ACCEPT peer=%d t=%d", p->id, (int)p_now_ms);
	p->ws = ws;
	p->accepted_ms = p_now_ms;
	p->last_rx_ms = p_now_ms;
	stat_peers_total++;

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
		stat_rejected_capacity++;
		stat_last_close_reason = p->close_reason;
		WARN_PRINT(vformat("agenthost: refusing peer %d, max_peers=%d reached.", p->id, (int)rpc::kMaxPeers));
		// WS 还没握手完成（CONNECTING），close() 会直接断开 TCP（wsl_peer.cpp:848-855），
		// 客户端会看到连接被拒，而不是"连上了但没人理"。
		p->ws->close(1008, p->close_reason);
		p->retired = true;
	}

	peers.push_back(p);
}

void WSServer::pump_peer(Peer *p_peer, uint64_t p_now_ms) {
	if (p_peer == nullptr || p_peer->ws.is_null()) {
		if (p_peer != nullptr) {
			retire_peer(p_peer);
		}
		return;
	}

	// poll() 是唯一推动 WebSocket 状态机的地方：它既驱动 HTTP 握手，
	// 也收发帧、处理 ping/pong 与关闭握手。
	p_peer->ws->poll();
	const WebSocketPeer::State state = p_peer->ws->get_ready_state();
	AGENTHOST_DBG("agenthost-dbg: peer=%d state=%d avail=%d handshaked=%d", p_peer->id, (int)state, p_peer->ws->get_available_packet_count(), (int)p_peer->handshaked);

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
			stat_handshake_timeouts++;
			p_peer->draining = true;
			p_peer->close_code = 1008;
			p_peer->close_reason = "ws handshake timeout";
			stat_last_close_reason = p_peer->close_reason;
			WARN_PRINT(vformat("agenthost: peer %d: websocket handshake exceeded %d ms; closing.",
					p_peer->id, (int)rpc::kHandshakeTimeoutMs));
			p_peer->ws->close(1008, p_peer->close_reason);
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
		stat_bytes_in += (uint64_t)size;
		frames_read++;

		if (!p_peer->ws->was_string_packet()) {
			// 二进制帧是「服务端 → 客户端」的旁路（docs/05-protocol.md §8）。
			// 客户端往上传二进制 M1 不支持：丢弃并计数，但不惩罚连接——
			// 断开反而会让一个写错方向的客户端反复重连。
			stat_dropped_binary++;
			continue;
		}

		// 必须立刻拷贝：buffer 在下一次 get_packet 后失效。
		const String text = String::utf8((const char *)buffer, size);
		if (text.is_empty() && size > 0) {
			// 不是合法 UTF-8。WebSocket 文本帧按规范必须是 UTF-8，
			// 发这种帧的客户端有 bug：计数后丢弃，不回包（回了它也读不懂）。
			stat_parse_errors++;
			continue;
		}
		stat_frames_in++;
	AGENTHOST_DBG("agenthost-dbg: peer=%d PACKET size=%d text=%s", p_peer->id, size, text.substr(0, 60));
		handle_text(p_peer, text);
	}

	// 读到过帧也不能豁免：见上面那条注释（否则等于给"发垃圾帧"留一个免死金牌）。
	// frames_read 只用于日志，不参与判定。
	if (!p_peer->handshaked &&
			p_now_ms - p_peer->accepted_ms >= (uint64_t)rpc::kHandshakeTimeoutMs) {
		stat_handshake_timeouts++;
		// 把"我们看到了什么"一起打出来：没有这几个数字，"没收到 hello" 无法区分
		// "客户端没发"、"我们没被调度"、"驱动没解出帧"——三种原因三种修法。
		// frames_read 是这一个连接本帧读到的包数，stat_frames_in 是全局累计；
		// 两者必须分开打，否则会读成"一帧都没收到"或"一直在收到"。
		WARN_PRINT(vformat("agenthost: peer %d sent no agent.hello within %d ms; closing. (polls=%d frames_read=%d frames_in=%d bytes_in=%d)",
				p_peer->id, (int)rpc::kHandshakeTimeoutMs, (int)stat_polls, frames_read, (int)stat_frames_in, (int)stat_bytes_in));
		close_peer(p_peer->id, 1008, "agent.hello timeout");
		return;
	}

	// 空闲超时。只对握过手的连接生效：未握手的由上面那条 5 s 握手超时管。
	if (!p_peer->draining && p_peer->handshaked &&
			p_now_ms - p_peer->last_rx_ms >= (uint64_t)rpc::kIdleTimeoutMs) {
		stat_idle_timeouts++;
		close_peer(p_peer->id, 1001, "idle timeout");
	}
}

// ---------------------------------------------------------------------------
// 消息处理
// ---------------------------------------------------------------------------

void WSServer::handle_text(Peer *p_peer, const String &p_text) {
	const io::ParsedFrame frame = io::decode_frame(p_text);

	if (frame.frame_failed) {
		if (frame.frame_error == rpc::ErrorCode::ParseError) {
			stat_parse_errors++;
		}
		// 整帧失败：id 一律 null（连 JSON 都解析不出来，无从知道 id）。
		send_variant(p_peer, io::encode_error(Variant(), frame.frame_error, frame.frame_error_data));
		return;
	}

	if (!frame.batch) {
		const Dictionary response = process_message(p_peer, frame.messages[0]);
		if (!response.is_empty()) {
			send_variant(p_peer, response);
		}
		flush_pending_close(p_peer);
		return;
	}

	// 批量：顺序处理（写操作有依赖），把非通知的响应收集成一个数组回。
	// 一个响应都没有 = 整批都是通知 → 按 JSON-RPC 规范不回包。
	Array responses;
	for (int i = 0; i < frame.messages.size(); i++) {
		// close_after_reply 时后面的消息一律不执行：
		// 已经判定这条连接违规，继续跑批量的剩余部分等于给了它额外的能力。
		if (p_peer->draining || p_peer->close_after_reply) {
			break;
		}
		const Dictionary response = process_message(p_peer, frame.messages[i]);
		if (!response.is_empty()) {
			responses.push_back(response);
		}
	}
	if (!responses.is_empty()) {
		send_variant(p_peer, responses);
	}
	flush_pending_close(p_peer);
}

void WSServer::flush_pending_close(Peer *p_peer) {
	if (p_peer == nullptr || !p_peer->close_after_reply || p_peer->draining) {
		return;
	}
	p_peer->close_after_reply = false;
	// 1008 = policy violation：协议层拒绝，不是网络错误。
	// 用 1008 而不是 1000，客户端才能区分「我违规了」和「正常再见」。
	close_peer(p_peer->id, 1008, "pre-handshake method");
}

Dictionary WSServer::process_message(Peer *p_peer, const io::ParsedMessage &p_msg) {
	AGENTHOST_DBG("agenthost-dbg: PM enter peer=%d kind=%d method=%s handler=%d", p_peer->id, (int)p_msg.kind, p_msg.method, handler == nullptr ? 0 : 1);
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
	if (!p_peer->handshaked && !is_hello) {
		stat_pre_handshake_violations++;
		// 通知按 JSON-RPC 规范不回包，但「违规」这个事实照样要断开。
		p_peer->close_after_reply = true;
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

	p_peer->requests++;

	// 把**原始** Dictionary 交给 dispatch：io 层不裁剪字段，
	// 客户端多带的东西由 dispatch 决定忽略还是用。
	const Dictionary response = handler->on_message(p_peer->id, p_msg.raw);

	// 握手成功的判据由 dispatch 给（它才知道版本兼容性、能力位协商的结果）。
	// 不能用 response.has("result") 判断：sink 接上之后 dispatch 走快路径自己
	// 经 sink 回包，给 io 的返回值是空 Dictionary，从返回值里根本看不到 result。
	// 早期就是这么写的，导致 handshaked 永远为 false、每条连接 5s 后被 1008 踢掉。
	if (is_hello) {
		p_peer->handshaked = handler->peer_handshaked(p_peer->id);
		AGENTHOST_DBG("agenthost-dbg: HELLO after on_message resp_empty=%d hs=%d", response.is_empty() ? 1 : 0, p_peer->handshaked ? 1 : 0);
	}
	return response;
}

// ---------------------------------------------------------------------------
// 发送
// ---------------------------------------------------------------------------

bool WSServer::send_json(Peer *p_peer, const String &p_json) {
	if (p_peer == nullptr || p_peer->ws.is_null()) {
		return false;
	}
	if (p_peer->ws->get_ready_state() != WebSocketPeer::STATE_OPEN) {
		// 已经关了或还在握手：丢掉而不是排队。排队会把"对方永远不会读"的数据
		// 攒在内存里，正是慢客户端问题的来源。
		return false;
	}
	if (p_peer->ws->get_current_outbound_buffered_amount() > kMaxOutboundBufferedBytes) {
		close_peer(p_peer->id, 1008, "client too slow");
		return false;
	}

	const Error err = p_peer->ws->send_text(p_json);
	if (err != OK) {
		// 发送失败基本等价于连接已坏，不能在这里重试（会无限循环）。
		close_peer(p_peer->id, 1011, "send failed");
		return false;
	}
	stat_frames_out++;
	stat_bytes_out += (uint64_t)p_json.length();
	return true;
}

bool WSServer::send_variant(Peer *p_peer, const Variant &p_value) {
	// JSON::stringify 默认 sort_keys=true：输出稳定，测试可以直接比字符串。
	const String json = JSON::stringify(p_value);
	return send_json(p_peer, json);
}

void WSServer::send_text(int p_peer_id, const String &p_json) {
	Peer *p = find_peer(p_peer_id);
	if (p == nullptr) {
		return;
	}
	send_json(p, p_json);
}

void WSServer::close_peer(int p_peer_id, int p_code, const String &p_reason) {
	Peer *p = find_peer(p_peer_id);
	if (p == nullptr || p->ws.is_null()) {
		return;
	}
	if (p->draining) {
		return; // 已经在关闭流程里，不要重复 close
	}
	p->draining = true;
	p->close_code = p_code;
	p->close_reason = p_reason;
	stat_last_close_reason = p_reason;
	// close() 只是把关闭帧排进队列（OPEN 态）或立刻断开（CONNECTING/CLOSED 态）。
	// 真正的 CLOSED 由下一次 poll() 推动，所以这里不能 delete、也不能回调 on_peer_gone。
	p->ws->close(p_code, p_reason);
}

int WSServer::peer_count() const {
	int count = 0;
	for (uint32_t i = 0; i < peers.size(); i++) {
		if (peers[i] != nullptr && !peers[i]->draining) {
			count++;
		}
	}
	return count;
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
	stats["peers_total"] = (int64_t)stat_peers_total;
	stats["frames_in"] = (int64_t)stat_frames_in;
	stats["frames_out"] = (int64_t)stat_frames_out;
	stats["bytes_in"] = (int64_t)stat_bytes_in;
	stats["bytes_out"] = (int64_t)stat_bytes_out;
	stats["parse_errors"] = (int64_t)stat_parse_errors;
	stats["dropped_binary"] = (int64_t)stat_dropped_binary;
	stats["rejected_capacity"] = (int64_t)stat_rejected_capacity;
	stats["handshake_timeouts"] = (int64_t)stat_handshake_timeouts;
	stats["pre_handshake_violations"] = (int64_t)stat_pre_handshake_violations;
	stats["idle_timeouts"] = (int64_t)stat_idle_timeouts;
	stats["last_poll_us"] = (int64_t)stat_last_poll_us;
	stats["polls"] = (int64_t)stat_polls;
	stats["last_close_reason"] = stat_last_close_reason;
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

WSServer::WSServer() = default;

WSServer::~WSServer() = default;

Error WSServer::listen(uint16_t p_port, const String &p_bind_address) {
	WARN_PRINT(vformat("agenthost: this build has the websocket module disabled; cannot listen on %s:%d.",
			p_bind_address, (int)p_port));
	return ERR_UNAVAILABLE;
}

void WSServer::stop() {}

bool WSServer::is_listening() const {
	return false;
}

int WSServer::get_local_port() const {
	return 0;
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
	return stats;
}

WSServer::Peer *WSServer::find_peer(int /*p_peer_id*/) const {
	return nullptr;
}

int WSServer::find_index(int /*p_peer_id*/) const {
	return -1;
}

void WSServer::accept_one(uint64_t /*p_now_ms*/) {}

void WSServer::pump_peer(Peer * /*p_peer*/, uint64_t /*p_now_ms*/) {}

void WSServer::handle_text(Peer * /*p_peer*/, const String & /*p_text*/) {}

Dictionary WSServer::process_message(Peer * /*p_peer*/, const io::ParsedMessage & /*p_msg*/) {
	return Dictionary();
}

void WSServer::flush_pending_close(Peer * /*p_peer*/) {}

bool WSServer::send_json(Peer * /*p_peer*/, const String & /*p_json*/) {
	return false;
}

bool WSServer::send_variant(Peer * /*p_peer*/, const Variant & /*p_value*/) {
	return false;
}

void WSServer::retire_peer(Peer * /*p_peer*/) {}

#endif // MODULE_WEBSOCKET_ENABLED

} // namespace agenthost
