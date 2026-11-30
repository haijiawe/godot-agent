#include "agent_runtime.h"

#include "tools/builtin/register_builtin_tools.h"

#include "core/config/engine.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/object/message_queue.h"
#include "core/os/os.h"
#include "core/string/print_string.h"
#include "scene/main/scene_tree.h"

#ifdef TOOLS_ENABLED
// 编辑器面板。放在 TOOLS_ENABLED 里：template 构建没有 editor/，也不该有 dock。
#include "editor/docks/editor_dock_manager.h"
#include "editor/settings/editor_settings.h"
#include "ui/agent_dock.h"
#endif

AgentHost *AgentHost::singleton = nullptr;

// 一行命令行参数的长度上限（防御用）。真实的 --agent-port 参数不会超过这个长度，
// 超过说明命令行被塞了垃圾，不值得为它分配内存。
static const int kMaxCmdlineArgChars = 4096;

AgentHost::AgentHost() {
	singleton = this;

	// 在这里取一次 ticks 作为 uptime 基准：构造发生在 SCENE 级初始化，
	// 此时 OS 时间源一定已经可用。
	started_ticks_msec = OS::get_singleton()->get_ticks_msec();

	// 命令行必须最先读：io/ 的构造参数（是否起 IO 线程）与 dispatch/ 的启动档
	// （只读 / 编辑器）都由它决定。早期实现把 _read_cmdline() 放在 memnew 之后，
	// 结果"读到了开关但对象已经按默认值建好了"，只能再补一次转发。
	_read_cmdline();

	// 两个子系统：先建 dispatch（它不需要 socket），再建 io，然后把接缝两头接上。
	// 接线由 AgentHost 做而不是让 io 认识 dispatch —— 这正是 protocol/rpc_seam.h
	// 存在的意义：两侧都只认抽象基类。
	dispatcher = memnew(agenthost::Dispatcher);
	// 唯一一个构造参数就是"要不要独立 IO 线程"。默认 true（2026-11-16 起）：
	// 干净机器上 A/B 实测 p50 6.977 ms -> 1.993 ms（3.50×），p99 14.016 -> 2.590，
	// 达成 docs/08 §2.1 的 p50 ≤ 3 ms 验收线。要退回每帧 pump 用 --agent-no-io-thread。
	ws = memnew(agenthost::WSServer(io_thread_requested));

	dispatcher->set_sink(ws);
	ws->set_handler(dispatcher);
	// 传输层统计接到 ws：agent.stats 与 engine.stats 从此报同一份 io 字典。
	dispatcher->set_transport_stats(&AgentHost::_transport_stats_thunk, this);

	// 线程无关方法的旁路：开了 --agent-io-thread 时，agent.stats / tools.list /
	// tools.schema 由 IO 线程直接算完回包，不再等主线程下一次 poll（帧地板的来源）。
	// 没开 IO 线程时这个回调永远不会被调用——_io_publish_inbound 只跑在 IO 线程上。
	ws->set_off_thread_handler([this](int p_peer_id, const Dictionary &p_msg, String &r_json_out) {
		return dispatcher != nullptr && dispatcher->try_handle_off_main_thread(p_peer_id, p_msg, r_json_out);
	});

	// 事件中枢（M4）：不参与请求-响应，只由 tick 驱动往外推通知。
	// 建在 ws 之后、接线走 dispatcher（它同时是 sink 的注入点），见 set_event_hub。
	event_hub = memnew(agenthost::EventHub);
	dispatcher->set_event_hub(event_hub);

	// 异步任务队列：task.progress / task.finished 的采集源。
	//
	// 建在 event_hub 之后（它要把事件交给 hub），并立刻注入 dispatcher
	// （工具通过 ToolContext::tasks 拿）。推进在 _on_process_frame 里，
	// 与 event_hub->tick() 同一帧、且必须在它**之前**——任务这一帧推进出的事件
	// 才有机会在同一个 tick 里被刷出去。
	task_queue = memnew(agenthost::TaskQueue(event_hub));
	dispatcher->set_task_queue(task_queue);

	// 引擎日志旁听（M4 补齐）：AgentLogger 把自己挂进 OS 的 logger 多播，
	// 于是 print_line / ERR_PRINT / WARN_PRINT 的输出我们能原样收到，
	// 不用改上游任何一个调用点。
	//
	// 放在 event_hub 之后：sink 要读 this->event_hub。放在构造函数末尾的代价
	// 是**构造期间**的引擎日志收不到——那时还没有连接可接，收不到不丢信息。
	agenthost::AgentLogger::create();
	if (agenthost::AgentLogger::get_singleton() != nullptr) {
		agenthost::AgentLogger::get_singleton()->set_sink(&AgentHost::_log_sink_thunk, this);
	}

	// 撤销服务是**进程级单例**：同一个编辑器只有一个撤销栈，所有写工具共用它。
	// 放在 AgentHost 里持有而不是让每个工具 create_undo_service()，否则 agent 建的
	// 节点会落在一个栈上、它撤的动作会落在另一个栈上，用户按 Ctrl+Z 撤不动。
	// 没有编辑器能力时工厂返回 NullUndoService（is_available() == false）。
	undo_service = agenthost::create_undo_service();
	// 传问询桩而不是当时的布尔值：见 _undo_available_thunk 的注释
	// （构造发生在 SCENE 级初始化，此刻编辑器单例还不存在）。
	dispatcher->set_undo_service(undo_service, &AgentHost::_undo_available_thunk, this);

	// 启动档默认只读：即使控制面在 agent.hello 里申请更多能力位，
	// 也超不过启动档。写入能力要显式给 --agent-write，危险能力要显式给
	// --agent-allow-danger；写工具还额外要求撤销服务真的可用
	// （见 Dispatcher::_is_visible 的第二道门槛）。
	// 开关已在上面 _read_cmdline() 里读好，这里只按它选档。
	// 启动档的四级台阶：全通 > 危险 > 写入 > 只读。每级都是**超集**关系
	// （危险档的实现是"只读 + 写入 + 危险"三段叠加，不是另抄一份清单），
	// 所以这里只需要判断最高那一级，不用逐级叠加。
	//
	// 为什么不用"读到哪个 flag 就 set 哪一级"的写法：那样两个 flag 同时出现时
	// 结果取决于判断顺序，而顺序是没人维护的隐式知识。按优先级挑一级，
	// 行为只由"最高的那个 flag"决定。
	// 开关已在上面 _read_cmdline() 里读好，这里只按它选档。
	if (all_requested) {
		dispatcher->set_full_launch();
	} else if (danger_requested) {
		dispatcher->set_danger_launch();
	} else if (write_requested) {
		dispatcher->set_editor_launch();
	} else {
		dispatcher->set_read_only_launch();
	}

	// 内建工具由 tools/builtin/ 提供，dispatch 全程不认识任何具体工具名。
	agenthost::register_builtin_tools(dispatcher->registry());

	// 每帧回调靠 SceneTree 的 process_frame 信号。第一帧之前它还没建好，
	// 所以把"建连接"这件事排进消息队列 —— 消息队列的刷新发生在主循环里，
	// 那时 SceneTree 一定存在。
	if (MessageQueue::get_singleton()) {
		MessageQueue::get_singleton()->push_callable(callable_mp(this, &AgentHost::_hook_frame));
	}
}

