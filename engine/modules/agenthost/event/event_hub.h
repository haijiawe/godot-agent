#pragma once

// 事件推送（M4）：采集 → 合并/限流 → 按订阅关系投递。
//
// 为什么是 Object 而不是普通 C++ 类：
//   采集端全部靠引擎信号（SceneTree::node_added、EditorSelection::selection_changed、
//   EditorFileSystem::resources_reload）。Object::connect() 的第二个参数是 Callable，
//   而 callable_mp() 的第一个参数必须是 Object*——也就是说，**信号的接收方必须是一个
//   Object**。若把 EventHub 做成普通类，就得额外写一个专门转发信号的 Object 适配层：
//   多一个对象、多一份生命周期要管，换不来任何好处。
//
//   但它**不进 ClassDB**（没有 GDCLASS / _bind_methods）：它不给 GDScript 用，也不该给。
//   代价是它只能由 AgentHost 用 memnew/memdelete 独占持有，绝不能被 Ref<> 引用。
//
// 线程模型：**只属于主线程**。所有信号都在主线程发，tick() 由 SceneTree 的
// process_frame 驱动，send_text() 在 io/ 里也只是入队。这里刻意不加锁——加了锁也挡不住
// Node* 在别的线程被改，反而会让人误以为它是线程安全的。
//
// 三条纪律（event/README.md）在本文件里的落点：
//   1. 可丢：_queue 上限 kMaxQueuedEvents，超了丢最旧并累加 dropped（get_stats 可见）。
//   2. 同帧合并：场景变更不逐条发，攒成计数器，tick() 里发一条带 change_count 的。
//   3. 不产生回包：发送的是 JSON-RPC notification（无 id），见 _flush()。
	//   4. 退出期例外：notify_shutting_down() 会同步把队列一次性刷完
	//      （tick() 不会再来，"留到下一帧"在那里等于"永远不发"）。

#include "core/object/object.h"
#include "core/object/object_id.h"
#include "core/string/string_name.h"
#include "core/string/ustring.h"
#include "core/templates/hash_map.h"
#include "core/templates/hash_set.h"
#include "core/templates/local_vector.h"
#include "core/templates/vector.h"
#include "core/variant/callable.h"
#include "core/variant/dictionary.h"
#include "core/variant/variant.h" // PackedStringArray（= Vector<String>，见 variant.h:88）

#include "protocol/rpc_seam.h"

#include <cstdint>

// 采集端回调的参数类型。这里只前向声明，真正的 include 全部关在
// event_hub.cpp 的 #ifdef TOOLS_ENABLED 里——头文件一旦 include 引擎场景/编辑器头，
// 任何用到 EventHub 的 TU 都会被拖进整套编辑器依赖，template 构建直接编不过。
class Node;

namespace agenthost {

class EventHub : public Object {
public:
	// 队列上限。512 是"够撑住一次单帧爆发、又不至于让一条慢客户端撑爆内存"的量级：
	// 一条事件 JSON 序列化后约 100–300 字节，512 条约 100 KB 上界。
	static constexpr int kMaxQueuedEvents = 512;

	// 每帧最多真正投递多少条。为什么要单独限流：队列是"这一帧攒下的量"，
	// 一帧里若爆发几百条（打开一个大场景），把它们全在这一帧 stringify + 入 io 队列
	// 会把主线程预算撑爆（docs/08：每帧 4000us）。超出的留到下一帧，
	// 队列上限兜底"客户端一直不读"的情况。
	static constexpr int kMaxFlushPerTick = 64;

	// editor.selection_changed 一次最多带多少个节点路径。
	// 全选 5000 个节点时把 5000 条路径塞进一条通知，会让"选一下"变成一次大传输；
	// 截断后由 count 字段说明总数，agent 需要全量时自己调工具读。
	static constexpr int kMaxSelectionNodes = 64;

	// scene.file_changed 每帧最多几条。批量 reimport 时 resources_reload 会一次给出
	// 几百个路径，逐条发等于用事件通道做全量同步；这里只给前 8 条，
	// 其余计入 get_stats()["file_events_suppressed"]——被抑制的条数不丢，可观测。
	static constexpr int kMaxFileEventsPerTick = 8;

	// editor.state_changed 的采样周期（帧）。
	// 主屏幕切换与运行状态在引擎里**没有信号**（EditorMainScreen 只是个 TabContainer，
	// 见 editor_main_screen.h:52-82），只能采样差分。60fps 下 15 帧 ≈ 250ms，
	// 足够"人眼还没反应过来"，又不至于每帧都去构造 PackedStringArray。
	static constexpr int kStateSampleIntervalTicks = 15;

