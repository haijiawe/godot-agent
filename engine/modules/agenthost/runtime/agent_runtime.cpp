#include "agent_runtime.h"

#include "tools/builtin/register_builtin_tools.h"

#include "core/config/engine.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/object/message_queue.h"
#include "core/os/os.h"
#include "core/string/print_string.h"
#include "scene/main/scene_tree.h"

AgentHost *AgentHost::singleton = nullptr;

// 一行命令行参数的长度上限（防御用）。真实的 --agent-port 参数不会超过这个长度，
// 超过说明命令行被塞了垃圾，不值得为它分配内存。
static const int kMaxCmdlineArgChars = 4096;

AgentHost::AgentHost() {
	singleton = this;

	// 在这里取一次 ticks 作为 uptime 基准：构造发生在 SCENE 级初始化，
	// 此时 OS 时间源一定已经可用。
	started_ticks_msec = OS::get_singleton()->get_ticks_msec();

	// 两个子系统：先建 dispatch（它不需要 socket），再建 io，然后把接缝两头接上。
	// 接线由 AgentHost 做而不是让 io 认识 dispatch —— 这正是 protocol/rpc_seam.h
	// 存在的意义：两侧都只认抽象基类。
	dispatcher = memnew(agenthost::Dispatcher);
	ws = memnew(agenthost::WSServer);

	dispatcher->set_sink(ws);
	ws->set_handler(dispatcher);

	// 撤销服务是**进程级单例**：同一个编辑器只有一个撤销栈，所有写工具共用它。
	// 放在 AgentHost 里持有而不是让每个工具 create_undo_service()，否则 agent 建的
	// 节点会落在一个栈上、它撤的动作会落在另一个栈上，用户按 Ctrl+Z 撤不动。
	// 没有编辑器能力时工厂返回 NullUndoService（is_available() == false）。
	undo_service = agenthost::create_undo_service();
	// 传问询桩而不是当时的布尔值：见 _undo_available_thunk 的注释
	// （构造发生在 SCENE 级初始化，此刻编辑器单例还不存在）。
	dispatcher->set_undo_service(undo_service, &AgentHost::_undo_available_thunk, this);

	// M1 的启动档默认只读：即使控制面在 agent.hello 里申请更多能力位，
	// 也超不过启动档。写入能力要显式给 --agent-write 才授予，且还要
	// 撤销服务真的可用（见 Dispatcher::_is_visible 的第二道门槛）。
	// 注意顺序：_read_cmdline() 必须在 set_*_launch() 之前，否则开关读到了也没用。
	_read_cmdline();

	if (write_requested) {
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

	if (ws) {
		ws->stop();
		ws->set_handler(nullptr);
		memdelete(ws);
		ws = nullptr;
	}

	if (dispatcher) {
		dispatcher->set_sink(nullptr);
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

		if (token.is_empty()) {
			continue;
		}

		if (token == "port") {
			const int port = arg.to_int();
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

	// start/stop 暴露给脚本，便于集成测试与将来的编辑器面板精确控制时机。
	// 不用 set_enabled 表达"start 失败"的语义，因为属性 setter 无法回传 Error。
	ClassDB::bind_method(D_METHOD("start"), &AgentHost::start);
	ClassDB::bind_method(D_METHOD("stop"), &AgentHost::stop);
	ClassDB::bind_method(D_METHOD("is_listening"), &AgentHost::is_listening);

	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "enabled"), "set_enabled", "is_enabled");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "listen_port"), "set_listen_port", "get_listen_port");
	ADD_PROPERTY(PropertyInfo(Variant::STRING, "protocol_version"), "set_protocol_version", "get_protocol_version");
}