#pragma once

#include "core/string/ustring.h"
#include "core/templates/hash_map.h"
#include "core/templates/hash_set.h"
#include "core/templates/vector.h"
#include "core/variant/dictionary.h"
#include "core/variant/variant.h"

#include "dispatch/tool_registry.h"
#include "handle/handle_table.h"
#include "metrics/histogram.h"
#include "llm_protocol.h"
#include "protocol/rpc_seam.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>

namespace agenthost {

class EventHub;
class LlmStream;
class TaskQueue;

// 配额与限制的**默认值**。
//
// 这些数的唯一事实来源是 specs/capabilities.toml 的 [quotas]，目前还没有生成器
// 把它变成 C++ 常量（protocol.toml 已经由 tools/gen-protocol.py 覆盖）。
// 所以这里集中放一处、只在这里写一次，等生成器补上后整段替换掉。
// 注意：改这里必须同时改 specs，否则 docs 与行为会分叉。
struct DispatcherLimits {
	int max_pending_requests_per_peer = 256;
	int max_request_timeout_ms = 30000;
	int max_batch_size = 64;
	int max_tree_nodes_returned = 5000;
	int main_thread_budget_us_per_frame = 4000;
};

// 分发器：RpcHandler 的唯一实现。
//
// 线程模型（docs/04-architecture.md、docs/08-performance.md）：
//   - io/ 在 IO 线程把字节解析成 Dictionary，然后调 on_message()；
//   - on_message() **不执行任何引擎 API**，只做帧结构校验 + 入队；
//     结构错误立刻返回（这类错误不需要碰引擎状态）；
//   - 主线程每帧调 on_frame(budget)，按预算从队列取请求执行，
//     结果通过 RpcSink 发回。超预算的请求顺延到下一帧。
//
// 为什么必须这样：SceneTree / Node / EditorInterface 都只能在主线程碰。
// 如果 on_message 直接执行，那么"agent 读场景"就会从 IO 线程读
// 一个正在被主线程改的树 —— 这是数据竞争，不是概率问题而是时间问题。
//
// 例外：sink 为空时进入**内联模式**（on_message 直接执行并返回响应字典）。
// 这条路只给单测与 --headless 自检用，因为它绕过了线程边界；
// 生产路径一定先 set_sink()。
class Dispatcher : public RpcHandler {
public:
	Dispatcher();
	~Dispatcher() override;

	Dispatcher(const Dispatcher &) = delete;
	Dispatcher &operator=(const Dispatcher &) = delete;

	// 注入出站口。为空 = 内联模式（见类注释）。
	void set_sink(RpcSink *p_sink);
	RpcSink *get_sink() const { return sink_; }

	// 注入事件中枢（agent.subscribe / agent.unsubscribe 的落点）。
	//
	// 为什么是裸指针而不是由 Dispatcher 拥有：事件中枢要按帧 tick，而 tick 必须跟
	// "引擎还在跑"绑定（AgentHost::_on_process_frame），Dispatcher 不该知道帧的存在；
	// 反过来 Dispatcher 只是它的**注册入口**（谁订阅了什么）与 sink 转发者。
	// 所有权留在 runtime/（唯一知道构造/析构顺序的地方）。
	//
	// 不注入也能工作：此时两个订阅方法回 -32009，行为与 M1 一致
	// （单测里只测分发骨架，不该被迫造一个 EventHub）。
	void set_event_hub(EventHub *p_hub);
	EventHub *get_event_hub() const { return hub_; }

	// 撤销可用性的问询函数：返回 true = 现在真的能撤销。
	//
	// 为什么是函数指针而不是布尔：撤销栈是编辑器起来之后才存在的，而本模块在
	// SCENE 级初始化时就构造了。构造那一刻 EditorUndoRedoManager 还是 nullptr，
	// 把当时的结果缓存成布尔就是永久 false（实测踩过：写工具在 --agent-write
	// 下也全部不可见）。可见性判断发生在 tools.list / hello 时，那时编辑器已经在
	// 运行时，所以必须"每次判断都问当前真值"。
	//
	// 用裸函数指针 + void* 而不是 std::function：不需要堆分配、不需要捕获、
	// 也不让 dispatch/ 认识 UndoService 的完整类型（保持分层单向）。
	typedef bool (*UndoAvailabilityFn)(void *p_ctx);

	// 注入撤销通道（进程级单例，runtime 持有）。
	//
	// p_fn 为空表示"注入即视为可用"（测试与无撤销构建的简化路径）；p_ctx 原样
	// 回传给 p_fn。dispatch/ 不 include undo_seam.h，只认识一个指针、一个函数指针。
	void set_undo_service(UndoService *p_service, UndoAvailabilityFn p_fn = nullptr, void *p_ctx = nullptr);
	UndoService *get_undo_service() const { return undo_; }