	// agent.subscribe 的 min_interval_ms 上限。防止客户端传一个天文数字
	// 把自己的事件通道永久关掉（0 = 不限流，是默认）。
	static constexpr int kMaxMinIntervalMs = 60000;

	EventHub();
	~EventHub() override;

	EventHub(const EventHub &) = delete;
	EventHub &operator=(const EventHub &) = delete;

	// 注入出站口。与 Dispatcher 不同，这里**没有内联模式**：事件是单向推送，
	// 没有"另一侧"时直接丢弃即可（sink 为空 = 谁都发不出去，等同无人订阅）。
	void set_sink(RpcSink *p_sink);
	RpcSink *get_sink() const { return sink_; }

	// 订阅 / 退订 / 对端消失。
	//
	// p_min_interval_ms：同一 peer 的**同类事件**最小间隔（0 = 不限流）。
	// 语义是"这类事件在这个 peer 上最多多久一条"：限流发生在投递时，
	// 被限流挡下的事件对那个 peer 而言就是丢了（计入 rate_limited），
	// 因此 scene.changed 的 seq 会出现跳号——这正是 seq 存在的意义：
	// 让 agent 看出"我漏了"，然后做一次全量读。
	void subscribe(int p_peer_id, const Vector<String> &p_event_names, int p_min_interval_ms = 0);
	void unsubscribe(int p_peer_id, const Vector<String> &p_event_names);

	// peer 断开时调用。必须调，否则 int peer_id 被复用后：
	//   1) 新连接会继承旧连接的订阅（收到它没订阅的事件）；
	//   2) last_sent_msec 里的时间戳还在，新连接的第一批事件会被误限流。
	void peer_gone(int p_peer_id);

	// 发一条事件（不合并、不排队到下一帧——直接进本帧队列，本轮 tick 发出）。
	// 没有订阅者时是 O(1) 早退（见实现）。
	// p_data 只做浅拷贝引用（Dictionary 是引用计数），所以调用方不必担心拷贝成本；
	// 但也意味着**不要把随后会被改的 Dictionary 传进来又继续改**。
	void emit_event(const StringName &p_name, const Dictionary &p_data);

	// 每帧一次。三件事：惰性安装采集源、把攒下的合并态变成事件、按预算投递队列。
	// 由 AgentHost::_on_process_frame() 调用（在"是否监听"的早退之前——
	// 采集不该依赖有没有客户端连着，否则订阅发生前的历史就断了）。
	void tick();

	// --- 生命周期事件与日志（M4 补齐缺失的三条）---
	//
	// 这三条的"采集源"就是本模块自己，不依赖任何引擎信号，
	// 所以它们在**任何构建**（含 template）里都可用，也不需要 TOOLS_ENABLED 守卫。

	// 引擎可接工具调用。**进程生命周期内只发一次**。
	//
	// 但"只发一次"的实现有个必须说清的细节：如果没有订阅者，就**不置位**
	// （不把这次机会用掉）。理由是事件通道是"先连后订阅"的——AgentHost 在
	// SCENE 级就构造了，而第一条 WebSocket 连接可能晚几百毫秒才来。
	// 如果开局就置位，等于所有人都收不到这条事件，那它还不如不存在。
	//   代价：调用方应当在启动早期**每帧调一次**（幂等、无订阅者时是 O(1) 早退），
	//   直到 engine_ready_sent() 为真。之后不再调用即可。
	//   已知边界：如果 agent 在 ready 之后很久才连上来，它收不到这条（事件不重放）。
	//   要补这一点只能靠 agent 自己先调一次 hello/工具看引擎状态——协议里本来就有。
	void notify_engine_ready(const Dictionary &p_info);
	bool engine_ready_sent() const { return engine_ready_sent_; }

	// 即将退出。**必须同步把队列刷完**：tick() 不会再来一次了。
	// 无订阅者时立刻返回（退出期不做任何多余工作）。
	void notify_shutting_down();

	// 发一条 log 事件（由 event/engine_logger.cpp 的旁听器调用）。
	// 与其它事件一样走"无人订阅就 O(1) 早退"。
	void emit_log(const String &p_level, const String &p_text, bool p_truncated);

	// 自检用。键：installed / sources / available_events / unavailable_events /
	//     by_event / peers / subscriptions / queue_depth / max_queue / emitted /
	//     sent / dropped / rate_limited / merged / state_samples /
	//     file_events_suppressed / scene_seq / install_attempts / min_interval_cap_ms /
	//     engine_ready_sent / shutting_down_sent / log_attempts
	Dictionary get_stats() const;