AgentHost::~AgentHost() {
	// 顺序：先摘每帧回调（否则下一帧会摸到正在析构的 this），
	// 再停 io（它会回调 dispatcher->on_peer_gone），最后删两个子系统。
	if (frame_hooked) {
		SceneTree *tree = SceneTree::get_singleton();
		if (tree) {
			tree->disconnect(SNAME("process_frame"), callable_mp(this, &AgentHost::_on_process_frame));
		}
		frame_hooked = false;
	}

	if (event_hub) {
		// 退出通知必须**在 ws->stop() 之前**：stop() 之后没有出站口，这条就发不出去。
		// notify_shutting_down 内部会同步把队列刷完（tick 不会再来）。
		event_hub->notify_shutting_down();
	}

	// 日志旁听先断流。它与 event_hub 的 sink 是**两个独立指针**：上面那行
	// event_hub->set_sink(nullptr) 挡不住 AgentLogger 继续往 hub 里投递。
	//
	// 注意这里只断流、不 memdelete：OS 没有 remove_logger（只有 add_logger，
	// core/os/os.h:395），所有权在 core/io/logger.cpp 的 CompositeLogger 手里，
	// 它析构时会统一 memdelete。AgentLogger 的生命周期因此比 AgentHost 长，
	// 所以 destroy() 必须让 sink 失效，否则关窗后会往已释放的 hub 投递。
	if (agenthost::AgentLogger::is_active()) {
		agenthost::AgentLogger::get_singleton()->set_sink(nullptr);
		agenthost::AgentLogger::destroy();
	}

	if (ws) {
		// 事件中枢必须**先**与 ws 解耦、并从 dispatcher 摘掉：ws->stop() 会为每个连接
		// 回调 dispatcher->on_peer_gone() → hub->peer_gone()；此时若 hub 已删或
		// dispatcher 还拿着旧指针，就是关窗时的一次 use-after-free。
		if (event_hub) {
			event_hub->set_sink(nullptr);
		}
		if (dispatcher) {
			dispatcher->set_event_hub(nullptr);
		}

		ws->stop();
		ws->set_handler(nullptr);
		memdelete(ws);
		ws = nullptr;
	}

	// 任务队列必须先于 event_hub 释放：它析构前可能还在推进任务，
	// 而那些任务会（通过 hub_）往事件队列里投递。反过来就是 use-after-free。
	if (task_queue) {
		if (dispatcher) {
			dispatcher->set_task_queue(nullptr);
		}
		memdelete(task_queue);
		task_queue = nullptr;
	}

	if (event_hub) {
		memdelete(event_hub);
		event_hub = nullptr;
	}

	if (dispatcher) {
		dispatcher->set_sink(nullptr);
		// 先断传输统计再删 ws：反过来会让 dispatcher 拿着已释放的 ws 指针。
		dispatcher->set_transport_stats(nullptr, nullptr);
		dispatcher->set_undo_service(nullptr);
		memdelete(dispatcher);
		dispatcher = nullptr;
	}

	// 撤销服务必须在 dispatcher 之后释放：dispatcher 析构时不该再持有悬空指针。
	if (undo_service) {
		agenthost::destroy_undo_service(undo_service);
		undo_service = nullptr;
	}

	// 只清自己的登记。若将来有人手工替换了 singleton（测试替身），
	// 不要把它一起清掉，否则析构顺序稍有变化就会踩空。
	if (singleton == this) {
		singleton = nullptr;
	}
}

