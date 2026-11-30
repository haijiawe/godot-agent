#include "dispatcher.h"

#include "core/config/engine.h"
#include "core/io/json.h"
#include "core/math/random_pcg.h"
#include "core/os/os.h"
#include "core/variant/array.h"

#include "dispatch/dispatcher_internal.h"

#include "event/event_hub.h"
#include "event/task_queue.h"

namespace agenthost {

namespace {

// 只读启动档。与 specs/capabilities.toml 的 [profiles.read-only] 一一对应。
//
// editor.ui.read 为什么在只读档里：它只**看**界面状态（当前主屏幕、工具模式、
// 可见面板、选中项、菜单结构），不改任何东西。agent 只有知道用户此刻在看什么，
// 才能给出有用的建议（"你切到 3D 了，但那个节点在 2D 场景里"）。
// 把"看界面"也算成写权限，只会逼 agent 在只读会话里瞎猜。
const char *const kReadOnlyCapabilities[] = {
	"scene.read",
	"resource.read",
	"fs.read",
	"render.read",
	"script.read",
	"engine.read",
	"editor.ui.read",
};

constexpr int kReadOnlyCapabilityCount = int(sizeof(kReadOnlyCapabilities) / sizeof(kReadOnlyCapabilities[0]));

// 编辑器启动档。与 specs/capabilities.toml 的 [profiles.editor] 一一对应。
//
// 与只读档的差别是下面这 9 个能力位：
//   scene.write / resource.write / fs.write / editor.scene / editor.select /
//   editor.undo / editor.redo / undo.inspect / editor.ui.write
//
// 其中 7 个围绕撤销栈（改动、开场景、改选中、撤销、重做、读栈）；
// fs.write 与 editor.ui.write 是例外，理由见下面各自的注释。
//
// 危险档（editor.ui.input / editor.ui.dialog 等）**不在**这里：它们要
// --agent-allow-danger（已实现，见 set_danger_launch()）。少一个能力位只是
// "工具不出现"，多一个能力位可能就是"agent 把你的场景删了"，所以这份清单只加不减。
const char *const kEditorWriteCapabilities[] = {
	"scene.write",
	"resource.write",
	// fs.write 在这里，理由：它是"改工程文件"的能力，属编辑器常规档（同一份清单
	// 的 specs/capabilities.toml [profiles.editor] 也列了它）。它不是可撤销操作
	// （ToolDef.undo = false），所以不受 `_is_visible` 的第二道门槛约束——靠
	// fs.write 自己的 confirm + dry_run 兜底，这一点在 docs/07 里写明。
	"fs.write",
	"editor.scene",
	"editor.select",
	"editor.undo",
	"editor.redo",
	"undo.inspect",
	// editor.ui.write 是"动用户的视线不动项目内容"的那一类（切主屏幕、聚焦、
	// 换工具模式、开关面板）。它**刻意不进 UndoRedo**：撤销栈是给场景内容用的，
	// agent 切了个面板之后用户按 Ctrl+Z，不该把界面弹回去。
	// 这类操作仍然不可撤销地改变了用户当下的工作状态，所以归写入档而不是只读档。
	"editor.ui.write",
};

constexpr int kEditorWriteCapabilityCount = int(sizeof(kEditorWriteCapabilities) / sizeof(kEditorWriteCapabilities[0]));

// 危险启动档**额外**授予的 8 个能力位。与 specs/capabilities.toml 的 [group.danger]
// 逐字对应（顺序也相同，便于人眼对照）。
//
// 为什么单独一份而不是并进上面那张表：这两张表的语义完全不同。写入档的 8 个里
// 有 6 个是"改动必然进撤销栈"的，最坏情况用户按一次 Ctrl+Z；而这里每一个都
// **绕过撤销保证**——engine.script 是"放弃全部保证"，fs.write 是"改工程文件"，
// input 是"驱动真实游戏逻辑"，engine.control 是"直接把编辑器关了"。
// 把它们混进同一张清单，等于让"我加一个写工具"顺手把危险能力也授予出去。
const char *const kDangerCapabilities[] = {
	"engine.script", // 执行任意 GDScript —— 不可撤销，等于放弃全部保证
	"fs.write", // 写/删项目目录内文件 —— 已在写入组里，这里出现是为了让本表与
				// [group.danger] 逐字一致（危险档去重后总数 23，见 specs 的 description）
	"engine.settings.write", // 改 ProjectSettings —— 影响整个项目
	"input", // 注入输入事件 —— 驱动真实游戏逻辑
	"engine.control", // 退出引擎 / 切换主循环状态
	"editor.run", // 启动/停止运行游戏
	"editor.ui.input", // 注入鼠标键盘 —— 会污染用户正在进行的输入
	"editor.ui.dialog", // 替用户点确认按钮 —— 可能一步丢掉未保存的工作
};

constexpr int kDangerCapabilityCount = int(sizeof(kDangerCapabilities) / sizeof(kDangerCapabilities[0]));

// 危险启动档**额外**授予的反射创建能力位（1 个）。
//
// 为什么 create 进危险档，而 call / write 不进——这是刻意分级：
// engine.classdb.create 只运行引擎自己的 C++ 构造函数、造一个对象，绝不调用
// 任意方法、不执行脚本，can_instantiate 守卫还会挡掉抽象类；最坏情况是内存里
// 多一个游离对象（句柄条目回收时一并释放）。这是有界操作，与"建一个节点"同量级，
// 所以 --agent-allow-danger 足以授予。engine.reflect.call / engine.reflect.write
// 则是对任意对象执行任意方法，与 engine.script 一样等于"放弃全部保证"，
// 仍只留给 full 档（"*"），危险档不授予。
//
// 为什么单独一份小数组而不是塞进上面 kDangerCapabilities：那张表与
// [group.danger] 有逐字对应的不变量（见上方注释），而 engine.reflect.create
// 属于 [group.reflect]。混进去会破坏不变量，让"对照 specs 核对"这件事失效。
const char *const kReflectCreateCapabilities[] = {
	"engine.reflect.create", // 实例化任意可实例化类 —— 只构造对象，不执行方法
};

constexpr int kReflectCreateCapabilityCount = int(sizeof(kReflectCreateCapabilities) / sizeof(kReflectCreateCapabilities[0]));

// 共享小工具（FNV-1a、hex8、确认门常量）在 dispatcher_internal.h 里：
// 确认门与 etag 必须用同一个哈希，各写一份会漂移。
using dispatcher_detail::hex8;
using dispatcher_detail::kConfirmTtlMs;
using dispatcher_detail::kMaxPendingConfirms;
using dispatcher_detail::fnv1a;

// 一个工具的 params 档条目。
//
// 键序也是契约的一部分（调用方可能直接打印或做形状快照比对）：
// params 里每项固定 name, type, required, [default], [values], [clamp],
// description, [min], [max]，可选字段按这个顺序插入、不出现时整键省略。
//
// 为什么把形状收在一个函数里：detail=params 与 detail=schema 是同一个对象的
// 两种完整度，两处各拼一遍的话，加字段时必然只改一处，agent 看到的形状就会
// 随它请求的 detail 不同而分叉——那是最难排查的一类协议 bug。
Dictionary _tool_entry(const ToolDef &p_def) {
	Dictionary item;
	item["name"] = String::utf8(p_def.name != nullptr ? p_def.name : "");
	item["summary"] = String::utf8(p_def.summary != nullptr ? p_def.summary : "");
	item["capability"] = String::utf8(p_def.capability != nullptr ? p_def.capability : "");
	// tier 从 ToolDef 原样取；nullptr 输出空字符串，而不是补一个 "T1"：
	// 编出来的层级会让 agent 误判"这个工具敢不敢直接调"，比缺字段危险得多。
	item["tier"] = String::utf8(p_def.tier != nullptr ? p_def.tier : "");
	item["undo"] = p_def.undo;
	item["dry_run"] = p_def.dry_run;
	item["async"] = p_def.async;

	Array params;
	for (int i = 0; i < p_def.param_count; i++) {
		const ParamSpec &ps = p_def.params[i];
		const String ps_name = String::utf8(ps.name != nullptr ? ps.name : "");
		const String ps_type = String::utf8(ps.type != nullptr ? ps.type : "");

		Dictionary p;
		p["name"] = ps_name;
		p["type"] = ps_type;
		p["required"] = ps.required;
		// default 只在声明里真有默认值时出现。dv_none() 是"没有默认值"，
		// 若输出 "default": null，agent 会以为显式传 null 也能拿到这个默认值
		// （实际上 validate_args 把 null 当没传、然后走"必填缺失"报错）。
		if (ps.def.kind != DefaultValue::NONE) {
			p["default"] = ps.def.to_variant();
		}
		// values 只对 enum 参数出现，按 '|' 切开、保持声明顺序——与 tools.schema 里
		// prop["enum"] 的取法逐字一致，两档才不会对同一个参数给出不同说法。
		// 为什么不能省：agent 无法从 "type":"enum" 反推出
		// properties|methods|signals|constants|all 这 5 个合法词，猜错一个就是
		// -32602，而它连"错在哪"都得再问一轮。这不是装饰，是一次调对的前提。
		if (ps.enum_values != nullptr) {
			Array values;
			const PackedStringArray parts = String::utf8(ps.enum_values).split("|");
			for (const String &part : parts) {
				values.push_back(part);
			}
			p["values"] = values;
		}
		// clamp 只在真的会夹取时出现，且只出 true：缺省即 false，输出
		// "clamp": false 纯属噪音，还会让 agent 以为每个参数都特意标注过。
		// 它是"唯一不报错的越界参数"唯一的机器可读标志：没有它，agent 为了安全
		// 只会把 limit 写成 500，白白丢掉 5000 之前的所有余量。
		if (ps.clamp_high) {
			p["clamp"] = true;
		}
		// description 必出，缺省时空字符串：字段缺席时 agent 分不清"没写说明"
		// 和"这个参数不存在"，只好再问一次。
		p["description"] = String::utf8(ps.description != nullptr ? ps.description : "");
		// 范围只对 int 报：handle 是引擎内部对象号，越界没有"合法区间"可言；
		// 超出 [INT64_MIN, INT64_MAX] 的边界等于没设边界，报出来只是噪音。
		if (ps_type == "int" || ps_type == "float") {
			const bool is_float = ps_type == "float"; // float 按数值输出，与 tools.schema 档一致
			if (ps.min_value != INT64_MIN) { p["min"] = is_float ? Variant(double(ps.min_value)) : Variant(ps.min_value); }
			if (ps.max_value != INT64_MAX) { p["max"] = is_float ? Variant(double(ps.max_value)) : Variant(ps.max_value); }
		}
		params.push_back(p);
	}
	item["params"] = params;

	// detail=schema 下这里**暂时不**多塞一个 schema 字段，契约允许省略。
	// 为什么不顺手把 build_tool_schema() 放进来：它返回的是"带 input 字段的
	// 描述对象"，不是裸的 draft-07 schema；塞进 schema 字段等于输出一个错误的
	// schema，而 agent 会拿它直接去校验参数。完整 schema 的正规入口是 tools.schema。
	return item;
}

} // namespace

// ---------------------------------------------------------------------------
// 构造与配置
// ---------------------------------------------------------------------------

Dispatcher::Dispatcher() {
	// 默认只读：新连接不带 token 时用这一档（specs/capabilities.toml [profiles.read-only]）。
	// 危险能力必须由启动参数 --agent-allow-danger 放开，这一层刻意写死在构造函数里。
	set_read_only_launch();
}

Dispatcher::~Dispatcher() = default;

void Dispatcher::set_sink(RpcSink *p_sink) {
	sink_ = p_sink;

	// 出站口同时转发给事件中枢：事件与回包走**同一个** sink（同一条连接、同一套
	// 对端身份），否则事件会永远发不出去或发到错误的 peer 上。
	// 这里不判断 hub_ 的构造顺序：AgentHost 里两者谁先建都可能（现在先建 dispatcher），
	// set_event_hub() 里也会补一次 sink 转发，两个方向都兜住。
	if (hub_ != nullptr) {
		hub_->set_sink(p_sink);
	}
}

void Dispatcher::set_event_hub(EventHub *p_hub) {
	hub_ = p_hub;
	if (hub_ != nullptr) {
		// 补一次转发：调用方可能在 set_sink() 之后才注入 hub（现在就是这个顺序）。
		hub_->set_sink(sink_);
	}
}

void Dispatcher::set_undo_service(UndoService *p_service, UndoAvailabilityFn p_fn, void *p_ctx) {
	undo_ = p_service;
	undo_available_fn_ = p_fn;
	undo_available_ctx_ = p_ctx;
}

bool Dispatcher::is_undo_available() const {
	if (undo_ == nullptr) {
		return false;
	}
	// 有问询函数就问当前真值；没有则"注入即可用"。
	return undo_available_fn_ == nullptr || undo_available_fn_(undo_available_ctx_);
}

void Dispatcher::set_task_queue(TaskQueue *p_queue) {
	tasks_ = p_queue;
}

void Dispatcher::set_transport_stats(TransportStatsFn p_fn, void *p_ctx) {
	transport_stats_fn_ = p_fn;
	transport_stats_ctx_ = p_ctx;
}

Dictionary Dispatcher::transport_stats() const {
	if (transport_stats_fn_ == nullptr) {
		return Dictionary();
	}
	return transport_stats_fn_(transport_stats_ctx_);
}

// 事件统计镜像：主线程读、IO 线程读同一份文本。
//
// 为什么不照 transport_stats() 那样直接回调：那套要求**数据的所有者**提供线程安全
// 快照。EventHub 的 peers_ / queue_ 全是普通 HashMap / Vector，只在主线程安全，
// 它给不出这样的快照，也不该为了统计去背一把锁。
//
// 为什么不拆成原子计数：事件统计有一半是嵌套结构（sources / by_event /
// available_events），原子变量表达不了；而两条路径必须给出**同一份形状**。
// 序列化成文本是唯一同时满足这两条的做法。
std::string Dispatcher::events_stats_json() const {
	std::lock_guard<std::mutex> lock(events_stats_mutex_);
	return events_stats_json_;
}

void Dispatcher::set_launch_capabilities(const HashSet<String> &p_capabilities) {
	launch_capabilities_ = p_capabilities;
}

void Dispatcher::set_read_only_launch() {
	launch_capabilities_.clear();
	for (int i = 0; i < kReadOnlyCapabilityCount; i++) {
		launch_capabilities_.insert(String::utf8(kReadOnlyCapabilities[i]));
	}
}

const char *const *Dispatcher::read_only_capabilities(int &r_count) {
	r_count = kReadOnlyCapabilityCount;
	return kReadOnlyCapabilities;
}

void Dispatcher::set_editor_launch() {
	// 只读 7 个 + 写入 9 个 = [profiles.editor] 的 16 个（两边都从常量数组拼，不另抄一份）。
	// 用叠加而不是另抄一份完整清单：两份清单一旦哪天不同步，
	// 症状是"某个读工具在写模式下消失了"，很难查。
	launch_capabilities_.clear();
	for (int i = 0; i < kReadOnlyCapabilityCount; i++) {
		launch_capabilities_.insert(String::utf8(kReadOnlyCapabilities[i]));
	}
	for (int i = 0; i < kEditorWriteCapabilityCount; i++) {
		launch_capabilities_.insert(String::utf8(kEditorWriteCapabilities[i]));
	}
}

const char *const *Dispatcher::editor_write_capabilities(int &r_count) {
	r_count = kEditorWriteCapabilityCount;
	return kEditorWriteCapabilities;
}

void Dispatcher::set_danger_launch() {
	// 只读 7 + 写入 9 + 危险 8 + 反射创建 1，fs.write 重复一次，去重后 24 个。
	// fs.write 在写入组与危险组里都出现，叠加时 HashSet 自然去重。
	// 仍然用叠加而不是另抄一份 24 项的完整清单：两份清单一旦不同步，
	// 症状是"某个工具在危险档下反而不见了"，比多给一个能力位更难查。
	launch_capabilities_.clear();
	for (int i = 0; i < kReadOnlyCapabilityCount; i++) {
		launch_capabilities_.insert(String::utf8(kReadOnlyCapabilities[i]));
	}
	for (int i = 0; i < kEditorWriteCapabilityCount; i++) {
		launch_capabilities_.insert(String::utf8(kEditorWriteCapabilities[i]));
	}
	for (int i = 0; i < kDangerCapabilityCount; i++) {
		launch_capabilities_.insert(String::utf8(kDangerCapabilities[i]));
	}
	// 反射创建单独叠加（分级理由见 kReflectCreateCapabilities 的注释）：
	// 只实例化、不执行方法，危险档够用；reflect.call / reflect.write 不在此列。
	for (int i = 0; i < kReflectCreateCapabilityCount; i++) {
		launch_capabilities_.insert(String::utf8(kReflectCreateCapabilities[i]));
	}
}

void Dispatcher::set_full_launch() {
	// 只放一个 "*"：hello 里"启动档有 * 就放行"的分支（见 _method_hello）
	// 会把它解释成任何能力位都通过。
	//
	// 为什么不在危险档之上再叠 22 个具体名字：通配档要回答的问题是
	// "策略层完全不拦会不会出别的问题"，叠一堆具体名字会让"拼错的能力位"
	// 继续被拒，那就测不到东西了。
	launch_capabilities_.clear();
	launch_capabilities_.insert(String("*"));
}

const char *const *Dispatcher::danger_capabilities(int &r_count) {
	r_count = kDangerCapabilityCount;
	return kDangerCapabilities;
}

// ---------------------------------------------------------------------------
// 会话
// ---------------------------------------------------------------------------

Dispatcher::Session &Dispatcher::_session(int p_peer_id) {
	HashMap<int, Session>::Iterator it = sessions_.find(p_peer_id);
	if (it) {
		return it->value;
	}

	Session s;
	s.peer_id = p_peer_id;
	sessions_.insert(p_peer_id, s);
	return sessions_[p_peer_id];
}

void Dispatcher::_drop_session(int p_peer_id) {
	sessions_.erase(p_peer_id);

	// 快照是按 peer 存的，peer 走了必须擦掉：否则 peer_id 复用时
	// 新连接会拿到旧会话的 tools.list（能力位不同 = 越权可见）。
	// 快照里没有任何引擎对象，删除只是释放几个 std::string，不会碰主线程状态。
	_fast_remove_snapshot(p_peer_id);
}

bool Dispatcher::_is_visible(const Session &p_session, const ToolDef &p_def) const {
	if (!p_session.capabilities.has("*") && !p_session.capabilities.has(String::utf8(p_def.capability))) {
		return false;
	}

	// 撤销不可用 → 所有会进撤销栈的工具一律不可见。
	//
	// 为什么是"隐藏"而不是"调用时报错"：tools.list 是 agent 推断自己能力边界的
	// 唯一来源。如果它看得见 scene.node.delete 却每次调用都失败，它会把这当成
	// 网络或参数问题反复重试；而看不见的工具，它压根不会尝试。
	//
	// 为什么这条门槛在能力位之后：能力位是"你被允许做什么"，撤销栈是
	// "这个引擎现在能不能撤销"。两者都满足才可写——没撤销的写工具给 LLM 用
	// 是危险的，一次误删就回不来。
	if (p_def.undo && !p_def.undo_optional && !is_undo_available()) {
		return false;
	}

	// 编辑器专属工具在**游戏进程**里一律不可见。
	//
	// 判据是能力位前缀 "editor."（specs/capabilities.toml 里正是这么分组的：
	// editor.scene / editor.select / editor.undo / editor.ui.read / editor.ui.write /
	// editor.ui.input / editor.ui.dialog）。这些工具实现全体依赖 EditorNode ——
	// EditorInterface 这个单例在游戏进程里**非空**，但它的转发方法全是
	// EditorNode::get_singleton()->... 的裸解引用（editor/editor_interface.cpp:105 /
	// :421 / :435 / :745 / :749 / :759）。2026-11-18 实测：游戏模式一启动就在
	// 采集 EditorSelection 时 0xC0000005。
	//
	// 为什么"隐藏"而不是"调用时报错"：理由与上面撤销那条完全一样 —— tools.list
	// 是 agent 推断自己边界的唯一来源。看得见却每次必崩/必错，agent 只会把它
	// 当成网络或参数问题反复重试。
	//
	// 注意子进程场景：编辑器"运行项目"时起的是**另一个游戏进程**，那里
	// is_editor_hint() 也是 false，所以这条规则对 game-run 子进程同样成立
	// （它本来也拿不到自己的编辑器）。
	const String capability(p_def.capability);
	if (capability.begins_with("editor.")) {
		const Engine *engine = Engine::get_singleton();
		if (engine == nullptr || !engine->is_editor_hint()) {
			return false;
		}
	}

	// runtime 的控制/注入类工具只在游戏进程可见：编辑器里没有"正在跑的游戏"。
	if (String(p_def.tool_namespace != nullptr ? p_def.tool_namespace : "") == "runtime") {
		const String cap(p_def.capability != nullptr ? p_def.capability : "");
		const Engine *engine = Engine::get_singleton();
		if ((cap == "engine.control" || cap == "input") && engine != nullptr && engine->is_editor_hint()) {
			return false;
		}
	}
	return true;
}

String Dispatcher::_visible_etag(const Session &p_session) const {
	LocalVector<const ToolDef *> tools;
	registry_.list_sorted(tools);

	uint32_t h = 2166136261u;
	for (const ToolDef *def : tools) {
		if (!_is_visible(p_session, *def)) {
			continue;
		}
		h = fnv1a(h, String::utf8(def->name));
		h = fnv1a(h, String::utf8(def->capability));
	}

	// 协议版本进 etag：协议升级后即使工具集不变，控制面也该重新拉一次 schema。
	return vformat("t%d-%s", rpc::kProtocolVersion, hex8(h));
}

Dictionary Dispatcher::_limits_dict() const {
	Dictionary limits;
	limits["max_pending_requests_per_peer"] = limits_.max_pending_requests_per_peer;
	limits["max_request_timeout_ms"] = limits_.max_request_timeout_ms;
	limits["max_batch_size"] = limits_.max_batch_size;
	limits["max_frame_bytes"] = rpc::kMaxFrameBytes;
	limits["max_tree_nodes_returned"] = limits_.max_tree_nodes_returned;
	limits["main_thread_budget_us_per_frame"] = limits_.main_thread_budget_us_per_frame;
	limits["max_resource_leases"] = handles_.max_leases();
	return limits;
}

// ---------------------------------------------------------------------------
// 线程无关方法的快照（主线程生成，IO 线程只读）
// ---------------------------------------------------------------------------
//
// 为什么要预渲染成字符串而不是存 Dictionary：
// 4.4+ 的 RefCounted 引用计数**不是原子**的，一个 String/Dictionary 被两个线程
// 同时拷贝就会把计数器踩坏（偶发、不可复现、难查）。所以跨线程的这一份数据里
// 只能有 std::string，IO 线程只做拼接，永远不碰 Variant。
//
// 为什么是"握手时一次性生成"而不是每次请求现算：
// tools.list 的 params 档要遍历 78 个工具、每个都建 Dictionary，几百微秒起步，
// 而快路径的意义就是把 p50 压到 3 ms 以下。可见性只在两个时刻变——握手定下
// 能力位、撤销栈从不可用变可用——所以只需要在这两处重建。

void Dispatcher::_rebuild_fast_snapshot(int p_peer_id) {
	const HashMap<int, Session>::ConstIterator it = sessions_.find(p_peer_id);
	if (!it) {
		return;
	}
	const Session &s = it->value;
	if (!s.handshaked) {
		// 没握手就没有能力位，谈不上"可见工具集"。等握手时再建。
		return;
	}

	LocalVector<const ToolDef *> tools;
	registry_.list_sorted(tools);

	Vector<String> names;
	Vector<String> entries;
	Vector<String> schemas;
	int visible = 0;
	for (const ToolDef *def : tools) {
		if (!_is_visible(s, *def)) {
			continue;
		}
		visible++;
		names.push_back(String::utf8(def->name));
		// 与 _method_tools_list 的 params 档共用同一个 _tool_entry()：
		// 快路径与主路径给出的字段必须完全一致，否则 agent 会因为"同一个方法
		// 两次调用形状不同"而解析失败（这种 bug 极难从日志看出来）。
		entries.push_back(JSON::stringify(_tool_entry(*def)));
		schemas.push_back(JSON::stringify(build_tool_schema(*def)));
	}

	_fast_install_snapshot(p_peer_id, s.session_id, _visible_etag(s), visible, names, entries, schemas);
}

void Dispatcher::_rebuild_all_fast_snapshots() {
	// 同一把锁里不做事：先拷出 peer_id 列表，再逐个重建（重建要遍历注册表，
	// 也要建 Variant，慢且不能持锁）。
	Vector<int> peers;
	for (const KeyValue<int, Session> &kv : sessions_) {
		if (kv.value.handshaked) {
			peers.push_back(kv.key);
		}
	}
	for (int i = 0; i < peers.size(); i++) {
		_rebuild_fast_snapshot(peers[i]);
	}
}

// ---------------------------------------------------------------------------
// 帧校验
// ---------------------------------------------------------------------------

bool Dispatcher::_check_frame(const Dictionary &p_msg, String &r_method, Variant &r_id, bool &r_has_id,
		rpc::ErrorCode &r_error, String &r_message, Dictionary &r_data) const {
	r_has_id = false;

	const Variant *v_jsonrpc = p_msg.getptr("jsonrpc");
	if (v_jsonrpc == nullptr || v_jsonrpc->get_type() != Variant::STRING ||
			String(*v_jsonrpc) != String::utf8(rpc::kWireVersion)) {
		r_error = rpc::ErrorCode::InvalidRequest;
		r_message = vformat(String::utf8("jsonrpc 必须是 \"%s\""), String::utf8(rpc::kWireVersion));
		return false;
	}

	const Variant *v_method = p_msg.getptr("method");
	if (v_method == nullptr || v_method->get_type() != Variant::STRING) {
		r_error = rpc::ErrorCode::InvalidRequest;
		r_message = String::utf8("缺少 method，或 method 不是字符串");
		return false;
	}
	r_method = *v_method;

	const Variant *v_id = p_msg.getptr("id");
	if (v_id != nullptr) {
		r_has_id = true;
		// JSON-RPC 2.0 §4：id 是 String / Number / Null。
		//
		// 绝不能用 "!= Variant::INT" 判非法：Godot 的 JSON 解析把**每一个**数字都
		// 存成 FLOAT（core/io/json.cpp:393 读成 double，:448-449 直接塞进 Variant）。
		// 客户端发 {"id": 1}，到这里是 FLOAT 1.0。若按 INT 判合法，每个请求都会被
		// 判成 invalid_request，而且回包只能带 id:null ——客户端永远匹配不上自己那条
		// 请求，只会等到超时，排查时看不到任何有用信息。
		const Variant::Type t = v_id->get_type();
		if (t != Variant::INT && t != Variant::FLOAT && t != Variant::STRING && t != Variant::NIL) {
			r_id = *v_id;
			r_error = rpc::ErrorCode::InvalidRequest;
			r_message = String::utf8("id 必须是字符串或数字");
			return false;
		}
		// 整数值的 FLOAT 归一化成 INT：线上输出 "id":1 而不是 "id":1.0。
		// 这不是洁癖：严格客户端（比如以后 Rust 控制面用 i64 反序列化 id）遇到
		// 1.0 会直接失败，而宽松客户端（Python）会让两边行为悄悄分叉。
		r_id = normalize_json_integer(*v_id);
	}

	const Variant *v_params = p_msg.getptr("params");
	if (v_params != nullptr && v_params->get_type() != Variant::NIL && v_params->get_type() != Variant::DICTIONARY) {
		r_error = rpc::ErrorCode::InvalidParams;
		r_message = String::utf8("params 必须是对象（不接受的写法：数组、裸值）");
		return false;
	}

	return true;
}

// ---------------------------------------------------------------------------
// 响应构造
// ---------------------------------------------------------------------------

Dictionary Dispatcher::_result(const Variant &p_id, const Variant &p_value) {
	Dictionary r;
	r["jsonrpc"] = String::utf8(rpc::kWireVersion);
	r["id"] = p_id;
	r["result"] = p_value;
	return r;
}

Dictionary Dispatcher::_error(const Variant &p_id, rpc::ErrorCode p_code, const String &p_message, const Dictionary &p_data) {
	Dictionary data = p_data;

	// error_name / hint / retry 一律由生成物提供，禁止在别处手写。
	// 这是 "错误码数值只许出现在 errors.gen.h" 的延伸：连人话也只许有一处。
	const char *code_name = rpc::error_name(p_code);
	if (code_name != nullptr) {
		data["error_name"] = String::utf8(code_name);
	}
	const char *hint = rpc::error_hint(p_code);
	if (hint != nullptr) {
		data["hint"] = String::utf8(hint);
	}
	const char *retry = rpc::error_retry(p_code);
	if (retry != nullptr) {
		data["retry"] = String::utf8(retry);
	}

	Dictionary err;
	err["code"] = rpc::wire_code(p_code);
	if (p_message.is_empty()) {
		const char *default_message = rpc::error_message(p_code);
		err["message"] = String::utf8(default_message != nullptr ? default_message : "");
	} else {
		err["message"] = p_message;
	}
	err["data"] = data;

	Dictionary r;
	r["jsonrpc"] = String::utf8(rpc::kWireVersion);
	r["id"] = p_id;
	r["error"] = err;
	return r;
}

// ---------------------------------------------------------------------------
// 入站
// ---------------------------------------------------------------------------

Dictionary Dispatcher::on_message(int p_peer_id, const Dictionary &p_msg) {
	requests_total_.fetch_add(1, std::memory_order_relaxed);
	_refresh_stat_mirrors();

	String method;
	Variant id;
	bool has_id = false;
	rpc::ErrorCode frame_error = rpc::ErrorCode::InvalidRequest;
	String frame_message;
	Dictionary frame_data;

	if (!_check_frame(p_msg, method, id, has_id, frame_error, frame_message, frame_data)) {
		errors_total_.fetch_add(1, std::memory_order_relaxed);
		// 结构错误立刻回：这类错误不碰引擎状态，不需要等主线程。
		return _error(has_id ? id : Variant(), frame_error, frame_message, frame_data);
	}

	// 内联模式：没有 sink（单测 / --headless 自检）。直接执行并返回响应。
	if (sink_ == nullptr) {
		ExecOut out = _execute(p_peer_id, p_msg);
		return out.response;
	}

	Session &s = _session(p_peer_id);

	// 生产路径的快路径：当前没积压（队列空且本会话没有在飞请求）就直接执行、
	// 立刻经 sink 回包。
	//
	// 为什么不无条件入队：队列的排空只能由宿主每帧调用 on_frame() 驱动，而那是
	// 一个我们无法强制的契约。M1 的 runtime 每帧只 pump 了 io（ws->poll），没有
	// pump dispatch，于是入队的请求会永远躺在队列里，直到握手超时把连接踢掉
	// （实测：agent.hello 入队后 5000ms 无响应 → 1008 agent.hello timeout）。
	// 常态下"一个请求在飞"时入队/出队只是把延迟从同一帧推迟到下一帧，换来的
	// 却是正确性依赖外部泵；所以只有真出现同帧积压才落队列，由 on_frame 按预算
	// 摊销——那才是每帧预算机制真正要保护的场景。
	if (queue_head_ >= int(queue_.size()) && s.pending == 0) {
		ExecOut out = _execute(p_peer_id, p_msg);

		if (out.close_after) {
			// 需要断开的响应（版本不符、重复握手）：io 的"回包后断开"只覆盖
			// 握手前违规那一种情形，所以这里自己发完再关，并返回空字典避免重发。
			_send_exec_out(p_peer_id, out);
			sink_->close_peer(p_peer_id, out.close_code, out.close_reason);
			return Dictionary();
		}

		// 二进制旁路必须由这里发：普通路径把 Dictionary 交回 io，而 io 只认识文本。
		// 先发 JSON 再发二进制，返回空字典表示"io 不必再回包"。
		if (!out.binary.is_empty()) {
			_send_exec_out(p_peer_id, out);
			return Dictionary();
		}

		// 常规响应**交回 io 发送**，不要自己走 sink：
		// ws_server.cpp:558 用"on_message 返回了 result"作为握手成功的判据，
		// 自己直接把包塞进 sink 会让 io 看不到 result，peer 永远不会变成
		// handshaked，5 秒后照样以 "agent.hello timeout" 被踢掉（实测过）。
		return out.response;
	}

	// 有积压：入队，由主线程 on_frame 按预算执行。
	if (s.pending >= limits_.max_pending_requests_per_peer) {
		errors_total_.fetch_add(1, std::memory_order_relaxed);
		Dictionary data;
		data["limit"] = limits_.max_pending_requests_per_peer;
		data["actual"] = s.pending;
		return _error(has_id ? id : Variant(), rpc::ErrorCode::Busy, String(), data);
	}

	s.pending++;

	Queued q;
	q.peer_id = p_peer_id;
	q.msg = p_msg;
	queue_.push_back(q);

	// 空字典 = "io 不必回包"。真正的响应稍后由 on_frame 通过 sink 发出。
	return Dictionary();
}

bool Dispatcher::peer_handshaked(int p_peer_id) const {
	// 会话不存在 = 没握过手（也可能是已断开）。两种情况 io 都该按"未握手"处理。
	const HashMap<int, Session>::ConstIterator it = sessions_.find(p_peer_id);
	if (!it) {
		return false;
	}
	return it->value.handshaked;
}

void Dispatcher::on_peer_gone(int p_peer_id) {
	// 先回收句柄租约再删会话：租约表是全局的，会话没了但租约还在会把配额慢慢吃光。
	handles_.release_peer(p_peer_id);
	_drop_session(p_peer_id);

	// 事件订阅也必须跟着 peer 一起消失。不清理的后果不是"多发几条"，而是：
	// peer_id 会被 io/ 复用，下一个连上来的人会凭空收到上一个人的事件
	// （它没订阅过），同时限流时间戳还挂着，它的前几条事件会被莫名挡掉。
	if (hub_ != nullptr) {
		hub_->peer_gone(p_peer_id);
	}

	_refresh_stat_mirrors();
}

uint64_t Dispatcher::on_frame(uint64_t p_budget_us) {
	const uint64_t start = OS::get_singleton()->get_ticks_usec();

	while (queue_head_ < int(queue_.size())) {
		// 预算检查放在执行**之前**：宁可这一帧少做一个请求，
		// 也不要做过一个之后才超预算（docs/08 §4 的每帧预算就是这么定的）。
		if (OS::get_singleton()->get_ticks_usec() - start >= p_budget_us) {
			break;
		}

		const Queued q = queue_[queue_head_++];
		ExecOut out = _execute(q.peer_id, q.msg);

		if (sink_ != nullptr) {
			_send_exec_out(q.peer_id, out);
			if (out.close_after) {
				sink_->close_peer(q.peer_id, out.close_code, out.close_reason);
			}
		}
	}

	// 队头积压到一定量再整体前移，避免每条请求都 O(n) 搬移。
	if (queue_head_ >= 128) {
		_compact_queue();
	}

	// 撤销可用性会中途变化（编辑器在 SCENE 级初始化之后才建好撤销栈，实测是从
	// false 变 true）。它是可见性的第二道门槛，一变就有一批工具进出 tools.list，
	// 所以快照必须重建——否则快路径会一直用握手那一刻的旧工具集。
	// 每帧比一次的成本是一个函数指针调用，可以忽略。
	const bool undo_now = is_undo_available();
	if (undo_now != fast_last_undo_available_) {
		fast_last_undo_available_ = undo_now;
		_rebuild_all_fast_snapshots();
	}

	// 快路径要读的计数镜像在这里刷新：on_frame 是每帧必经的收敛点，
	// 在这里刷一次就能保证 agent.stats 的数字最多滞后一帧。
	_refresh_stat_mirrors();
	_refresh_events_stats();

	// 引擎内 LLM 循环每帧推一步。放在这里（而不是 io/ 或 runtime/）：它和
	// 工具执行共用同一份确认门与能力位状态，而这两样只有本类持有。
	// 失败一步只会记进 llm_error_，不影响本帧其它请求。
	llm_tick();

	const uint64_t used = OS::get_singleton()->get_ticks_usec() - start;
	if (skip_next_frame_sample_) {
		skip_next_frame_sample_ = false;
	} else {
		frame_budget_used_us_.observe(used);
	}
	return used;
}

void Dispatcher::_compact_queue() {
	if (queue_head_ == 0) {
		return;
	}
	if (queue_head_ >= int(queue_.size())) {
		queue_.clear();
		queue_head_ = 0;
		return;
	}

	LocalVector<Queued> rest;
	rest.reserve(int(queue_.size()) - queue_head_);
	for (int i = queue_head_; i < int(queue_.size()); i++) {
		rest.push_back(queue_[i]);
	}

	queue_.clear();
	for (uint32_t i = 0; i < rest.size(); i++) {
		queue_.push_back(rest[i]);
	}
	queue_head_ = 0;
}

// ---------------------------------------------------------------------------
// 执行
// ---------------------------------------------------------------------------

Dispatcher::ExecOut Dispatcher::_execute(int p_peer_id, const Dictionary &p_msg) {
	const uint64_t t0 = OS::get_singleton()->get_ticks_usec();
	ExecOut out = _execute_inner(p_peer_id, p_msg);
	request_latency_us_.observe(OS::get_singleton()->get_ticks_usec() - t0);
	return out;
}

Dispatcher::ExecOut Dispatcher::_execute_inner(int p_peer_id, const Dictionary &p_msg) {
	ExecOut out;

	String method = p_msg["method"]; // _check_frame 已保证存在且是字符串

	Variant id;
	const bool has_id = p_msg.has("id");
	if (has_id) {
		id = p_msg["id"];
	}

	Dictionary params;
	if (p_msg.has("params")) {
		const Variant &pv = p_msg["params"];
		if (pv.get_type() == Variant::DICTIONARY) {
			params = pv;
		}
	}

	Session &s = _session(p_peer_id);
	if (s.pending > 0) {
		s.pending--;
	}

	// 记下"正在执行的是哪条请求"，跑完再恢复。$/cancel 靠它区分
	// "还在队列里（能取消）"和"已经在跑（取消不了）"。
	// 保存/恢复而不是只置位：万一将来出现重入（工具内部再走一次分发），
	// 恢复外层比留下一个错的 id 安全。
	const bool saved_in_flight = in_flight_active_;
	const Variant saved_in_flight_id = in_flight_id_;
	const int saved_in_flight_peer = in_flight_peer_;
	in_flight_active_ = has_id;
	if (has_id) {
		in_flight_id_ = id;
	}
	in_flight_peer_ = p_peer_id;

	const uint64_t t_call = OS::get_singleton()->get_ticks_usec();
	CallResult cr = _route(s, method, params, id, has_id);
	const uint64_t call_usec = OS::get_singleton()->get_ticks_usec() - t_call;

	in_flight_active_ = saved_in_flight;
	in_flight_id_ = saved_in_flight_id;
	in_flight_peer_ = saved_in_flight_peer;
	if (!cr.ok) {
		errors_total_.fetch_add(1, std::memory_order_relaxed);
	}

	// 记一条"最近调用"给编辑器面板。放在这里而不是 _route 内部：_route 有
	// 多条退出路径（校验失败、能力位不足、工具自己失败），只有这一处能看到
	// 全部结果，也就不会漏记。
	{
		String tool_name;
		if (method == String::utf8(rpc::kMethodToolsCall) && params.has("name")) {
			const Variant &nm = params["name"];
			if (nm.get_type() == Variant::STRING) {
				tool_name = nm;
			}
		}
		_record_call(method, tool_name, cr, call_usec);
	}

	if (!has_id) {
		// 通知：执行副作用，但绝不回包（JSON-RPC 2.0 §4.1）。
		out.response = Dictionary();
	} else if (cr.ok) {
		out.response = _result(id, cr.value);
	} else {
		out.response = _error(id, cr.error, cr.message, cr.data);
	}

	out.close_after = cr.close_after;
	out.close_code = cr.close_code;
	out.close_reason = cr.close_reason;
	out.binary = cr.binary;
	out.binary_stream_id = cr.binary_stream_id;
	return out;
}

Dispatcher::CallResult Dispatcher::_route(Session &r_session, const String &p_method, const Dictionary &p_params,
		const Variant &p_request_id, bool p_has_request_id) {
	const StringName m(p_method);

	// agent.hello 是唯一允许在握手前调用的方法。
	if (m == StringName(rpc::kMethodAgentHello)) {
		return _method_hello(r_session, p_params);
	}

	if (!r_session.handshaked) {
		// specs/protocol.toml [connection]：unauthenticated_methods = ["agent.hello"]，
		// pre_handshake_error = -32003（capability_denied），pre_handshake_policy = reply_then_close。
		// 用 capability_denied 而不是 precondition_failed：语义上"你还没拿到任何能力位"，
		// 而且 agent 对这个错误码的处理是"去补权限/握手"，与其他无关。
		CallResult cr;
		cr.ok = false;
		cr.error = rpc::ErrorCode::CapabilityDenied;
		cr.message = String::utf8("握手前只允许调用 agent.hello");
		cr.data["need"] = "handshake";
		// Array::make 不存在于 4.8（core/variant/array.h 只有 create_read_only），
		// 所以逐项 push_back：显式三步胜过猜一个不存在的静态工厂。
		Array allowed;
		allowed.push_back(String::utf8(rpc::kMethodAgentHello));
		cr.data["allowed"] = allowed;
		// 回错误再断开：直接断连客户端拿不到原因，会误判成网络抖动并重试。
		cr.close_after = true;
		cr.close_code = 1008; // WebSocket: policy violation
		cr.close_reason = String::utf8("handshake required");
		return cr;
	}

	if (m == StringName(rpc::kMethodToolsList)) {
		return _method_tools_list(r_session, p_params);
	}
	if (m == StringName(rpc::kMethodToolsSchema)) {
		return _method_tools_schema(r_session, p_params);
	}
	if (m == StringName(rpc::kMethodToolsCall)) {
		return _method_tools_call(r_session, p_params, p_request_id, p_has_request_id);
	}
	if (m == StringName(rpc::kMethodToolsBatch)) {
		return _method_tools_batch(r_session, p_params, p_request_id, p_has_request_id);
	}
	if (m == StringName(rpc::kMethodAgentStats)) {
		return _method_stats(r_session, p_params);
	}
	if (m == StringName(rpc::kMethodAgentBye)) {
		CallResult cr;
		cr.ok = true;
		Dictionary r;
		r["closed"] = true;
		cr.value = r;
		cr.close_after = true;
		cr.close_code = 1000;
		cr.close_reason = p_params.has("reason") ? String(p_params["reason"]) : String::utf8("agent.bye");
		return cr;
	}
	if (m == StringName(rpc::kMethodAgentSubscribe)) {
		return _method_agent_subscribe(r_session, p_params);
	}
	if (m == StringName(rpc::kMethodAgentUnsubscribe)) {
		return _method_agent_unsubscribe(r_session, p_params);
	}
	if (m == StringName(rpc::kMethodCancel)) {
		return _method_cancel(r_session, p_params);
	}
	// agent.llm.*：引擎内模型循环。四个方法都要求"这个会话本来就能改工程"，
	// 理由见 _llm_may_run：只读会话不该能拿用户的钱包去跑模型。
	if (m == StringName(rpc::kMethodAgentLlmConfig)) {
		return _method_llm_config(r_session, p_params);
	}
	if (m == StringName(rpc::kMethodAgentLlmStart)) {
		return _method_llm_start(r_session, p_params);
	}
	if (m == StringName(rpc::kMethodAgentLlmState)) {
		return _method_llm_state(r_session, p_params);
	}
	if (m == StringName(rpc::kMethodAgentLlmCancel)) {
		return _method_llm_cancel(r_session, p_params);
	}
	if (m == StringName(rpc::kMethodProgress)) {
		// $/progress 的方向是服务端 → 客户端（specs/protocol.toml、docs/05 §6）：客户端
		// 调它属于方向用错，不是"服务端不支持"。以前这里返回空成功，等于告诉调用方
		// "进度我收到了"而服务端什么都不做，比报错更容易让实现方走错。用 unsupported
		// （-32009）而非 method_not_found（-32601）：方法存在，只是不在这个方向上。
		CallResult cr;
		cr.ok = false;
		cr.error = rpc::ErrorCode::Unsupported;
		cr.message = String::utf8("$/progress 是服务端发往客户端的通知，客户端不应调用它");
		cr.data["direction"] = "server_to_client";
		cr.data["method"] = p_method;
		return cr;
	}

	CallResult cr;
	cr.ok = false;
	cr.error = rpc::ErrorCode::MethodNotFound;
	cr.data["method"] = p_method;
	return cr;
}

// ---------------------------------------------------------------------------
// $/cancel
//
// 真实语义（尽力而为，**不是**"取消一定成功"）：
//
//   1. 目标还在队列里、一次都没开始执行 → 直接从队列摘掉，工具不会被调用，
//      并按 docs/05 §6 给**原请求的 id** 回 -32004 cancelled。这是唯一能保证
//      "什么都没发生"的取消，所以返回值里写 effect = "not_executed"。
//
//   2. 目标正在执行 → 回 canceled = false / reason = "already_running"。
//      工具是同步函数指针（ToolFn），没有协作式取消点；从外部打断一个正在跑的
//      同步调用，C++ 里只有强杀线程/信号这类手段，而它们会在引擎里留下写了一半
//      的节点树。所以这里**如实说不能取消**：假装成功会让客户端把随后那条真实
//      回包当噪声丢掉，可工具其实已经把场景改了。
//
//   3. id 不存在（已完成 / 从未有过 / 属于别的 peer）→ not_found。
//
// 为什么必须校验 peer：JSON-RPC 的 id 只在**一条连接内**唯一。只按 id 匹配等于
// 让一个客户端能取消另一个客户端（或另一个会话）的请求——那是一个越权洞。
//
// 边界：内联模式（sink_ == nullptr）下队列恒为空（on_message 在 sink 为空时
// 直接执行，不入队），所以"从队列摘除"这条路径走不到，只会回 already_running
// 或 not_found。这是内联模式的性质，不是遗漏。

// ---------------------------------------------------------------------------
// 跨线程计数镜像
// ---------------------------------------------------------------------------

void Dispatcher::_refresh_stat_mirrors() {
	// 这些值是主线程独占的（sessions_ / queue_ / handles_ 都不是线程安全的），
	// 而 agent.stats 的快路径要在 IO 线程读它们，所以刷一份原子镜像。
	//
	// 代价与取舍：最多滞后一帧。真正精确的做法是让 agent.stats 回主线程，
	// 但那正好丢掉整条快路径的收益——而 agent.stats 本来就是"抓取瞬间的观测值"，
	// 一帧的滞后不影响任何决策（它不会用 peers 的数量做控制流）。
	stat_handles_.store(handles_.handle_count(), std::memory_order_relaxed);
	stat_leases_.store(handles_.lease_count(), std::memory_order_relaxed);
	stat_peers_.store(sessions_.size(), std::memory_order_relaxed);
	stat_queued_.store(int(queue_.size()) - queue_head_, std::memory_order_relaxed);
}

void Dispatcher::_refresh_events_stats() {
	if (hub_ == nullptr) {
		return;
	}
	// 每帧序列化一次不值：events 统计有 20 多个键、含三个数组，而它只是"抓取瞬间的
	// 观测值"，没有人会拿它做控制流。30 帧（60 fps 下约 0.5 s）够用，也不会把
	// JSON 序列化塞进每帧预算（docs/08）。
	constexpr uint64_t kRefreshTicks = 30;
	if ((++events_stats_tick_ % kRefreshTicks) != 0) {
		return;
	}
	const String text = JSON::stringify(hub_->get_stats());
	std::string next(text.utf8().get_data());
	{
		std::lock_guard<std::mutex> lock(events_stats_mutex_);
		events_stats_json_ = next;
	}
}

// ---------------------------------------------------------------------------
// agent.hello
// ---------------------------------------------------------------------------

Dispatcher::CallResult Dispatcher::_method_hello(Session &r_session, const Dictionary &p_params) {
	CallResult cr;

	if (r_session.handshaked) {
		cr.ok = false;
		cr.error = rpc::ErrorCode::InvalidRequest;
		cr.message = String::utf8("重复握手。一个连接只允许成功握手一次");
		return cr;
	}

	// protocol_version 接受整数或字符串：控制面是手写 JSON 时两种写法都很常见，
	// 因为我们不接受别的类型就把一条合法意图判成错误，不值得。
	if (!p_params.has("protocol_version")) {
		cr.ok = false;
		cr.error = rpc::ErrorCode::InvalidParams;
		cr.message = String::utf8("缺少 protocol_version");
		cr.data["param"] = "protocol_version";
		return cr;
	}

	const Variant &pv = p_params["protocol_version"];
	// 用 int64_t 一路到底，不要收窄到 int：客户端发 "99999999999999" 时
	// to_int() 会给出 10^14 量级的值，截断成 int 有可能恰好等于 kProtocolVersion，
	// 那就把一个明显的垃圾版本号放过去了。
	int64_t client_version = 0;
	// 同样要过 coerce_int：客户端写 {"protocol_version": 1} 到这里是 FLOAT 1.0。
	int64_t raw_version = 0;
	if (coerce_int(pv, raw_version)) {
		client_version = raw_version;
	} else if (pv.get_type() == Variant::STRING) {
		client_version = String(pv).to_int();
	} else {
		cr.ok = false;
		cr.error = rpc::ErrorCode::InvalidParams;
		cr.message = String::utf8("protocol_version 必须是整数或字符串");
		cr.data["param"] = "protocol_version";
		cr.data["got"] = pv;
		return cr;
	}

	if (client_version != rpc::kProtocolVersion) {
		cr.ok = false;
		cr.error = rpc::ErrorCode::VersionMismatch;
		cr.data["client"] = client_version;
		cr.data["server"] = rpc::kProtocolVersion;
		cr.data["engine"] = Engine::get_singleton()->get_version_info();
		// 版本不兼容就断开：让协议版本不对的客户端继续连着发请求，
		// 只会产生一堆难以归因的 invalid_params。
		cr.close_after = true;
		cr.close_code = 1002; // WebSocket: protocol error
		cr.close_reason = String::utf8("protocol version mismatch");
		return cr;
	}

	// 能力位协商：请求集合 ∩ 启动集合。超出的部分**报错而不是静默降级**，
	// 因为静默降级会让 agent 以为拿到写权限了，然后在第一次写的时候失败。
	HashSet<String> granted;
	Array missing;

	const bool has_request = p_params.has("requested_capabilities");
	const Variant &req = has_request ? p_params["requested_capabilities"] : Variant();
	if (!has_request || req.get_type() == Variant::NIL) {
		for (const String &cap : launch_capabilities_) {
			granted.insert(cap);
		}
	} else if (req.get_type() != Variant::ARRAY) {
		cr.ok = false;
		cr.error = rpc::ErrorCode::InvalidParams;
		cr.message = String::utf8("requested_capabilities 必须是字符串数组");
		cr.data["param"] = "requested_capabilities";
		return cr;
	} else {
		const Array requested = req;
		for (int i = 0; i < requested.size(); i++) {
			const Variant &item = requested[i];
			if (item.get_type() != Variant::STRING) {
				cr.ok = false;
				cr.error = rpc::ErrorCode::InvalidParams;
				cr.message = String::utf8("requested_capabilities 的元素必须是字符串");
				cr.data["param"] = "requested_capabilities";
				cr.data["got"] = item;
				return cr;
			}
			const String cap = item;
			if (launch_capabilities_.has("*") || launch_capabilities_.has(cap)) {
				granted.insert(cap);
			} else {
				missing.push_back(cap);
			}
		}
	}

	if (!missing.is_empty()) {
		cr.ok = false;
		cr.error = rpc::ErrorCode::CapabilityDenied;
		// 数字从启动档现算，别写死：只读档从 6 加到 7 时这行文案曾经没跟上，
	// 真机报错会照抄错数字，agent 于是以为自己少数了一个能力位。
	//
	// 报的是各档**去重后的实得总数**（7 / 15 / 23），不是各组元素个数（7 / 8 / 8）：
	// fs.write 同时在写入组与危险组，危险档还额外叠了反射创建 1 个，
	// "组大小"与"agent 实际拿到多少"是两个数——文案必须报后者，
	// 否则 agent 照着组大小去数，永远对不上自己手里的 granted。
	HashSet<String> read_only_set;
	for (int i = 0; i < kReadOnlyCapabilityCount; i++) {
		read_only_set.insert(String::utf8(kReadOnlyCapabilities[i]));
	}
	HashSet<String> write_set(read_only_set);
	for (int i = 0; i < kEditorWriteCapabilityCount; i++) {
		write_set.insert(String::utf8(kEditorWriteCapabilities[i]));
	}
	HashSet<String> danger_set(write_set);
	for (int i = 0; i < kDangerCapabilityCount; i++) {
		danger_set.insert(String::utf8(kDangerCapabilities[i]));
	}
	for (int i = 0; i < kReflectCreateCapabilityCount; i++) {
		danger_set.insert(String::utf8(kReflectCreateCapabilities[i]));
	}
	cr.message = vformat(
			String::utf8("申请的能力位超出启动层上限（当前启动档只读 %d 个、写 %d 个、危险 %d 个；写能力需 --agent-write，危险能力需 --agent-allow-danger）"),
			read_only_set.size(), write_set.size(), danger_set.size());
		cr.data["missing"] = missing;
		return cr;
	}

	r_session.capabilities = granted;
	r_session.handshaked = true;

	// session_id 是**标识**不是密钥：M1 的 token 校验还没实现
	// （specs/protocol.toml [connection].token_required = false），
	// 所以不要把它当成鉴权凭据。
	const uint64_t salt = OS::get_singleton()->get_ticks_usec();
	r_session.session_id = vformat(
			"%s-%s",
			hex8(uint32_t(uint64_t(r_session.peer_id) * 2654435761u)),
			hex8(uint32_t(salt ^ (salt >> 32))));

	Array caps_sorted;
	{
		Vector<String> tmp;
		for (const String &cap : r_session.capabilities) {
			tmp.push_back(cap);
		}
		tmp.sort();
		for (const String &cap : tmp) {
			caps_sorted.push_back(cap);
		}
	}

	LocalVector<const ToolDef *> tools;
	registry_.list_sorted(tools);
	int visible_count = 0;
	for (const ToolDef *def : tools) {
		if (_is_visible(r_session, *def)) {
			visible_count++;
		}
	}

	Dictionary r;
	r["session_id"] = r_session.session_id;
	r["engine"] = Engine::get_singleton()->get_version_info();
	r["mode"] = Engine::get_singleton()->is_editor_hint() ? String("editor") : String("game");
	r["capabilities"] = caps_sorted;
	r["tools_etag"] = _visible_etag(r_session);
	r["tool_count"] = visible_count;
	r["limits"] = _limits_dict();

	// 握手成功 = 能力位定下来了 = 可见工具集定下来了。线程无关方法的快照
	// 在这一刻生成（之后只有撤销可用性变化才会重建）。
	//
	// 为什么不在构造时做：构造发生在 SCENE 级初始化，那时编辑器还没起来，
	// 撤销可用性是 false，生成的快照会漏掉全部写工具。
	_rebuild_fast_snapshot(r_session.peer_id);
	_refresh_stat_mirrors();

	cr.value = r;
	return cr;
}

// ---------------------------------------------------------------------------
// tools.list
// ---------------------------------------------------------------------------

Dispatcher::CallResult Dispatcher::_method_tools_list(const Session &r_session, const Dictionary &p_params) const {
	CallResult cr;

	// 默认 params 而不是 names：agent 握完手第一件事就是"我能调什么、要传什么"，
	// 只给名字它还得再问一次——这一轮往返几乎每次会话都会发生，所以默认值就该
	// 是"够用"的那一档。names 留给"只要确认某工具在不在"的场景，省带宽。
	String detail = "params";
	if (p_params.has("detail")) {
		if (p_params["detail"].get_type() != Variant::STRING) {
			cr.ok = false;
			cr.error = rpc::ErrorCode::InvalidParams;
			cr.data["param"] = "detail";
			return cr;
		}
		detail = p_params["detail"];
	}
	if (detail != "names" && detail != "params" && detail != "schema") {
		cr.ok = false;
		cr.error = rpc::ErrorCode::InvalidParams;
		cr.message = String::utf8("detail 只允许 names | params | schema");
		cr.data["param"] = "detail";
		cr.data["got"] = detail;
		return cr;
	}

	String ns;
	if (p_params.has("namespace")) {
		if (p_params["namespace"].get_type() != Variant::STRING) {
			cr.ok = false;
			cr.error = rpc::ErrorCode::InvalidParams;
			cr.data["param"] = "namespace";
			return cr;
		}
		ns = p_params["namespace"];
	}

	const String etag = _visible_etag(r_session);

	// etag 未变 → 只回 {unchanged:true, etag}，**不带 tools/count**：
	// 这两个字段一出现，调用方就得判断"是空的还是没重算"，而 unchanged 的语义
	// 本来就是"沿用你手里那份"。这是 docs/08 §3 里"减少往返"的第一手段：
	// 控制面每次会话开始时拉一遍，之后靠 etag 判断要不要重新拉。
	if (p_params.has("etag") && p_params["etag"].get_type() == Variant::STRING) {
		if (String(p_params["etag"]) == etag) {
			Dictionary r;
			r["unchanged"] = true;
			r["etag"] = etag;
			cr.value = r;
			return cr;
		}
	}

	LocalVector<const ToolDef *> tools;
	registry_.list_sorted(tools);

	Array list;
	for (const ToolDef *def : tools) {
		if (!_is_visible(r_session, *def)) {
			continue;
		}
		const String name = String::utf8(def->name);
		if (!ns.is_empty() && !name.begins_with(ns + ".")) {
			continue;
		}

		if (detail == "names") {
			list.push_back(name);
		} else {
			// params 与 schema 同形：schema 字段按契约暂时省略（等它冻结成真正的
			// draft-07 再补），不做成两条拼装路径，否则两者迟早长出不同字段。
			list.push_back(_tool_entry(*def));
		}
	}

	Dictionary r;
	r["tools"] = list;
	r["etag"] = etag;
	// count 是**本次返回的**条数，不是可见工具总数：带 namespace 过滤时两者不同，
	// 而调用方拿它来校验"数组长度对不对"，只能是前者。
	r["count"] = list.size();
	cr.value = r;
	return cr;
}

// ---------------------------------------------------------------------------
// tools.schema
// ---------------------------------------------------------------------------

Dispatcher::CallResult Dispatcher::_method_tools_schema(const Session &r_session, const Dictionary &p_params) const {
	CallResult cr;

	if (!p_params.has("name") || p_params["name"].get_type() != Variant::STRING) {
		cr.ok = false;
		cr.error = rpc::ErrorCode::InvalidParams;
		cr.message = String::utf8("缺少 name");
		cr.data["param"] = "name";
		return cr;
	}

	const String name = p_params["name"];
	const ToolDef *def = registry_.find(StringName(name));

	// 不存在与不可见都回 tool_not_visible：不泄露"有这个名字但你没权限"，
	// 否则能力位过滤就变成了一个类名枚举接口。
	if (def == nullptr || !_is_visible(r_session, *def)) {
		cr.ok = false;
		cr.error = rpc::ErrorCode::ToolNotVisible;
		cr.data["tool"] = name;
		return cr;
	}

	Dictionary r;
	r["schema"] = build_tool_schema(*def);
	cr.value = r;
	return cr;
}


// ---------------------------------------------------------------------------
// agent.stats / engine.stats 的指标
// ---------------------------------------------------------------------------

// 把一份直方图摊成字典。
//
// 三份直方图共用这一个出口：agent 侧要按同样的键做自适应超时，键名一模一样
// 才不用为每个指标写一遍解析。`count` 与 `samples` 都给（历史原因：latency 用
// count、frame_budget 用 samples），新代码请只认 count。
static Dictionary _histogram_dict(const Histogram &p_hist, const char *p_count_key) {
	Dictionary d;
	d[p_count_key] = int64_t(p_hist.count());
	// 老字段名沿用（frame_budget 历史上叫 samples），额外补一个统一的 count，
	// 让控制面只写一种解析。两个键值相同。
	if (String::utf8(p_count_key) != String("count")) {
		d["count"] = int64_t(p_hist.count());
	}
	d["p50_us"] = int64_t(p_hist.percentile(50.0));
	d["p95_us"] = int64_t(p_hist.percentile(95.0));
	d["p99_us"] = int64_t(p_hist.percentile(99.0));
	d["max_us"] = int64_t(p_hist.max());
	return d;
}

Dictionary Dispatcher::get_metrics() const {
	Dictionary m;
	// 单条请求的端到端耗时（含排队与 JSON 解析）。
	m["latency"] = _histogram_dict(request_latency_us_, "count");
	// 每帧主线程被我们占用的时间（空转帧也采样）。
	m["frame_budget"] = _histogram_dict(frame_budget_used_us_, "samples");
	// 只有工具函数本身。回答"哪个工具慢"要看这一份。
	m["tool_time"] = _histogram_dict(tool_time_us_, "count");
	return m;
}

void Dispatcher::reset_metrics() {
	// 只清直方图，不清计数：requests_total 是"这个进程一共服务了多少"，
	// 清掉之后外部对账（before + delta == after）就永久失真了。
	request_latency_us_.reset();
	frame_budget_used_us_.reset();
	tool_time_us_.reset();
	skip_next_frame_sample_ = true;
}

Dispatcher::CallResult Dispatcher::_method_stats(const Session &r_session, const Dictionary &p_params) const {
	CallResult cr;

	// 直接用 get_metrics()：agent.stats 与 engine.stats 报同一份数字，
	// 两处各拼一遍迟早会漂移（已经漂过一次：engine.stats 曾经完全不报分位数）。
	Dictionary metrics = get_metrics();

	Dictionary tasks;
	tasks["queued"] = queued_count();
	// 在飞的异步任务数（event/task_queue.h）。没有注入队列时是 0，那时候
	// 确实没有异步任务可言——以前这里写死 0 并注明"M1 全是同步工具"，
	// 现在队列落地了，就得报真值，否则这个字段永远是常量。
	tasks["inflight"] = (tasks_ != nullptr) ? tasks_->active_count() : 0;

	Dictionary r;
	r["requests"] = int64_t(requests_total_.load(std::memory_order_relaxed));
	r["errors"] = int64_t(errors_total_.load(std::memory_order_relaxed));
	r["latency"] = metrics["latency"];
	r["frame_budget"] = metrics["frame_budget"];
	r["tool_time"] = metrics["tool_time"];
	r["tasks"] = tasks;
	r["handles"] = handles_.handle_count();
	r["leases"] = handles_.lease_count();
	r["peers"] = sessions_.size();
	r["session_id"] = r_session.session_id;

	// 事件中枢统计：订阅者、队列积压、丢弃、限流各多少。
	// 与 io / tasks 同一个理由——agent 该能自己诊断"我订阅了却一条都没收到"，
	// 而不是去读源码猜。字段含义见 docs/17-events.md §6。
	if (hub_ != nullptr) {
		r["events"] = hub_->get_stats();
	}

	// 传输层统计：与 io/ 的 WSServer::get_stats() 是同一份字典（同一个注入点）。
	// 没有它，"IO 线程到底起没起"只能去 engine.stats 工具里看，而 agent 自己
	// 该看的地方是 agent.stats（docs/04 §3 要求过这个字段）。
	{
		Dictionary io = transport_stats();
		if (!io.is_empty()) {
			r["io"] = io;
		}
	}

	// 快路径的现场诊断：控制面据此判断"快路径到底在不在工作"。
	// 只看 p50 分不清两种失败："快路径没接上"与"IO 线程没开"，
	// 所以把 thread_agnostic 清单和快照数一起报出来。
	{
		Dictionary fastpath;
		int ta_count = 0;
		const char *const *ta = thread_agnostic_methods(ta_count);
		Array ta_list;
		for (int i = 0; i < ta_count; i++) {
			ta_list.push_back(String::utf8(ta[i]));
		}
		fastpath["thread_agnostic"] = ta_list;
		fastpath["snapshots"] = fast_snapshot_count();
		// 谁算的这条响应。没有它，"快路径没接上"与"IO 线程没开"在结果里长得一样。
		fastpath["served_by"] = "main";
		r["fastpath"] = fastpath;
	}

	cr.value = r;
	return cr;
}

void Dispatcher::_record_call(const String &p_method, const String &p_tool, const CallResult &p_cr, uint64_t p_usec) {
	RecentCall rc;
	rc.method = p_method;
	rc.tool = p_tool;
	rc.ok = p_cr.ok;
	rc.code = p_cr.ok ? 0 : int(p_cr.error);
	rc.message = p_cr.message;
	rc.usec = p_usec;
	rc.msec = OS::get_singleton()->get_ticks_msec();
	recent_calls_.push_back(rc);
	recent_call_seq_++;
	if (int(recent_calls_.size()) > kMaxRecentCalls) {
		recent_calls_.remove_at(0);
	}
}

Array Dispatcher::get_recent_calls(int p_max) const {
	Array out;
	if (p_max <= 0) {
		return out;
	}
	const int total = int(recent_calls_.size());
	const int begin = total > p_max ? total - p_max : 0;
	for (int i = begin; i < total; i++) {
		const RecentCall &rc = recent_calls_[i];
		Dictionary d;
		d["method"] = rc.method;
		d["tool"] = rc.tool;
		d["ok"] = rc.ok;
		d["code"] = rc.code;
		d["message"] = rc.message;
		d["ms"] = double(rc.usec) / 1000.0;
		d["msec"] = rc.msec;
		out.push_back(d);
	}
	return out;
}

} // namespace agenthost