	// 注入异步任务队列（runtime 持有，见 event/task_queue.h）。
	//
	// dispatch/ 只认识一个不透明指针：工具通过 ToolContext::tasks 提交任务，
	// 队列怎么推进、发什么事件由 event/ 决定。为空 = 本进程没有任务队列，
	// 工具必须退回同步执行（不能报 "queued" 却没人在推进）。
	//
	// 也用于 agent.stats 的 tasks.inflight：以前那里恒为 0 并注明
	// "M1 全是同步工具"，现在有真值可报。
	void set_task_queue(TaskQueue *p_queue);
	TaskQueue *get_task_queue() const { return tasks_; }

	// 当前撤销是否可用（每次调用都问 p_fn 的真值）。
	bool is_undo_available() const;

	// 传输层统计（连接数、帧数、IO 线程状态、队列深度……）的注入点。
	//
	// 为什么不让 dispatch/ 直接持有 WSServer：和 protocol/rpc_seam.h 同一个理由——
	// dispatch 与 io 各自可编译、可单独测试，任何一侧重写都不该拖动另一侧。
	// 为什么是"每次现取"而不是构造时拷一份数字：IO 线程状态和队列深度随时在变，
	// 报一份过期快照比不报更糟（agent 会按错的前提做判断）。
	// 线程约束：实现方（WSServer::get_stats）在 IO 线程模式下只读原子量，
	// 因此本函数主线程与 IO 线程都可安全调用。
	typedef Dictionary (*TransportStatsFn)(void *p_ctx);
	void set_transport_stats(TransportStatsFn p_fn, void *p_ctx = nullptr);
	Dictionary transport_stats() const; // 未注入时返回空 Dictionary

	// 事件中枢统计的**跨线程镜像**（已经是 JSON 原文）。
	//
	// 主线程每 ~30 帧刷一次，IO 线程上的 agent.stats 快路径直接把它贴进响应。
	// 返回 std::string 而不是 String：String 是引用计数的，在 IO 线程上析构要碰
	// Variant 的原子引用计数，而本模块的规矩是"快照里绝不放 String"
	// （见 _fast_remove_snapshot 的注释）。
	std::string events_stats_json() const;

	ToolRegistry &registry() { return registry_; }
	const ToolRegistry &registry() const { return registry_; }

	HandleTable &handles() { return handles_; }
	const HandleTable &handles() const { return handles_; }

	// 启动层能力位上限（docs/07-safety-undo.md 的两层授予模型）。
	// 默认是 read-only 档：即使控制面申请更多，也超不过这里的集合。
	void set_launch_capabilities(const HashSet<String> &p_capabilities);
	void set_read_only_launch(); // 等价于 set_launch_capabilities(7 个 *.read + editor.ui.read)
	void set_editor_launch(); // 只读 7 个 + 写入 8 个（specs/capabilities.toml [profiles.editor]）

	// 危险档（--agent-allow-danger）：只读 7 + 写入 8 + 危险 8 + 反射创建 1，
	// 去重后 23 个（fs.write 同时出现在写入组和危险组；engine.reflect.create
	// 只实例化不执行方法，刻意分级进危险档，见 dispatcher.cpp 的
	// kReflectCreateCapabilities 注释）。
	void set_danger_launch();

	// 通配档（--agent-allow-all）：只放一个 "*"，任何能力位都通过。
	//
	// 为什么它必须存在：能力位是"策略上限"，一旦拼错一个名字（scene.writ 少个 e），
	// 只会得到一条 -32003 而不是"少了一个能力位"。测试与 CI 要的是"这条通路本身
	// 能不能跑通"，不该被策略层拼写挡住，所以给一个显式的、写死只能由启动参数
	// 放开的全通档。生产别用：它会让拼错的能力位也静默通过。
	void set_full_launch();

	// 只读启动档的 7 个能力位，顺序固定，便于日志比对。
	static const char *const *read_only_capabilities(int &r_count);
	// 编辑器档**额外**授予的 8 个写入能力位（不含只读那 7 个）。
	static const char *const *editor_write_capabilities(int &r_count);
	// 危险档**额外**授予的 8 个危险能力位（不含只读与写入）。
	static const char *const *danger_capabilities(int &r_count);

	// --- RpcHandler 实现 ---
	Dictionary on_message(int p_peer_id, const Dictionary &p_msg) override;
	void on_peer_gone(int p_peer_id) override;
	uint64_t on_frame(uint64_t p_budget_us) override;
	bool peer_handshaked(int p_peer_id) const override;

	// 自检与 agent.stats 用。
	int session_count() const { return sessions_.size(); }
	int queued_count() const { return int(queue_.size()) - queue_head_; }

	// 面板（ui/agent_dock.cpp）要的两个上限数字：注册表里一共登记了多少工具、
	// 启动档给了多少能力位。两者都与"某个会话当下能看见多少"无关——前者是
	// 编译期事实，后者由启动参数决定。会话级的可见数量只有 tools.list 才知道，
	// 面板不重复算一遍，免得两个地方各有一套过滤逻辑。
	int tool_count() const { return registry_.size(); }
	int launch_capability_count() const { return int(launch_capabilities_.size()); }