AgentHost *AgentHost::get_singleton() {
	return singleton;
}

void AgentHost::_read_cmdline() {
	// 为什么能读到 --agent-port：引擎的参数解析(main/main.cpp)对不认识的参数
	// 只记一条警告然后忽略，原始命令行仍然完整保留在 OS::get_cmdline_args() 里。
	// 所以本模块不需要改 main/main.cpp 就能有自己的开关。
	List<String> args = OS::get_singleton()->get_cmdline_args();

	String token;
	for (const String &arg : args) {
		if (arg.length() > kMaxCmdlineArgChars) {
			continue;
		}
		if (arg == "--agent-port") {
			token = "port";
			continue;
		}
		if (arg == "--agent-token") {
			token = "token";
			continue;
		}
		if (arg == "--agent-enable") {
			autostart_requested = true;
			token = String();
			continue;
		}
		if (arg == "--agent-write") {
			// 授予编辑器档（能改场景，改什么都进撤销栈）。没有前置条件：
			// 撤销服务不可用时写工具会自动从 tools.list 消失，不需要在这里判断。
			write_requested = true;
			token = String();
			continue;
		}
		if (arg == "--agent-allow-danger") {
			// 危险档：能碰不可撤销的东西（删项目、改工程设置、注入输入、点对话框的"确定"）。
			// 它隐含写入档——给了它就有 22 个能力位，不必再写 --agent-write。
			danger_requested = true;
			token = String();
			continue;
		}
		if (arg == "--agent-allow-all") {
			// 全通档，只给测试/CI 用：让"通路能不能跑"不被策略层拼写挡住。
			all_requested = true;
			token = String();
			continue;
		}
		if (arg == "--agent-io-thread") {
			// 兼容开关：本来这是"打开 IO 线程"的唯一办法，现在默认就开，
			// 保留它只为不打断已经写进脚本/文档的命令行。
			io_thread_requested = true;
			token = String();
			continue;
		}

		if (arg == "--agent-no-io-thread") {
			// 逃生口。为什么默认开还要留关的开关：线程调度是平台相关的，
			// 某个平台（或某个显卡驱动/杀软钩子）上出问题时，用户必须能在
			// 不重编引擎的前提下退回每帧 pump，否则这个默认值就成了单点。
			// 另外基准要跑 A/B 也必须能在同一份二进制上关掉它。
			io_thread_requested = false;
			token = String();
			continue;
		}

		if (token.is_empty()) {
			continue;
		}

		if (token == "port") {
			// 显式收窄：to_int() 给的是 int64_t，而端口合法范围上面就检查了，
			// 不收窄会让这一行常年挂两条 C4244（本模块要求自己文件零 warning，
			// 一有 warning 就没人再看 warning 了）。
			const int port = int(arg.to_int());
			if (port >= 0 && port <= 65535) {
				listen_port = port;
				// 显式给了端口就等于"我要开"，不再要求额外写 --agent-enable。
				autostart_requested = true;
			}
		} else if (token == "token") {
			// M1 不做认证：这里只把"有人给了 token"这件事记下来，
			// 免得将来接上认证时以为没人传过。真正的鉴权在 M6 之前必须补，
			// 因为 TCPServer 默认绑所有网卡。
			if (!arg.is_empty()) {
				print_verbose("[agenthost] --agent-token 已给出，但 M1 尚未实现鉴权，会被忽略。");
			}
		}

		token = String();
	}
}