	// 最近投递记录（环形，最多 kMaxRecentEvents 条，新的在末尾）。
	//
	// 为什么面板不复用"订阅"：订阅是给外部 peer 的，而且要过合流、限流、每帧
	// 64 条预算三道闸——面板想看的恰恰是**合并之前**的原始投递："这一帧到底
	// 产生了哪些事件"。所以这里在 _enqueue 里单独记一份，不参与出站决策。
	//
	// 每条只有一行摘要（brief），不是完整参数：面板是给人扫的，不是给机器解析的。
	Array get_recent_events(int p_max = 32) const;
	uint64_t recent_event_seq() const { return recent_event_seq_; }

	// 当前有几个 peer 订阅了这个事件（0 = 采集端可以直接跳过整条链路）。
	int subscriber_count(const StringName &p_name) const;

	// 这个事件在本进程里现在有没有可靠的采集源。
	// 订阅成功但返回 false 的事件**永远不会来**——dispatcher 把它放进
	// agent.subscribe 回包的 unavailable 里，免得 agent 等一个不存在的通知
	// （这比静默吞掉订阅诚实得多）。
	//
	// 2026-11-17 起协议里的 9 条事件全部有源（task.progress / task.finished
	// 由 event/task_queue.cpp 的帧切片任务队列提供），所以正常情况下
	// unavailable 应当是空数组。留着这个机制是因为"将来加一条事件名却忘了
	// 接源"是可预期的错误，那时它会把话说清楚。
	bool has_source(const StringName &p_name) const;

	static bool is_known_event(const String &p_name);
	// protocol.toml 里声明的 9 个事件名，顺序固定（与 [[event]] 的书写顺序一致）。
	static Vector<String> known_event_names();

private:
	// 采集源的三态。**关键是 FAILED 与 UNKNOWN 分开**：
	//   UNKNOWN = 宿主单例还没就绪（AgentHost 在 SCENE 级构造，编辑器单例更晚），
	//             下个周期再试；
	//   FAILED  = 信号不存在 / connect 失败，**永久**不可用，不再重试。
	// 混在一起会导致两种坏结果：要么"没就绪"被永久判死，要么"拼错的名字"每帧重试。
	enum SourceState {
		SOURCE_UNKNOWN = 0,
		SOURCE_OK,
		SOURCE_FAILED,
	};

	struct PeerSubscription {
		HashSet<String> events;
		int min_interval_ms = 0;
		// 事件名 → 上次投递给该 peer 的时刻（msec）。只对 min_interval_ms > 0 有意义，
		// 但一律记录：改小 min_interval_ms 之后立刻生效，不用等旧状态过期。
		HashMap<String, uint64_t> last_sent_msec;
	};

	struct QueuedEvent {
		String name;
		Dictionary data;
	};

	// 一条信号连接。为什么要自己记：EventHub 析构时若源对象还活着（SceneTree /
	// 编辑器单例都比 AgentHost 长寿），槽里残留的 Callable 会指向已释放对象。
	// Godot 的连接表靠 ObjectID 判活，行为依赖"目标已死"这一状态；显式断开更稳，
	// 也让"谁连了谁"在代码里一眼可查。
	struct Connection {
		ObjectID target_id;
		StringName signal;
		Callable callable;
	};

	void _install_sources();
	bool _connect_source(Object *p_target, const StringName &p_signal, const Callable &p_callable, SourceState &r_state);
	void _disconnect_all();

	SourceState _source_state(const StringName &p_name) const;

	// 场景变更的合并态。只统计"编辑中的场景"子树内的节点（见实现里的过滤）。
	void _note_scene_change(int p_added, int p_removed, int p_changed);

	bool _has_any_scene_pending() const { return pending_added_ > 0 || pending_removed_ > 0 || pending_changed_ > 0; }

	void _enqueue(const String &p_name, const Dictionary &p_data);

	// 面板要的一行摘要。放在这里而不是让面板自己遍历事件 payload：格式化规则
	// 与事件语义绑定（scene.changed 看计数、log 看文本），分散到 UI 里必然漂移。
	static String _brief_for(const String &p_name, const Dictionary &p_data);

	struct RecentEvent {
		String name;
		String brief;
		uint64_t msec = 0;
	};
	static constexpr int kMaxRecentEvents = 64;
	Vector<RecentEvent> recent_events_;
	uint64_t recent_event_seq_ = 0;
	// p_budget = 本次最多投递多少条。tick() 传 kMaxFlushPerTick（保护每帧预算），
	// notify_shutting_down() 传整个队列长度（必须在退出前发完，下一帧不会再来）。
	void _flush(int p_budget);