	// 最近调用记录（环形，最多 kMaxRecentCalls 条，新的在末尾）。
	//
	// 为什么不从已有的统计里推：直方图只有分布，回答"刚才那三次为什么失败"
	// 必须看到**逐条**的工具名、结果码与耗时。这份记录只在主线程写
	// （_execute_inner 唯一一处），读者也是主线程上的编辑器面板，所以不加锁——
	// 与 events_stats_json_ 那种"IO 线程要读"的场景是两回事。
	//
	// 返回 Array[Dictionary]，键：method / tool / ok / code / message / ms。
	Array get_recent_calls(int p_max = 32) const;
	// 累计记录条数。面板用它判断"这一帧有没有新增"，比比较整个数组便宜。
	uint64_t recent_call_seq() const { return recent_call_seq_; }

	// --- 引擎内 LLM 循环（编辑器面板与 agent.llm.* 共用同一条通路）---
	//
	// 为什么循环住在 dispatch/ 而不是 llm/：执行工具要 _method_tools_call、要
	// Session（能力位快照、确认门按 peer 记账），这些只有这里才拿得到。llm/ 里
	// 只有两件纯事：怎么发一次 HTTPS/SSE 请求（llm_stream）、怎么把对话拼成
	// 请求体、把流式分片拼成工具调用（llm_protocol）。
	//
	// 为什么每帧推进而不是阻塞调用：一次模型调用几秒到几十秒，在主线程上阻塞
	// 会把编辑器冻住——与本模块"主线程不许阻塞"的一贯口径冲突。llm_start()
	// 立刻返回 run_id，之后每帧 llm_tick() 推一步，进展用 llm_snapshot() 查。
	//
	// 面板发起时 peer 用 kPanelPeerId：编辑器里的人是操作者本人，不受某个会话
	// 的能力位限制；但**要** allow_danger 才会执行 T3 工具与危险命令。
	static constexpr int kPanelPeerId = -1;

	void set_llm_config(const LlmConfig &p_config);
	const LlmConfig &get_llm_config() const { return llm_config_; }

	// 起一轮任务。返回 {ok:true, run_id, max_steps} 或
	// {ok:false, code, message, data}——后者由 RPC 层直接转成错误回包。
	Dictionary llm_start(const String &p_prompt, int p_peer_id, bool p_allow_danger, int p_max_steps = 0);
	void llm_cancel();
	bool llm_running() const { return llm_running_; }
	void llm_tick();
	// 快照（给面板与 agent.llm.state）。**不含 api_key**，只报 api_key_set。
	Dictionary llm_snapshot(int p_limit = 40) const;
	// 配置被 agent.llm.config 或面板改过、需要落盘时返回 true 并把新配置
	// 拷进 r_out（同时清掉脏标记）。落盘不进这里：dispatch/ 的 forbidden 里有
	// editor，而配置住在 EditorSettings 里，得由 runtime 去写。
	bool take_llm_config_save(LlmConfig &r_out);

	uint64_t requests_total() const { return requests_total_.load(std::memory_order_relaxed); }
	uint64_t errors_total() const { return errors_total_.load(std::memory_order_relaxed); }

	const DispatcherLimits &limits() const { return limits_; }

	// --- 线程无关方法的快路径（M4，docs/04-architecture.md §3）---
	//
	// 背景（实测）：RTT p50 7.482 ms，而引擎真正在工具上只花 31 µs —— 99% 的时间
	// 花在"等主线程下一次 poll"，也就是等一帧。headless 下 add_frame_delay() 每帧
	// 无条件睡 low_processor_mode_sleep_usec，所以**在主线程上再怎么优化代码都到不了
	// p50 ≤ 3 ms**；唯一出路是让不碰引擎状态的方法根本不用回主线程。
	//
	// 哪些方法可以：只读本进程内存、且不碰任何 SceneTree / Node / EditorInterface 的。
	// 目前只有三个 —— agent.stats、tools.list、tools.schema（specs/protocol.toml 里
	// thread = "any" 的那三条）。tools.call 一律不行：工具函数直接改引擎状态。
	//
	// 这个判断必须和 specs 一致。它不在生成物里（[[method]] 的 name 才生成常量），
	// 所以这里手写一份、specs 里写一份，改任一处必须同改另一处。
	bool is_thread_agnostic_method(const String &p_method) const;

	// thread = "any" 的方法名表（含个数出参）。
	//
	// 暴露成静态函数而不是让调用方硬编码三处字符串比较：测试要能断言
	// "specs 里标 any 的方法 == C++ 认 any 的方法"，否则两边一漂就没人知道
	// （漂的后果是某条方法永远走不到快路径，性能指标悄悄退化）。
	static const char *const *thread_agnostic_methods(int &r_count);

	// 当前存着几份快照。给 agent.stats 的诊断字段用：快照数为 0 而 peers 大于 0，
	// 说明握手之后快照没建成（曾经真的发生过：构造期建快照，那时编辑器还没起来）。
	int fast_snapshot_count() const;