#ifdef TOOLS_ENABLED
void AgentHost::_ensure_dock() {
	if (dock != nullptr) {
		return;
	}
	// 只在编辑器里挂：游戏运行时既没有编辑器 dock，也不该去碰 editor/。
	if (!Engine::get_singleton()->is_editor_hint()) {
		return;
	}
	// 单例在编辑器构造早期是空的（我们的 AgentHost 在 SCENE 级就建好了）。
	// 拿不到就等下一帧，不排队也不计重试次数——每帧问一次是最便宜的做法。
	EditorDockManager *mgr = EditorDockManager::get_singleton();
	if (mgr == nullptr) {
		return;
	}
	dock = memnew(AgentDock());
	mgr->add_dock(dock);
	// add_dock 之后立刻让它可见：用户从没保存过带 Agent 的布局，不主动显示
	// 的话第一次见到的只是"菜单里多了一项"。
	dock->make_visible();
	// 建完先喂一次快照，避免面板停在"等待引擎就绪"那句占位文案上。
	_refresh_dock();

	// LLM 配置的初始读取 + 变更订阅。放在这里而不是构造函数里：构造期
	// EditorSettings 单例可能还没建好（我们的 AgentHost 在 SCENE 级创建）。
	_reload_llm_config();
	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings != nullptr && !settings->is_connected(SNAME("settings_changed"), callable_mp(this, &AgentHost::_reload_llm_config))) {
		// 用户在「编辑器设置」面板里改了 endpoint/model/key，立刻生效，
		// 不用重启编辑器。
		settings->connect(SNAME("settings_changed"), callable_mp(this, &AgentHost::_reload_llm_config));
	}

	if (!dock->is_connected(SNAME("llm_submit"), callable_mp(this, &AgentHost::_on_dock_llm_submit))) {
		dock->connect(SNAME("llm_submit"), callable_mp(this, &AgentHost::_on_dock_llm_submit));
	}
}

void AgentHost::_on_dock_llm_submit(const String &p_prompt, bool p_allow_danger) {
	if (dispatcher == nullptr) {
		return;
	}
	const Dictionary started = dispatcher->llm_start(p_prompt, agenthost::Dispatcher::kPanelPeerId, p_allow_danger);
	if (!bool(started.get("ok", false))) {
		// 启动失败（没配置 / 已经有一轮在跑）也要让用户看见，而不是
		// 只在面板上留一句没变化的状态行。用引擎日志走同一条路：
		// 面板下方的调用记录与编辑器输出都会留下痕迹。
		ERR_PRINT(vformat(String::utf8("agenthost: 面板任务启动失败：%s"), started.get("message", String())));
	}
}

