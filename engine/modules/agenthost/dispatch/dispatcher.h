#pragma once

#include "core/string/ustring.h"
#include "core/templates/hash_map.h"
#include "core/templates/hash_set.h"
#include "core/variant/dictionary.h"
#include "core/variant/variant.h"

#include "dispatch/tool_registry.h"
#include "handle/handle_table.h"
#include "metrics/histogram.h"
#include "protocol/rpc_seam.h"

#include <cstdint>

namespace agenthost {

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

	// 当前撤销是否可用（每次调用都问 p_fn 的真值）。
	bool is_undo_available() const;

	ToolRegistry &registry() { return registry_; }
	const ToolRegistry &registry() const { return registry_; }

	HandleTable &handles() { return handles_; }
	const HandleTable &handles() const { return handles_; }

	// 启动层能力位上限（docs/07-safety-undo.md 的两层授予模型）。
	// 默认是 read-only 档：即使控制面申请更多，也超不过这里的集合。
	void set_launch_capabilities(const HashSet<String> &p_capabilities);
	void set_read_only_launch(); // 等价于 set_launch_capabilities(6 个 *.read)
	void set_editor_launch(); // 只读 6 个 + 写入 6 个（specs/capabilities.toml [profiles.editor]）

	// 只读启动档的 6 个能力位，顺序固定，便于日志比对。
	static const char *const *read_only_capabilities(int &r_count);
	// 编辑器档**额外**授予的 6 个写入能力位（不含只读那 6 个）。
	static const char *const *editor_write_capabilities(int &r_count);

	// --- RpcHandler 实现 ---
	Dictionary on_message(int p_peer_id, const Dictionary &p_msg) override;
	void on_peer_gone(int p_peer_id) override;
	uint64_t on_frame(uint64_t p_budget_us) override;
	bool peer_handshaked(int p_peer_id) const override;

	// 自检与 agent.stats 用。
	int session_count() const { return sessions_.size(); }
	int queued_count() const { return int(queue_.size()) - queue_head_; }

	uint64_t requests_total() const { return requests_total_; }
	uint64_t errors_total() const { return errors_total_; }

	const DispatcherLimits &limits() const { return limits_; }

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
	};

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

	CallResult _route(Session &r_session, const String &p_method, const Dictionary &p_params);

	CallResult _method_hello(Session &r_session, const Dictionary &p_params);
	CallResult _method_tools_list(const Session &r_session, const Dictionary &p_params) const;
	CallResult _method_tools_schema(const Session &r_session, const Dictionary &p_params) const;
	CallResult _method_tools_call(Session &r_session, const Dictionary &p_params);
	CallResult _method_stats(const Session &r_session, const Dictionary &p_params) const;
	CallResult _method_unsupported(const String &p_method) const;

	bool _is_visible(const Session &r_session, const ToolDef &p_def) const;

	// 可见工具集合的指纹。能力位变化会改变它（工具集不同），
	// 所以 etag 不能只算"注册表版本"。
	String _visible_etag(const Session &r_session) const;

	Dictionary _limits_dict() const;

	static Dictionary _result(const Variant &p_id, const Variant &p_value);
	static Dictionary _error(const Variant &p_id, rpc::ErrorCode p_code, const String &p_message, const Dictionary &p_data);

	RpcSink *sink_ = nullptr;
	UndoService *undo_ = nullptr;
	// 撤销可用性的问询函数与上下文（见 set_undo_service 的注释）。
	// 不可用（或 undo_ 为空）时，所有 ToolDef::undo == true 的工具从 tools.list 里消失。
	UndoAvailabilityFn undo_available_fn_ = nullptr;
	void *undo_available_ctx_ = nullptr;

	ToolRegistry registry_;
	HandleTable handles_;
	DispatcherLimits limits_;

	HashMap<int, Session> sessions_;
	LocalVector<Queued> queue_;
	int queue_head_ = 0;

	HashSet<String> launch_capabilities_;

	uint64_t requests_total_ = 0;
	uint64_t errors_total_ = 0;

	// 主线程处理一批请求的总耗时（含排队等待）。p99 是 docs/08 的验收指标之一。
	Histogram frame_budget_used_us_;

	// 单条请求从进 _execute 到出响应执行完的耗时。
	//
	// 必须和 frame_budget_used_us_ 分开：后者每帧都采样一次（空闲帧也采），
	// 前者只按请求采样。混在一起会出现"12 个请求、latency.count=548"这种
	// 自相矛盾的数字——agent 拿它做自适应超时会被帧率带偏。
	Histogram request_latency_us_;
};

} // namespace agenthost