	// 在**调用方线程**上直接处理一条线程无关请求。
	//
	// 返回 true：已经完整处理，p_json_out 是整条响应帧的 JSON 文本，调用方只需要
	// 原样发出去（不需要也不应该再交给 on_message）。
	// 返回 false：不归我管（不是 thread=any 的方法 / 会话没握手 / 快照还没就绪 /
	// 参数结构不对），调用方按原路交给主线程的 on_message。
	//
	// 为什么是这个形状（而不是让 io/ 直接调 _method_*）：io/ 属于另一个单元、
	// 也不该认识 dispatch 的私有方法。io/ 只需要在把帧 push 进主线程 MessageQueue
	// 之前问一句 "这条你能就地处理吗"，两句 if 就接上了（见交付报告里的补丁）。
	//
	// 线程安全：本函数可在任意线程调用。它不碰 Variant 引用计数（快照里全是
	// std::string），只读原子计数器，唯一共享状态是一把短锁保护的快照指针表。
	bool try_handle_off_main_thread(int p_peer_id, const Dictionary &p_msg, String &p_json_out);

	// 指标（agent.stats 与 engine.stats 用）。返回三个直方图的分位数。
	//
	// 放在 Dispatcher 而不是让 runtime 直接读 Histogram：分位数的桶边界语义只有
	// 这里最清楚（每个直方图采样的东西不同，见成员注释），外泄成裸直方图会让
	// 调用方误把 frame_budget 的 p99 当成"单次请求的 p99"。
	Dictionary get_metrics() const;

	// 清空三份延迟直方图，给基准与排障要"干净窗口"用。计数（requests_total /
	// errors_total）不清：那是生命周期累计值，清了会让外部对账断掉。
	// 只允许主线程调用；engine.stats(reset=true) 是唯一入口。
	void reset_metrics();

private:
	struct Session {
		int peer_id = 0;
		String session_id;
		HashSet<String> capabilities;
		bool handshaked = false;
		int pending = 0;
	};

	struct Queued {
		int peer_id = 0;
		Dictionary msg;
	};

	// 一次方法调用的结果。用它而不是一串出参，是为了让 _route() 只有一处返回点。
	struct CallResult {
		bool ok = true;
		Variant value;
		rpc::ErrorCode error = rpc::ErrorCode::InternalError;
		String message;
		Dictionary data;

		// 二进制旁路：非空时，这条响应之后还要发这些字节（由 io 按 §8 切片）。
		// 只有 tools.call 且请求带 blob=true、结果 base64 解码后超过阈值时才会填。
		Vector<uint8_t> binary;
		uint64_t binary_stream_id = 0;

		// 回完这条响应之后是否断开，以及断开用的 WebSocket 关闭码/原因。
		// 关闭码必须是 RFC6455 的 1000-4999 段：1008 策略违规、1002 协议错误。
		// 这三个字段一起才构成"先回包后关闭"这个动作，缺一个就会退化成静默断连。
		bool close_after = false;
		int close_code = 1000;
		String close_reason;
	};

	// on_frame / 内联模式共用的执行入口。
	struct ExecOut {
		Dictionary response; // 空 = 不回包（通知，或已交给 sink）
		bool close_after = false;
		int close_code = 1000;
		String close_reason;
		// 与 CallResult 同义：非空表示响应之后还有二进制帧要发。
		Vector<uint8_t> binary;
		uint64_t binary_stream_id = 0;
	};

	// 进度回调的"路由"：进度是**属于某一条请求**的，而 ToolContext 里的回调
	// 没有对象身份，所以把 (dispatcher, peer, 请求 id) 打包成一个栈上对象，
	// 由 _method_tools_call 里活一次、工具执行期间一直有效。
	//
	// 为什么用栈上对象而不是 Dispatcher 的成员：同一条连接上如果将来有重入
	// （工具内部再走一次分发），成员会被覆盖，栈上对象天然按调用嵌套。
	struct ProgressRoute {
		Dispatcher *dispatcher = nullptr;
		int peer_id = 0;
		Variant request_id;
	};

	// 中断信号的路由（与 ProgressRoute 同形状、同一个理由：栈上对象，按嵌套隔离）。
	//
	// p_deadline_us == 0 表示没有超时（只有 $/cancel 那条路会置位），
	// 非 0 表示过了这个 steady 时钟微秒数就算超时。
	//
	// 这里**同时**承载两个信号，因为它们对工具来说是同一件事（"该停了"）：
	// 超时到点，和对端发来 $/cancel。分开两个查询会让工具写两遍检查。
	struct CancelCtx {
		const Dispatcher *dispatcher = nullptr;
		uint64_t deadline_us = 0;
	};

	// ToolContext::CancelFn 的适配器：把 void* 还原成 CancelCtx。
	static bool _cancel_trampoline(void *p_ctx);