void AgentHost::_refresh_dock() {
	if (dock == nullptr) {
		return;
	}
	Dictionary snap;

	// 档位文字：四级台阶按"最高者胜"判断，顺序与构造函数里的授予顺序一致
	// （全通 > 危险 > 写入 > 只读）。
	String tier = String::utf8("只读");
	if (all_requested) {
		tier = String::utf8("全通");
	} else if (danger_requested) {
		tier = String::utf8("危险");
	} else if (write_requested) {
		tier = String::utf8("写入");
	}
	snap["tier"] = tier;
	snap["listening"] = is_listening();
	snap["port"] = listen_port;

	if (dispatcher != nullptr) {
		snap["caps"] = dispatcher->launch_capability_count();
		snap["tools"] = dispatcher->tool_count();
		snap["peers"] = dispatcher->session_count();
		snap["requests"] = int64_t(dispatcher->requests_total());
		snap["errors"] = int64_t(dispatcher->errors_total());
		snap["calls"] = dispatcher->get_recent_calls(32);
		snap["call_seq"] = int64_t(dispatcher->recent_call_seq());
		snap["llm"] = dispatcher->llm_snapshot(32);
	}
	if (event_hub != nullptr) {
		const Dictionary es = event_hub->get_stats();
		snap["events_sent"] = es.get("sent", 0);
		snap["events_dropped"] = es.get("dropped", 0);
		snap["events"] = event_hub->get_recent_events(32);
		snap["event_seq"] = int64_t(event_hub->recent_event_seq());
	}
	dock->refresh(snap);
}

// 配置键前缀。用"项目里看不到、但编辑器全局生效"的位置：LLM 的 key 属于
// 操作者机器，不该跟着项目走（项目可能被共享/提交）。
static const char *const kLlmSettingPrefix = "agenthost/llm/";

void AgentHost::_reload_llm_config() {
	if (dispatcher == nullptr) {
		return;
	}
	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings == nullptr) {
		return;
	}

	// 起点用默认值，然后被实际存在的键覆盖：用户从没配过时 dispatcher 拿到的
	// 是"未配置"（endpoint/model/api_key 全空），而不是某个半成品。
	agenthost::LlmConfig config;
	auto read_string = [&](const char *p_key, String &r_target) {
		const String full = String(kLlmSettingPrefix) + p_key;
		if (settings->has_setting(full)) {
			const Variant value = settings->get_setting(full);
			if (value.get_type() == Variant::STRING) {
				r_target = String(value).strip_edges();
			}
		}
	};
	read_string("endpoint", config.endpoint);
	read_string("model", config.model);
	read_string("api_key", config.api_key);
	read_string("vision_mode", config.vision_mode);

	auto read_int = [&](const char *p_key, int &r_target) {
		const String full = String(kLlmSettingPrefix) + p_key;
		if (settings->has_setting(full)) {
			const Variant value = settings->get_setting(full);
			if (value.get_type() == Variant::INT) {
				r_target = int(value);
			}
		}
	};
	read_int("max_steps", config.max_steps);
	read_int("max_tokens", config.max_tokens);
	read_int("max_images_per_step", config.max_images_per_step);

	const String timeout_key = String(kLlmSettingPrefix) + "timeout_sec";
	if (settings->has_setting(timeout_key)) {
		const Variant value = settings->get_setting(timeout_key);
		if (value.get_type() == Variant::FLOAT || value.get_type() == Variant::INT) {
			config.timeout_sec = double(value);
		}
	}
	// 手改 EditorSettings 可能写出枚举外的值；这里收敛到契约允许的值，
	// 否则 dispatcher 的图片路由会落到未定义分支。
	if (config.vision_mode != "auto" && config.vision_mode != "always" && config.vision_mode != "never") {
		config.vision_mode = "auto";
	}
	config.max_images_per_step = CLAMP(config.max_images_per_step, 1, 16);

	dispatcher->set_llm_config(config);
}

