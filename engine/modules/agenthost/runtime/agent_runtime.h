#pragma once

#include "core/object/object.h"
#include "core/string/ustring.h"
#include "core/variant/dictionary.h"

#include "dispatch/dispatcher.h"
#include "event/engine_logger.h"
#include "event/event_hub.h"
#include "event/task_queue.h"
#include "io/ws_server.h"
#include "undo/undo_seam.h"

// AgentHost 是引擎侧唯一的对外门面：它持有 io/ 的监听器与 dispatch/ 的分发器，
// 并把两者接线成一个能应答的 agent 端点。
//
// 分层（specs/layout.toml 的 layer）：runtime 是第 4 层，可以依赖 io/（第 2 层）
// 与 dispatch/（第 2 层）；反过来不行。所以"谁认识谁"在这里一次性确定，
// io/ 与 dispatch/ 至今互不认识（它们只共享 protocol/rpc_seam.h 的两个抽象）。
//
// 线程模型：M1 全部在主线程。每帧由 SceneTree 的 process_frame 信号驱动一次
// poll()，把 socket 里的字节读出来、交给 dispatch 执行、把响应写回。
// 目标态（M4）把 poll() 搬到 IO 线程，本类接口不变 —— 见 io/ws_server.h 的注释。
//
// 刻意派生 Object 而不是 Node：
// - 它不属于场景，不该被序列化进 .tscn，也不该有父节点；
// - 每帧回调不是靠 Node::_process，而是靠 SceneTree 的 process_frame 信号，
//   这样在 --headless 与编辑器两种宿主下行为一致（两者都有 SceneTree）。
// - 引擎关闭时由 register_types.cpp 显式 memdelete，生命周期完全确定。
class AgentHost : public Object {
	GDCLASS(AgentHost, Object);

	static AgentHost *singleton;

	// 默认关闭。不打开监听的引擎，行为必须与没有本模块的引擎完全一致——
	// 这是"默认只读/默认不监听"安全观的落点。
	bool enabled = false;

	// 默认端口 4141（"AH" 的十六进制谐音，且不在常见服务端口段）。
	int listen_port = 4141;

	// 协议版本是握手时唯一的兼容性判断依据。与 protocol/errors.gen.h 里的
	// kProtocolVersion 同源（都由 specs/protocol.toml 推出），这里保留字符串形态
	// 是因为它要经 ClassDB 暴露给 GDScript 与 JSON。
	String protocol_version = "1";

	// 统计占位：requests_total 由 dispatch/ 汇总进来，保留在门面上是为了让
	// GDScript 只看一个对象就能读到全部数字。
	uint64_t requests_total = 0;

	// 构造时刻（引擎 ticks）。用它算 uptime 而不是把 ticks 归零，
	// 因为 get_ticks_msec() 在引擎启动早期就可能被别的模块用过，不能假设从 0 开始。
	uint64_t started_ticks_msec = 0;

	// 两个子系统的实例由 AgentHost 唯一持有（裸指针 + 显式 new/delete：
	// 它们不是 Object，也不需要引用计数）。
	agenthost::WSServer *ws = nullptr;
	agenthost::Dispatcher *dispatcher = nullptr;
	// 事件中枢（M4）。与上面两个不同，它不是 RpcHandler：它只**单向**往外推通知，
	// 不参与请求-响应，所以不进 ws 的 handler 链。它的 sink 由 dispatcher 通过
	// set_event_hub() 转发进来（同一个 WSServer，同一条连接）。
	//
	// 为什么由 runtime 持有而不是 dispatcher 自己 new：事件要按帧 tick，
	// 而"帧"这个概念只有 runtime 知道（_on_process_frame）。所有权跟着
	// 知道它生命周期的那个对象走，析构顺序才可控（见 .cpp 里的析构注释）。
	agenthost::EventHub *event_hub = nullptr;

	// 异步任务队列（M4 的最后一块，见 event/task_queue.h）。
	//
	// 由 runtime 持有而不是 dispatcher：任务是"每帧推进一片"，而"帧"只有
	// runtime 知道（同一个理由让 event_hub 也住在这里）。工具通过
	// ToolContext::tasks 拿到它，dispatch/ 只保管一个不透明指针。
	//
	// 声明在这个位置（event_hub 之后、undo_service 之前）与析构顺序一致：
	// 它发事件依赖 event_hub，所以必须先于 event_hub 析构。
	agenthost::TaskQueue *task_queue = nullptr;
	// 进程级撤销服务。声明类型即可，头文件不引入 undo/ 的任何实现细节。
	agenthost::UndoService *undo_service = nullptr;