	// --- 确认门（specs/capabilities.toml [confirmation]，code -32012）---
	//
	// 一张待确认的动作。工具**不生成 token**，它只回一句人能读的动作描述
	// （error_data["confirm_request"]）；签发是 dispatcher 的事，因为只有
	// dispatcher 知道"这条连接是谁"（peer_id），也只有它能在下一次请求里
	// 把 token 认回来。
	//
	// 为什么要绑 args_hash：token 是"我同意做这件事"的凭证，不是"我同意这个工具"
	// 的凭证。只绑工具名的话，同一个 token 能把"删 1 个节点"升级成"删 100 个"——
	// agent 先申请一次小操作拿到 token，再拿它重发一次大操作就绕过了确认。
	// 绑上"剥离 confirm 之后的参数指纹"，改任何一个参数都会变成 args_changed。
	//
	// 为什么是一次性：确认的语义是"这一次"，不是"这个工具以后都行"。
	// 不消耗的话，同一条请求重复发 N 次就是删 N 次——尤其是网络重试
	// （超时重连、客户端自动重发），重放即双删。
	struct PendingConfirm {
		int peer_id = 0;
		String tool;
		uint32_t args_hash = 0;
		uint64_t expires_at_ms = 0;
		// 单调递增序号，只给"超上限时丢最旧"用。不依赖 HashMap 的遍历顺序：
		// HashMap 的顺序由哈希值与扩容历史决定，看起来"第一个"未必是最旧的。
		uint64_t seq = 0;
		// 人能读的动作描述，失败重签时原样带回（否则客户端会拿到一个
		// 描述为空的确认请求，等于让它盲签）。
		String action;
	};

	// 清掉过期的待确认项，并在超过上限时按 seq 丢最旧的几个。
	//
	// 不另起定时器：确认门在整条数据通路上只出现在"签发"与"校验"两个时刻，
	// 在这两处顺手扫一遍就够——一张最多 256 条的表，扫一遍是微秒级。
	// 起定时器反而要处理"定时器在主线程还是 IO 线程"这个新问题。
	void _sweep_confirms(uint64_t p_now_ms);

	// 签发一个 token 并登记。返回 32 个 hex 字符。
	String _issue_confirm(int p_peer_id, const String &p_tool, const Dictionary &p_args, const String &p_action);

	// 参数指纹：剥离 confirm 之后的参数（这里传的是**校验并填好默认值之后**的
	// filled，不是原始 args）。
	//
	// 为什么用 filled 而不是原始 args：Dictionary 保持插入顺序，客户端两次
	// 序列化同一个对象时键序可能不同（尤其是它自己重新构造了一遍参数）。
	// filled 由 validate_args 按工具声明顺序生成，与客户端怎么写无关，
	// 因此同一个逻辑请求的指纹是稳定的。
	uint32_t _args_hash(const Dictionary &p_args) const;

	// 造一条 -32012 的响应。p_reason 为空 = 首次签发（没有 reason 键）。
	//
	// p_extra 是工具自己给的 error_data（例：risk / risk_why / fix /
	// destructive_reason）。它必须并进来：签发被丢掉的话，客户端拿到 token
	// 却不知道自己在确认什么，只剩一句"xxx 需要确认"——那和没有确认门一样。
	// 合并顺序是"工具的先、dispatcher 的后"，authoritative 的键（tool/action/
	// confirm_token/expires_in_ms/reason）不可能被工具覆盖。
	CallResult _confirm_required(const String &p_tool, const String &p_action, const String &p_token,
			const char *p_reason, const Dictionary &p_extra = Dictionary()) const;

	// 待确认的动作表：token → 动作。键是 32 hex 字符串。
	HashMap<String, PendingConfirm> pending_confirms_;
	// 签发序号（见 PendingConfirm::seq）。
	uint64_t confirm_seq_ = 0;

	// --- 线程无关快路径的内部实现（定义在 dispatcher_fastpath.cpp）---
	//
	// FastSnapshot 只前置声明：它的定义里全是 std::string / std::vector，
	// 而这个头文件被 tools/ 和 runtime/ 大量 include，不该把 <string> 的
	// 模板实例化拖进每一个编译单元。析构函数因此必须定义在 .cpp 里
	// （见 dispatcher_fastpath.cpp 结尾）。
	struct FastSnapshot;

	// 重建某个 peer 的快照（主线程，握手成功后 / 可见性变化后）。
	//
	// 实现在 dispatcher.cpp 而不是 fastpath.cpp：它要用 _tool_entry() 与
	// build_tool_schema() 这两个"造 Variant"的东西，而造 Variant 必须在主线程、
	// 也必须在能看到那些 helper 的编译单元里。渲染成 JSON 文本之后才交给
	// fastpath 的存储（_fast_install_snapshot），这样跨线程那份数据里
	// 一个 Variant / String 都没有。
	void _rebuild_fast_snapshot(int p_peer_id);
	void _rebuild_all_fast_snapshots();

	// 以下两个由 dispatcher_fastpath.cpp 实现：纯粹的"存/删 std::string"。
	void _fast_install_snapshot(int p_peer_id, const String &p_session_id, const String &p_etag,
			int p_tool_count, const Vector<String> &p_names, const Vector<String> &p_entries,
			const Vector<String> &p_schemas);
	void _fast_remove_snapshot(int p_peer_id);

	// 快照表的短锁。只保护"取指针"这一件事，渲染与拼接全在锁外做。
	// 用锁而不是完全无锁：条目是 std::shared_ptr<const FastSnapshot>，拷贝 shared_ptr
	// 就已经是原子操作，但 HashMap 本身不是；而这张表的写（握手/断连/可见性变化）
	// 每秒最多几次，读（每条 thread=any 请求）也都是短临界区。
	mutable std::mutex fast_mutex_;
	HashMap<int, std::shared_ptr<const FastSnapshot>> fast_snapshots_;