void AgentHost::_flush_llm_config() {
	if (dispatcher == nullptr) {
		return;
	}
	EditorSettings *settings = EditorSettings::get_singleton();
	if (settings == nullptr) {
		return;
	}
	agenthost::LlmConfig config;
	if (!dispatcher->take_llm_config_save(config)) {
		return;
	}

	// 只有真的改过才写：写入会让编辑器把设置文件存盘，每帧都存是灾难。
	settings->set_setting(String(kLlmSettingPrefix) + "endpoint", config.endpoint);
	settings->set_setting(String(kLlmSettingPrefix) + "model", config.model);
	settings->set_setting(String(kLlmSettingPrefix) + "api_key", config.api_key);
	settings->set_setting(String(kLlmSettingPrefix) + "max_steps", config.max_steps);
	settings->set_setting(String(kLlmSettingPrefix) + "max_tokens", config.max_tokens);
	settings->set_setting(String(kLlmSettingPrefix) + "timeout_sec", config.timeout_sec);
	settings->set_setting(String(kLlmSettingPrefix) + "vision_mode", config.vision_mode);
	settings->set_setting(String(kLlmSettingPrefix) + "max_images_per_step", config.max_images_per_step);
	EditorSettings::save();
}
#endif // TOOLS_ENABLED

void AgentHost::_hook_frame() {
	SceneTree *tree = SceneTree::get_singleton();

	if (!tree) {
		// 主循环还没建好（有些宿主会在 SceneTree 之前刷新消息队列）。
		// 重新排队而不是放弃：放弃的话这个进程就永远没有每帧回调了。
		if (MessageQueue::get_singleton()) {
			MessageQueue::get_singleton()->push_callable(callable_mp(this, &AgentHost::_hook_frame));
		}
		return;
	}

	if (!frame_hooked) {
		const Error err = tree->connect(SNAME("process_frame"),
				callable_mp(this, &AgentHost::_on_process_frame));
		frame_hooked = (err == OK);
	}

	if (autostart_requested && !is_listening()) {
		const Error err = start();
		if (err != OK) {
			ERR_PRINT(vformat("[agenthost] 监听 %d 端口失败（错误码 %d）。agent 端点不可用，引擎继续运行。", listen_port, int(err)));
		}
	}
}

void AgentHost::_on_process_frame() {
	// 事件中枢的 tick 放在"是否在监听"的早退**之前**：采集与推流是两件事，
	// 没人连着的时候订阅表本来就是空的，tick 只花几次枚举比较；而一旦放进去，
	// 第一个连上来的人订阅时就能立刻收到合并态，不用等下一帧重建。
	if (event_hub) {
		// engine.ready 在 tick() 之前发：同帧就能被刷出去（tick 只做采集与合并，
		// 真正出站在 tick 里，见 EventHub::tick）。
		//
		// 为什么每帧都调而不是"启动时调一次"：事件通道是"先连后订阅"的，
		// AgentHost 在 SCENE 级就构造好了，第一条 WebSocket 连接通常晚几百毫秒。
		// notify_engine_ready 在无订阅者时是 O(1) 早退且**不置位**（不消耗掉
		// "只发一次"的机会），所以这里不需要自己判断就绪条件——判断写了反而会错。
		Dictionary ready_info;
		const Dictionary version = Engine::get_singleton()->get_version_info();
		ready_info["version"] = version.get("string", String());
		ready_info["mode"] = Engine::get_singleton()->is_editor_hint() ? String("editor") : String("game");
		ready_info["port"] = listen_port;
		event_hub->notify_engine_ready(ready_info);

		// 任务推进放在 hub->tick() 之前：这一帧推出来的 task.progress /
		// task.finished 才可能在同一次 tick 里出站。顺序反了不会丢事件，
		// 但会让"每一条事件都晚一帧"，长任务里叠起来就是肉眼可见的滞后。
		if (task_queue) {
			task_queue->tick();
		}

		event_hub->tick();
	}

#ifdef TOOLS_ENABLED
	// 面板维护放在"是否在监听"早退之前：用户没带 --agent-port 时，面板恰恰
	// 应该显示"未监听"，而不是干脆不出现。
	_ensure_dock();
	if (dock != nullptr) {
		// 每 30 帧刷一次（60fps 约 0.5 s）。面板读的是环形缓冲里的定长快照，
		// 刷得再快也只是重复渲染同一批行。
		if ((++dock_refresh_tick % 30) == 0) {
			// 配置的双向同步搭在这条 30 帧的节奏上：agent.llm.config 改了要落盘，
			// 落盘走 _flush；用户改编辑器设置走 settings_changed（见 _ensure_dock）。
			_flush_llm_config();
			_refresh_dock();
		}
	}
#endif

	if (!ws || !ws->is_listening()) {
		return;
	}

	// 预算只有一个来源：Dispatcher 从 [quotas] 抄来的那份。io 与 dispatch
	// 用同一个数字，避免"两个各自拍脑袋的预算"叠起来超时。
	const uint64_t budget = frame_budget_us();
	ws->poll(budget);
}