	// 订阅者计数表（事件名 → peer 数）的增删，与 peers_ 必须同步维护。
	// 有它之后 emit_event 的"无人订阅就早退"是 O(1) 而不是 O(peers)。
	void _bump_subscriber(const String &p_event, int p_delta);

	RpcSink *sink_ = nullptr;

	HashMap<int, PeerSubscription> peers_;
	HashMap<String, int> subscriber_count_;

	LocalVector<QueuedEvent> queue_;

	LocalVector<Connection> connections_;

	// 采集源状态：**每个信号一个**，不是每个事件一个。
	// 因为 scene.changed 需要三条信号同时可用，混成一个状态会出现
	// "第一条连上了就把状态置 OK，后两条再也不去连"这种半死状态。
	SourceState sig_node_added_ = SOURCE_UNKNOWN;
	SourceState sig_node_removed_ = SOURCE_UNKNOWN;
	SourceState sig_node_renamed_ = SOURCE_UNKNOWN;
	SourceState sig_scene_changed_ = SOURCE_UNKNOWN;
	SourceState sig_selection_ = SOURCE_UNKNOWN;
	SourceState sig_resources_reload_ = SOURCE_UNKNOWN;
	// 状态采样能不能跑（要看 EditorInterface 在不在），由第一次采样成功决定。
	SourceState source_editor_state_ = SOURCE_UNKNOWN;

	// 安装重试的冷却帧数。宿主单例没就绪时每帧重试是浪费（而且会不断走
	// get_singleton()），15 帧 ≈ 250ms 重试一次足够——编辑器初始化是秒级的事。
	int install_cooldown_ = 0;

	// 场景变更合并态（每帧清零）。
	int pending_added_ = 0;
	int pending_removed_ = 0;
	int pending_changed_ = 0;

	// scene.changed 的全局序号。单调增，只在真的排进队列时 +1。
	// 用途：agent 发现 seq 跳号就知道中间的事件被限流/丢弃过，该做全量读。
	uint64_t scene_seq_ = 0;

	// 生命周期事件是否已经发出。**只在真的 enqueue 成功时才置位**（见
	// notify_engine_ready 的注释：没有订阅者时把机会留着，而不是白白用掉）。
	bool engine_ready_sent_ = false;
	bool shutting_down_sent_ = false;

	// 进过 emit_log 的次数（含无人订阅而早退的）。与 by_event 配合能回答
	// "引擎一直在打日志，但 agent 一条都没收到"这种问题——那种情况下
	// attempts 会涨而 sent 不动。
	uint64_t log_attempts_ = 0;

	// 选择变更的待发快照。**存 String 而不是 Node\***：
	// selection_changed 是信号回调里读到的状态，读到就立刻转成路径字符串；
	// 攒到 tick() 再发。若存 Node*，节点可能在信号与本帧 tick 之间被删，
	// tick 时就踩悬空指针——这是本文件最需要小心的地方。
	Vector<String> pending_selection_paths_;
	int pending_selection_total_ = 0;
	bool selection_dirty_ = false;

	// 文件变更的待发路径（同样只存 String）。
	Vector<String> pending_file_paths_;

	// 编辑器状态采样。
	String state_signature_; // 上次观测到的状态指纹，用 JSON 串比较，避免逐字段比
	bool editor_state_dirty_ = false; // SceneTree::scene_changed 置位，强制下一轮立刻采样
	int ticks_since_state_sample_ = 0;

	// 计数（get_stats）。
	uint64_t emitted_total_ = 0;
	uint64_t sent_total_ = 0;
	uint64_t dropped_total_ = 0;
	uint64_t rate_limited_total_ = 0;
	uint64_t merged_total_ = 0;
	uint64_t state_samples_ = 0;
	uint64_t suppressed_file_events_ = 0;
	int install_attempts_ = 0;

#ifdef TOOLS_ENABLED
	// --- 信号回调（只有编辑器构建才有采集源）---
	void _on_node_added(Node *p_node);
	void _on_node_removed(Node *p_node);
	void _on_node_renamed(Node *p_node);
	void _on_selection_changed();
	void _on_scene_changed();
	void _on_resources_reload(const PackedStringArray &p_paths);

	// 节点是否在"当前编辑中的场景"子树里。
	bool _in_edited_scene(const Node *p_node) const;
	static Node *_edited_scene_root();
	static String _scene_relative_path(const Node *p_node);
	static String _main_screen_title();
	// 采一次 (open_scenes, main_screen, is_running)。失败（编辑器还没起来）返回 false。
	bool _sample_editor_state(Dictionary &r_state);
#endif
};

} // namespace agenthost