	// 上一次观察到的撤销可用性。可见性是第二道门槛，它一变快照就过期，
	// 所以在 on_frame 里比对（每帧一次，成本是一个函数指针调用）。
	bool fast_last_undo_available_ = false;

	// 快照要读的会话级计数镜像（主线程刷新，任意线程读）。
	// 更新点在 on_frame 末尾 / on_message / on_peer_gone —— 也就是说最多滞后一帧，
	// 这与"agent.stats 本来就反映抓取瞬间"的语义一致（要绝对精确就得回主线程，
	// 那正好丢掉快路径的全部收益）。
	std::atomic<int> stat_handles_{ 0 };
	std::atomic<int> stat_leases_{ 0 };
	std::atomic<int> stat_peers_{ 0 };
	std::atomic<int> stat_queued_{ 0 };
	void _refresh_stat_mirrors();
	// 事件统计的文本镜像（见 events_stats_json）。每 ~30 帧真刷一次。
	void _refresh_events_stats();

	// 当前这条请求是否被 $/cancel 要求中断（只对"正在跑的那条"有意义）。
	// 主线程写（_method_cancel），工具执行期间读。
	std::atomic<bool> cancel_requested_{ false };

	Session &_session(int p_peer_id);
	void _drop_session(int p_peer_id);

	bool _check_frame(const Dictionary &p_msg, String &r_method, Variant &r_id, bool &r_has_id,
			rpc::ErrorCode &r_error, String &r_message, Dictionary &r_data) const;

	ExecOut _execute(int p_peer_id, const Dictionary &p_msg);
	// _execute 的实际实现。外层只做计时，这样"给每条请求记一次延迟"只有一个
	// 采样点，不会因为 _execute 里有多条 return 而漏记。
	ExecOut _execute_inner(int p_peer_id, const Dictionary &p_msg);

	// 队头积压到阈值后整体前移，避免每条请求都 O(n) 搬移。
	void _compact_queue();

	// p_request_id / p_has_request_id：这条请求在**客户端侧的 id**。进度通知必须
	// 带上它（客户端才知道是哪条请求的进度），而 _route 自己从 msg 里拿不到——
	// _execute_inner 已经把它们解出来了，显式传参比让下游回头去猜干净。
	// 通知帧（无 id）传 p_has_request_id = false，此时任何进度都无处归属、不发。
	CallResult _route(Session &r_session, const String &p_method, const Dictionary &p_params,
			const Variant &p_request_id, bool p_has_request_id);

	CallResult _method_hello(Session &r_session, const Dictionary &p_params);
	CallResult _method_tools_list(const Session &r_session, const Dictionary &p_params) const;
	CallResult _method_tools_schema(const Session &r_session, const Dictionary &p_params) const;
	CallResult _method_tools_call(Session &r_session, const Dictionary &p_params,
			const Variant &p_request_id, bool p_has_request_id);
	CallResult _method_tools_batch(Session &r_session, const Dictionary &p_params,
			const Variant &p_request_id, bool p_has_request_id);
	CallResult _method_stats(const Session &r_session, const Dictionary &p_params) const;

	// 事件订阅（M4）。两者都是幂等的：
	//   - 重复订阅同一事件不会让订阅者计数涨两次；
	//   - 退订没订阅过的事件不算错误（agent 重连后做"先退订再订阅"是常规动作）。
	// 回包的 subscribed 只列**真的生效**的事件名，另外给 unavailable 列出
	// "订阅成功但本进程没有采集源"的那些——让 agent 立刻知道哪条通知永远不会来。
	CallResult _method_agent_subscribe(Session &r_session, const Dictionary &p_params);
	CallResult _method_agent_unsubscribe(Session &r_session, const Dictionary &p_params);

	// subscribe/unsubscribe 共用的前置检查：hub 是否注入、events 能否解析、
	// min_interval_ms 是否合法（并夹到 hub 的上限）。false 表示 r_error 已填好、
	// 调用方直接 return。抽出来是因为两个方法各写一遍会让 dispatcher.cpp 膨胀
	// （它有 1500 行软上限，见 tools/check-layout.py 规则 7）。
	bool _prepare_event_call(const Dictionary &p_params, Vector<String> &r_names, Vector<String> &r_invalid,
			int &r_min_interval_ms, CallResult &r_error) const;

	// 两个方法共用的回包构造（subscribed / unavailable / ignored / min_interval_ms）。
	// p_mark_sources 只对订阅有意义：退订不需要也不该报"这条通知不会来"。
	Dictionary _event_reply(const Vector<String> &p_names, const Vector<String> &p_invalid,
			bool p_mark_sources, int p_min_interval_ms, bool p_with_interval) const;

	// $/cancel：取消一条**还没开始执行**的请求。正在执行的取消不了（见实现里的注释）。
	CallResult _method_cancel(Session &r_session, const Dictionary &p_params);