uint64_t AgentHost::frame_budget_us() const {
	if (dispatcher) {
		const int64_t budget = dispatcher->limits().main_thread_budget_us_per_frame;
		if (budget > 0) {
			return uint64_t(budget);
		}
	}
	return 4000;
}

bool AgentHost::_undo_available_thunk(void *p_ctx) {
	const AgentHost *self = static_cast<const AgentHost *>(p_ctx);
	if (self == nullptr || self->undo_service == nullptr) {
		return false;
	}
	// 每次问当前真值，不缓存：编辑器单例在构造之后才出现。
	return self->undo_service->is_available();
}

Dictionary AgentHost::_transport_stats_thunk(void *p_ctx) {
	const AgentHost *self = static_cast<const AgentHost *>(p_ctx);
	if (self == nullptr || self->ws == nullptr) {
		return Dictionary();
	}
	// 每次现取：帧数、队列深度、IO 线程状态都在变，缓存一份就等于报假账。
	return self->ws->get_stats();
}

void AgentHost::_log_sink_thunk(void *p_ctx, const String &p_level, const String &p_text, bool p_truncated) {
	AgentHost *self = static_cast<AgentHost *>(p_ctx);
	// 三条早退，都是真实会走的路径：AgentLogger 比 AgentHost 活得久（所有权在
	// CompositeLogger），所以关窗之后它仍可能被引擎自己打的日志触发。
	if (self == nullptr || self->event_hub == nullptr) {
		return;
	}
	self->event_hub->emit_log(p_level, p_text, p_truncated);
}

void AgentHost::set_enabled(bool p_enabled) {
	if (enabled == p_enabled) {
		return;
	}

	enabled = p_enabled;

	if (enabled) {
		const Error err = start();
		if (err != OK) {
			// 起了失败就退回关闭态：让"enabled=true 却没在听"这种半开状态不存在。
			enabled = false;
			ERR_PRINT(vformat("[agenthost] 打开失败：监听 %d 端口返回错误码 %d。", listen_port, int(err)));
		}
	} else {
		stop();
	}
}

bool AgentHost::is_enabled() const {
	return enabled;
}

Error AgentHost::start() {
	if (!ws) {
		return ERR_UNCONFIGURED;
	}
	if (ws->is_listening()) {
		enabled = true;
		return OK;
	}

	// 绑所有网卡还是只绑本机，由调用方通过 listen() 的参数决定；
	// 命令行自动启动这条路径选择"仅本机"，因为这条路属于开发期自用，
	// 而把 4141 暴露到局域网是 docs/07 明确要求显式确认的事。
	const Error err = ws->listen(uint16_t(listen_port), "127.0.0.1");
	enabled = (err == OK);
	return err;
}

void AgentHost::stop() {
	if (ws) {
		ws->stop();
	}
	enabled = false;
}

bool AgentHost::is_listening() const {
	return ws && ws->is_listening();
}

void AgentHost::set_listen_port(int p_port) {
	// 非法端口直接忽略而不是报错：调用方是配置面板和 agent，
	// 一个错端口号不该让引擎中断。0 是合法的（交给 OS 分配临时端口）。
	if (p_port < 0 || p_port > 65535) {
		return;
	}

	// 已经在听的时候改端口不会热迁移（TCPServer 不支持换端口而不重绑）。
	// 明确告警而不是静默无效：否则调用方会以为改成功了。
	if (is_listening() && p_port != listen_port) {
		WARN_PRINT("[agenthost] 正在监听中修改 listen_port 不会生效，需要先 stop() 再 start()。");
	}

	listen_port = p_port;
}

int AgentHost::get_listen_port() const {
	// 监听起来之后真实端口可能与配置值不同（配置 0 时由 OS 分配），
	// 所以优先报内核给的端口 —— 集成测试就是靠这个知道该连哪里。
	if (ws && ws->is_listening()) {
		const int bound = ws->get_local_port();
		if (bound > 0) {
			return bound;
		}
	}
	return listen_port;
}