	// 命令行里带了 --agent-port 就自动开监听。为什么不在构造里直接 listen：
	// 构造发生在 SCENE 级初始化，此时 SceneTree 还没建好，也就没有每帧回调；
	// 先 listen 再等第一帧，等于把连接放进一个没人读的队列里。
	bool autostart_requested = false;

	// 命令行里带了 --agent-write 就授予编辑器档（只读 7 个 + 写入 8 个）。
	// 默认只读：写工具在 tools.list 里根本不出现，agent 不会去尝试。
	// 这是双保险的第一道——第二道是撤销服务不可用时写工具同样消失。
	bool write_requested = false;

	// 命令行里带了 --agent-allow-danger 就再叠上危险档（+ 危险 8 + 反射创建 1，
	// 去重后共 23 个，见 dispatch/dispatcher.cpp 的 set_danger_launch()）。
	//
	// 为什么危险能力必须单独一个开关，而不是并进 --agent-write：危险档里的
	// 八项（删项目、改工程设置、注入输入、点对话框的"确定"……）每一条都能造成
	// "用户按 Ctrl+Z 也回不来"的后果。写档的语义是"能改，但改的东西都可撤销"，
	// 危险档的语义是"能改不可撤销的东西"。混在一起之后，那句语义就没人信了。
	//
	// 危险档**隐含**写入档：给了 --agent-allow-danger 就有了 23 个，不必再写
	// --agent-write（提示语里也这么写，否则会有人两个都写、然后疑惑为什么
	// 能力位数目没有翻倍）。
	bool danger_requested = false;

	// 命令行里带了 --agent-allow-all 就放行一切能力位（内部只有一个 "*"）。
	//
	// 它存在的唯一理由是测试与 CI：能力位是策略上限，一旦某个名字拼错
	// （scene.writ 少个 e），表现只是"少了一个能力位"而不是报错，于是
	// "通路本身能不能跑"这件事会被策略层挡住。全通档写死只能由启动参数打开，
	// 生产不要用——它会让拼错的名字也静默通过。
	bool all_requested = false;

	// 命令行里带了 --agent-io-thread 就让 io/ 起独立线程做 socket 轮询。
	// 默认 **关**：关掉时行为与 M1–M3 逐字节等价，这样同一份二进制能直接做 A/B
	// 基准（--agent-io-thread 有/无各跑一遍 bench_rtt.py），不用编两个产物。
	// 为什么把这个开关放在 AgentHost 而不是让它自己读命令行：io/ 不该知道
	// "引擎怎么传参"这种宿主细节，io/ 只接受一个构造布尔。
	// 默认开（2026-11-16）：干净机器 A/B 实测 p50 6.977 -> 1.993 ms（3.50x），
	// 达成 p50 <= 3 ms 验收线。--agent-no-io-thread 是逃生口，理由见 .cpp 里
	// 该开关处的注释（线程调度平台相关，出问题要能不重编就退回）。
	bool io_thread_requested = true;

	// process_frame 的连接是否已建立（要在析构里按同样条件断开）。
	bool frame_hooked = false;

	// 每帧预算（微秒）。来自 specs/capabilities.toml [quotas]
	// main_thread_budget_us_per_frame；Dispatcher::limits() 里有一份同值的副本，
	// 这里读它的，避免出现两个独立数字。
	uint64_t frame_budget_us() const;

	// 撤销可用性的问询桩：传给 Dispatcher，让它在每次判断可见性时问当前真值。
	//
	// 为什么需要这个桩（真实踩过的坑）：UndoService::is_available() 要求
	// EditorUndoRedoManager / EditorInterface 单例已存在，而本对象在 SCENE 级
	// 初始化时就构造了，那一刻编辑器还没起来。早期实现把构造时的结果缓存成一个
	// bool 传给 dispatcher，导致 --agent-write 下写工具也全部不可见。
	// undo_service.cpp 的 is_available() 注释早就警告过"不要缓存这个结果"。
	//
	// 用静态成员函数而不是 lambda：不需要捕获、不需要堆分配，函数指针即可。
	static bool _undo_available_thunk(void *p_ctx);