	// agent.llm.*：四个方法都是一层薄壳，真正干活的是上面那组 llm_*（面板与
	// 客户端走同一条路，否则"面板能跑、客户端跑不通"这类不对称迟早出现）。
	CallResult _method_llm_config(Session &r_session, const Dictionary &p_params);
	CallResult _method_llm_start(Session &r_session, const Dictionary &p_params);
	CallResult _method_llm_state(Session &r_session, const Dictionary &p_params) const;
	CallResult _method_llm_cancel(Session &r_session, const Dictionary &p_params);

	// 发一条 $/progress 通知帧（JSON-RPC notification，不带 id）。
	// p_total <= 0 表示总量未知，线上整键省略 total。
	void _send_progress(int p_peer_id, const Variant &p_request_id, int p_done, int p_total, const char *p_phase);

	// ToolContext::ProgressFn 的适配器：把 void* 还原成 ProgressRoute。
	static void _progress_trampoline(void *p_ctx, int p_done, int p_total, const char *p_phase);

	bool _is_visible(const Session &r_session, const ToolDef &p_def) const;

	// 可见工具集合的指纹。能力位变化会改变它（工具集不同），
	// 所以 etag 不能只算"注册表版本"。
	String _visible_etag(const Session &r_session) const;

	Dictionary _limits_dict() const;

	static Dictionary _result(const Variant &p_id, const Variant &p_value);
	static Dictionary _error(const Variant &p_id, rpc::ErrorCode p_code, const String &p_message, const Dictionary &p_data);

	// 先把文本回包发出去，再发二进制旁路（JSON 先到，客户端才知道去哪个 stream 取）。
	void _send_exec_out(int p_peer_id, const ExecOut &p_out);

	RpcSink *sink_ = nullptr;
	// 二进制旁路流 id：单调递增，进程内唯一（客户端按连接 + id 聚合）。
	uint64_t next_binary_stream_ = 1;
	// 事件中枢（不拥有，见 set_event_hub 的注释）。为空 = 事件功能未启用。
	EventHub *hub_ = nullptr;
	UndoService *undo_ = nullptr;
	// 异步任务队列（不拥有，见 set_task_queue 的注释）。
	TaskQueue *tasks_ = nullptr;
	// 撤销可用性的问询函数与上下文（见 set_undo_service 的注释）。
	// 不可用（或 undo_ 为空）时，所有 ToolDef::undo == true 的工具从 tools.list 里消失。
	UndoAvailabilityFn undo_available_fn_ = nullptr;
	void *undo_available_ctx_ = nullptr;

	// 传输层统计的注入（见 set_transport_stats）。
	TransportStatsFn transport_stats_fn_ = nullptr;
	void *transport_stats_ctx_ = nullptr;

	// 事件统计镜像（见 events_stats_json）。std::mutex + std::string 与
	// fast_snapshots_ 同一套理由：两者都可能被 IO 线程读。
	mutable std::mutex events_stats_mutex_;
	std::string events_stats_json_;
	uint64_t events_stats_tick_ = 0;

	// 最近调用（环形）。与 EventHub::recent_ 同一手法：定长、追加 O(1)、
	// 满了 remove_at(0) 搬 64 个结构——比维护 head 索引简单，也不会出现
	// "索引绕回之后忘记模"这类错误。
	struct RecentCall {
		String method;
		String tool; // tools.call 时为被调工具名，其它方法为空
		bool ok = true;
		int code = 0;
		String message;
		uint64_t usec = 0;
		uint64_t msec = 0; // 记录时刻（OS::get_ticks_msec），面板用来排版时间
	};
	static constexpr int kMaxRecentCalls = 64;
	Vector<RecentCall> recent_calls_;
	uint64_t recent_call_seq_ = 0;
	void _record_call(const String &p_method, const String &p_tool, const CallResult &p_cr, uint64_t p_usec);

	ToolRegistry registry_;
	HandleTable handles_;
	DispatcherLimits limits_;

	HashMap<int, Session> sessions_;
	LocalVector<Queued> queue_;
	int queue_head_ = 0;

	// 当前正在执行的那条请求（单线程泵里最多一条，所以是三个标量而不是一张表）。
	//
	// $/cancel 必须能区分"还在队列里"（能取消）和"已经在跑"（取消不了，老实回
	// already_running）。队列里有没有它本来就查得到，跑没跑过查不到——这就是这份
	// 记录存在的唯一理由。它只在 _execute_inner 里做一次保存/恢复，
	// 不参与任何调度决策，因此 io 将来搬到独立线程时，只要 _execute 仍然在同一个
	// 线程上串行执行，这里就不需要加锁。
	bool in_flight_active_ = false;
	Variant in_flight_id_;
	int in_flight_peer_ = -1;

	HashSet<String> launch_capabilities_;