void AgentHost::set_protocol_version(const String &p_protocol_version) {
	protocol_version = p_protocol_version;
}

String AgentHost::get_protocol_version() const {
	return protocol_version;
}

Dictionary AgentHost::get_stats() const {
	Dictionary stats;
	stats["enabled"] = enabled;
	stats["listening"] = is_listening();
	stats["listen_port"] = get_listen_port();
	stats["protocol_version"] = protocol_version;

	// 用 int64_t 显式转换：Variant 的整数是 int64，而 ticks 是 uint64，
	// 直接塞进去在部分编译器上会走 double 的隐式转换，丢掉低位的精确度。
	const uint64_t now = OS::get_singleton()->get_ticks_msec();
	stats["uptime_ms"] = int64_t(now - started_ticks_msec);

	if (dispatcher) {
		// 不在 const 方法里改成员：缓存这件事交给调用方（或将来由 dispatch 直接暴露）。
		stats["requests_total"] = int64_t(dispatcher->requests_total());
		stats["errors_total"] = int64_t(dispatcher->errors_total());
		stats["sessions"] = dispatcher->session_count();
		stats["queued"] = dispatcher->queued_count();
		stats["tools"] = dispatcher->registry().size();

		// 延迟直方图（p50/p95/p99/max）放在 metrics 子字典里，而不是平铺到顶层。
		//
		// 为什么平铺不行：latency / frame_budget / tool_time 三份指标用的键名
		// 完全一样（count、p50_us…），平铺会互相覆盖；加前缀又会把键名变成
		// latency_p50_us 这种无法程序化遍历的形状。
		//
		// engine.stats 工具读的就是这个 get_stats()，所以控制面在这一处就能拿到
		// docs/08 要求的全部分位数，不必再看 agent.stats。
		stats["metrics"] = dispatcher->get_metrics();
	} else {
		stats["requests_total"] = int64_t(requests_total);
	}

	// 把 io 层的计数并进来，前缀 io_ 以便与 dispatch 的数字区分。
	// 不合并成一个平铺字典：同名键（例如 total）撞车会让调用方误读。
	if (ws) {
		stats["io"] = ws->get_stats();
	}

	return stats;
}

void AgentHost::reset_stats() {
	if (dispatcher != nullptr) {
		dispatcher->reset_metrics();
	}
}

void AgentHost::_bind_methods() {
	// 方法先绑定，属性再引用它们：ADD_PROPERTY 只存名字，不做存在性检查，
	// 所以顺序其实无所谓，但"先方法后属性"读起来和 GDScript 的直觉一致。
	ClassDB::bind_method(D_METHOD("set_enabled", "enabled"), &AgentHost::set_enabled);
	ClassDB::bind_method(D_METHOD("is_enabled"), &AgentHost::is_enabled);

	ClassDB::bind_method(D_METHOD("set_listen_port", "port"), &AgentHost::set_listen_port);
	ClassDB::bind_method(D_METHOD("get_listen_port"), &AgentHost::get_listen_port);

	ClassDB::bind_method(D_METHOD("set_protocol_version", "protocol_version"), &AgentHost::set_protocol_version);
	ClassDB::bind_method(D_METHOD("get_protocol_version"), &AgentHost::get_protocol_version);

	ClassDB::bind_method(D_METHOD("get_stats"), &AgentHost::get_stats);
	ClassDB::bind_method(D_METHOD("reset_stats"), &AgentHost::reset_stats);

	// start/stop 暴露给脚本，便于集成测试与将来的编辑器面板精确控制时机。
	// 不用 set_enabled 表达"start 失败"的语义，因为属性 setter 无法回传 Error。
	ClassDB::bind_method(D_METHOD("start"), &AgentHost::start);
	ClassDB::bind_method(D_METHOD("stop"), &AgentHost::stop);
	ClassDB::bind_method(D_METHOD("is_listening"), &AgentHost::is_listening);

	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "enabled"), "set_enabled", "is_enabled");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "listen_port"), "set_listen_port", "get_listen_port");
	ADD_PROPERTY(PropertyInfo(Variant::STRING, "protocol_version"), "set_protocol_version", "get_protocol_version");
}