	// 传输层统计的注入 thunk：把 dispatch/ 的裸函数指针接到 ws->get_stats()。
	// 放静态成员而不是 lambda，因为 dispatch 只认 (void*) 上下文，不需要捕获。
	static Dictionary _transport_stats_thunk(void *p_ctx);

	// 引擎日志旁听的回调（event/engine_logger.h 的 AgentLogSinkFn）。
	//
	// 为什么走函数指针而不是让 AgentLogger 直接持有 EventHub：Logger 是 core 层
	// 的接口，event/ 是我们的层；让 core 侧的类认识我们的类会把这个模块的依赖
	// 方向搞反。这里是唯一知道"日志该发成哪条事件"的地方。
	static void _log_sink_thunk(void *p_ctx, const String &p_level, const String &p_text, bool p_truncated);

#ifdef TOOLS_ENABLED
	// 编辑器面板（ui/agent_dock.*）。只在编辑器构建里存在，见 ui/agent_dock.h。
	//
	// 为什么由 runtime 持有指针而不是让面板自己去找 AgentHost：生命周期方向是
	// runtime 长、面板短（用户可以把 dock 关掉、编辑器还会重建布局）。让对象
	// 从短的那边引用长的，等于要求"面板销毁时必须有人通知我们"，而它本来就不
	// 需要反向依赖。
	class AgentDock *dock = nullptr;
	// 面板刷新节流：每 N 帧一次。它是给人看的，60 Hz 重排一棵树纯属浪费主线程。
	uint32_t dock_refresh_tick = 0;
	void _ensure_dock();
	void _refresh_dock();
	// 引擎内 LLM 的配置住在 EditorSettings 里（用户能在「编辑器设置」里直接改，
	// 也能由面板/agent.llm.config 改）。两侧的同步都在 runtime 做：dispatch/
	// 的 forbidden 里有 editor，它读不到 EditorSettings。
	void _reload_llm_config();
	void _flush_llm_config();
	// 面板按下"发送"时进来。走 Dispatcher::llm_start 的 kPanelPeerId 通路：
	// 操作者本人就是授权来源，不需要再模拟一个远程 peer。
	void _on_dock_llm_submit(const String &p_prompt, bool p_allow_danger);
#endif

	// 第一帧之前建好 process_frame 连接；顺带处理 autostart。
	// 通过 MessageQueue::push_callable 排队，所以它一定在主循环起来之后才跑。
	void _hook_frame();

	// process_frame 的回调：泵一次 socket。无参数，因为 SceneTree 的
	// process_frame 信号不带参数。
	void _on_process_frame();

	// 从命令行取 --agent-port / --agent-token 等参数。
	// 用引擎自己的 get_cmdline_args()，所以不需要改 main/main.cpp。
	void _read_cmdline();

protected:
	static void _bind_methods();

public:
	static AgentHost *get_singleton();

	void set_enabled(bool p_enabled);
	bool is_enabled() const;

	void set_listen_port(int p_port);
	int get_listen_port() const;

	void set_protocol_version(const String &p_protocol_version);
	String get_protocol_version() const;

	// 显式起/停。set_enabled(true) 也会走到 start()，这两个方法存在是为了让
	// GDScript 与集成测试能精确控制时机（例如改完端口再起）。
	// start() 返回 OK / ERR_ALREADY_IN_USE / ERR_UNAVAILABLE（websocket 模块没编进来）。
	Error start();
	void stop();
	bool is_listening() const;

	// 给 GDScript / 控制面自检用的快照。不加锁：约定只在主线程调用
	// （控制面的 ping 也会被 dispatch/ 切回主线程再问）。
	// 含 io 与 dispatch 两层的统计，键集合见 io/ws_server.h 的 get_stats 注释。
	Dictionary get_stats() const;

	// 清空 dispatch 的延迟直方图（计数不动）。engine.stats(reset=true) 用；
	// 基准先热身、清零、再采样，才能把启动帧的残余从 max 里赶出去。
	void reset_stats();

	// 只给自检用：直接拿分发器（例如打印注册了哪些工具）。可以为 nullptr。
	agenthost::Dispatcher *get_dispatcher() const { return dispatcher; }

	AgentHost();
	~AgentHost();
};