	// --- 引擎内 LLM 循环的状态 ---
	//
	// 全部只在主线程读写（llm_tick 由 on_frame 调、llm_start 由 on_message 调）。
	// llm_stream_ 是裸指针 + memnew/memdelete：它内部持有 Ref<HTTPClient>，
	// 不是一个需要引用计数的对象，用 Ref 包一层只会让"什么时候真正断开连接"
	// 变得不好推理。
	LlmConfig llm_config_;
	LlmStream *llm_stream_ = nullptr;
	LlmToolCallAccumulator llm_calls_;
	bool llm_running_ = false;
	bool llm_allow_danger_ = false;
	int llm_step_ = 0;
	int llm_max_steps_ = 12;
	uint64_t llm_run_seq_ = 0;
	String llm_run_id_;
	String llm_partial_text_;
	String llm_final_text_;
	String llm_error_;
	Array llm_messages_; // OpenAI 形状：{role, content, tool_calls?, tool_call_id?}
	Array llm_transcript_; // 面板与 state 共用的记录：{kind, text, ms}
	int llm_prompt_tokens_ = 0;
	int llm_completion_tokens_ = 0;
	// 本轮发给模型的图片张数（agent.llm.state 的 images_sent）。独立于模型
	// 自述，用来证明"图真的进了请求体"。
	int llm_images_sent_ = 0;
	// 当前模型步已经排队要发的图片张数。每个 _llm_begin_turn 清零；
	// 与 llm_images_sent_ 的区别是后者是整轮累计，前者只用于预算判断。
	int llm_images_this_turn_ = 0;
	// 发起者的能力位快照。**必须拷贝**：Session 会在客户端断线时从 sessions_ 里
	// 消失，而一轮任务可以比那条连接活得久。拷贝之后工具调用按"发起那一刻
	// 它能做什么"执行，语义也更正确（跑到一半改权限不该中途变卦）。
	Session llm_session_;
	// 配置脏标记：agent.llm.config 改了就置位，take_llm_config_save 取走时清。
	// 分两个是因为 api_key 要单独判断——它每次落盘都会把明文写进 EditorSettings，
	// 而 endpoint/model 之类改了不涉及这个动作。
	bool llm_config_dirty_ = false;
	bool llm_config_key_dirty_ = false;
	// 模型看到的名字（下划线）→ 真实工具名。**必须建表，不能靠字符串反推**：
	// editor_ui.selection.get → editor_ui_selection_get，把下划线还原成点号会得到
	// editor.ui.selection.get，那是另一个工具（真机踩过：模型调它拿到 -32005）。
	HashMap<String, String> llm_fn_map_;

	void _llm_close_stream();
	void _llm_log(const String &p_kind, const String &p_text);
	Array _llm_tool_schemas(const HashSet<String> &p_caps, bool p_allow_danger);
	void _llm_begin_turn();
	void _llm_finish(const String &p_error);
	void _llm_handle_turn_end(const String &p_finish_reason);
	Dictionary _llm_execute_tool(const Dictionary &p_call);
	// 把工具截图变成一条 user 消息（内容块数组）：OpenAI 的 role=tool 只收
	// 文本，图片必须走 image_url。多张合成一条，避免每张造一个 user 轮。
	void _llm_append_images(const Array &p_images);
	// 模型看过之后立刻把 image_url 换成一行占位文本：base64 每轮重发一次
	// 会几倍地烧 context 与 token。
	void _llm_forget_images();
	bool _llm_may_run(const HashSet<String> &p_caps) const;

	// 请求/错误计数。用 std::atomic 而不是裸 uint64_t：IO 线程的快路径
	// （agent.stats）要读它们，而主线程在写。relaxed 足够——它只是计数，
	// 没有"先看到计数才看到别的"这种顺序依赖。
	//
	// 快路径自己也 ++ 这两个：线程无关请求不再经过 on_message，如果只让
	// on_message 计数，agent 会看到"我一共调了 100 次，requests 只有 12"。
	std::atomic<uint64_t> requests_total_{ 0 };
	std::atomic<uint64_t> errors_total_{ 0 };

	// 主线程处理一批请求的总耗时（含排队等待）。p99 是 docs/08 的
	// 验收指标之一。
	//
	// reset_metrics() 之后的第一帧不采样：那一帧的 used 里含着"reset 调用本身"
	// 的工具执行与回包组装（实测约 159 µs），记进去会把干净窗口的 max 污染成
	// "测量工具自己"的耗时。
	Histogram frame_budget_used_us_;
	bool skip_next_frame_sample_ = false;

	// 单条请求从进 _execute 到出响应执行完的耗时。
	//
	// 必须和 frame_budget_used_us_ 分开：后者每帧都采样一次（空闲帧也采），
	// 前者只按请求采样。混在一起会出现"12 个请求、latency.count=548"这种
	// 自相矛盾的数字——agent 拿它做自适应超时会被帧率带偏。
	Histogram request_latency_us_;

	// 只有工具函数本身（def->fn）的耗时，不含解帧、参数校验、回包组装。
	//
	// 为什么要单独一份：request_latency_us_ 里混着 JSON 解析和 IO 等待，
	// 用它回答"哪个工具慢"会指错对象。docs/08 的 50 µs 预算说的就是这一份。
	Histogram tool_time_us_;
};

} // namespace agenthost