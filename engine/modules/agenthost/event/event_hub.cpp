#include "event_hub.h"

#include "core/config/engine.h" // Engine::is_editor_hint()：编辑器源 vs 游戏进程的运行期判据
#include "core/io/json.h"
#include "core/object/callable_mp.h"
#include "core/os/os.h"
#include "core/variant/array.h"

#include "protocol/errors.gen.h"

#ifdef TOOLS_ENABLED
// 采集端只在编辑器构建里存在。template_debug / template_release 下这些头文件
// 整类都不存在（不仅没有单例，连声明都没有），所以 include 必须关在宏里面——
// 放到外面会让发布版直接编不过。
#include "editor/docks/editor_dock.h" // EditorDock::get_display_title()（:165）
#include "editor/editor_data.h" // EditorSelection 定义（:278）
#include "editor/editor_interface.h"
#include "editor/editor_main_screen.h" // EditorMainScreen（:52）
#include "editor/editor_node.h" // EditorNode::get_editor_main_screen()（:784）
#include "editor/file_system/editor_file_system.h"
#include "scene/main/node.h"
#include "scene/main/scene_tree.h"
#endif

namespace agenthost {

namespace {

// 9 个事件名。**不手写字符串**：名字全部取自 tools/gen-protocol.py 生成的
// protocol/errors.gen.h:383-391。手写的字面量会在改 specs/protocol.toml 之后
// 悄悄漂移，而事件名是线上契约（订阅错名字 = 永远收不到），漂移了没有编译期报错。
const char *const kEventNames[] = {
	rpc::kEventSceneChanged,
	rpc::kEventSceneFileChanged,
	rpc::kEventEditorSelectionChanged,
	rpc::kEventEditorStateChanged,
	rpc::kEventEngineReady,
	rpc::kEventEngineShuttingDown,
	rpc::kEventLog,
	rpc::kEventTaskProgress,
	rpc::kEventTaskFinished,
};

constexpr int kEventNameCount = int(sizeof(kEventNames) / sizeof(kEventNames[0]));

#ifdef TOOLS_ENABLED
// 本进程是不是**真的**有编辑器（而不是"编进了编辑器代码"）。
//
// 为什么需要这个判据：TOOLS_ENABLED 是编译期开关，--editor 是运行期开关。
// 我们的构建两者都有，但游戏进程（不带 --editor）里 EditorNode 是 nullptr，
// 而 EditorInterface / EditorFileSystem 这些单例里有些存在、有些不存在
// （详见 _install_sources() 开头的长注释）。用"某个单例非空"当判据会漏，
// 因为它可能非空但内部转发全是裸解引用。
//
// Engine::get_singleton() 在 tick 时一定已经存在（主循环就是它建的），
// 但这里仍然判空：EventHub 也可能被单测在极早期构造。
bool is_editor_process() {
	const Engine *engine = Engine::get_singleton();
	return engine != nullptr && engine->is_editor_hint();
}

// 只认场景文件。resources_reload 也会报 .tres/.import/.gd 之类的重载，
// 而这条事件的语义是"场景文件被外部改动"（specs/protocol.toml 的
// scene.file_changed = ["path", "kind"]）。.res 故意不算：
// 它可能是 PackedScene 也可能是任意 Resource，靠扩展名分不出来。
bool _is_scene_file(const String &p_path) {
	const String ext = p_path.get_extension().to_lower();
	return ext == "tscn" || ext == "scn";
}
#endif

} // namespace

EventHub::EventHub() {
#ifndef TOOLS_ENABLED
	// 非编辑器构建没有任何采集源，直接把状态钉成 FAILED：
	// 这样 get_stats().sources 显示 "failed"（如实：本构建没有采集能力），
	// 而不是 "pending"（那会让人以为"等一会儿就有了"）。
	sig_node_added_ = SOURCE_FAILED;
	sig_node_removed_ = SOURCE_FAILED;
	sig_node_renamed_ = SOURCE_FAILED;
	sig_scene_changed_ = SOURCE_FAILED;
	sig_selection_ = SOURCE_FAILED;
	sig_resources_reload_ = SOURCE_FAILED;
	source_editor_state_ = SOURCE_FAILED;
#endif
}

EventHub::~EventHub() {
	// 必须显式断开：源对象（SceneTree / 编辑器单例）比 AgentHost 长寿，
	// 本对象先死时，槽里残留的 Callable 指向一块已释放内存。
	_disconnect_all();
}

// ---------------------------------------------------------------------------
// 出站口与订阅表
// ---------------------------------------------------------------------------

void EventHub::set_sink(RpcSink *p_sink) {
	sink_ = p_sink;

	// 出站口消失（AgentHost 正在拆 ws）时把队列清掉：
	// 队列里的条目已经没有投递对象，留着只会在下一帧 tick 里空转一圈。
	// 计数器不动——它们统计的是"发生过什么"，不是"还剩什么"。
	if (sink_ == nullptr) {
		queue_.clear();
	}
}

void EventHub::subscribe(int p_peer_id, const Vector<String> &p_event_names, int p_min_interval_ms) {
	if (p_peer_id <= 0) {
		// 0 / 负数不是合法 peer id（io/ 里从 1 开始发）。宁可静默忽略也不要在
		// peers_ 里留下一个永远等不到 peer_gone 的僵尸条目。
		return;
	}

	// operator[] 在键不存在时插入默认构造值。订阅是幂等的：同一个 peer 重复
	// 订阅同一事件不会让 subscriber_count_ 涨两次（下面的 has 检查保证）。
	PeerSubscription &sub = peers_[p_peer_id];
	sub.min_interval_ms = CLAMP(p_min_interval_ms, 0, kMaxMinIntervalMs);

	for (int i = 0; i < int(p_event_names.size()); i++) {
		const String &name = p_event_names[i];
		if (sub.events.has(name)) {
			continue;
		}
		sub.events.insert(name);
		_bump_subscriber(name, 1);
	}
}

void EventHub::unsubscribe(int p_peer_id, const Vector<String> &p_event_names) {
	HashMap<int, PeerSubscription>::Iterator it = peers_.find(p_peer_id);
	if (!it) {
		return; // 没订阅过（或已经 peer_gone）：退订是幂等操作，不是错误
	}

	for (int i = 0; i < int(p_event_names.size()); i++) {
		const String &name = p_event_names[i];
		if (!it->value.events.has(name)) {
			continue;
		}
		it->value.events.erase(name);
		// 限流时间戳一并删：否则"退订→改小 min_interval_ms→重新订阅"这条
		// 常见操作会被上一轮留下的时间戳挡掉一批事件。
		it->value.last_sent_msec.erase(name);
		_bump_subscriber(name, -1);
	}

	if (it->value.events.is_empty()) {
		// 订阅集合空了就把整个 peer 条目删掉。留着会让 peers_ 随连接历史增长
		// （每次重连 +1），而且 _flush 每帧都要多遍历一个空条目。
		// 注意：本版本 HashMap::remove() 只接受 Iterator（hash_map.h:538），
		// 不接受 key——用 key 的那一版已经没了。
		peers_.remove(it);
	}
}

void EventHub::peer_gone(int p_peer_id) {
	HashMap<int, PeerSubscription>::Iterator it = peers_.find(p_peer_id);
	if (!it) {
		return;
	}

	// 逐个还账：subscriber_count_ 是全局的，漏减会让某些事件永久显示"有人订阅"，
	// 于是采集端一直做无用功（每帧记账、tick 里构造事件、_flush 里 stringify）。
	for (const String &name : it->value.events) {
		_bump_subscriber(name, -1);
	}
	peers_.remove(it);
}

void EventHub::_bump_subscriber(const String &p_event, int p_delta) {
	HashMap<String, int>::Iterator it = subscriber_count_.find(p_event);
	if (!it) {
		if (p_delta <= 0) {
			return; // 计数表里没有 = 已经是 0，减了会变负数
		}
		subscriber_count_.insert(p_event, p_delta);
		return;
	}

	const int next = it->value + p_delta;
	if (next <= 0) {
		// 归零就删键：让 subscriber_count_.is_empty() 能当"完全没人订阅"的
		// O(1) 判据用（采集回调的热路径靠它）。
		subscriber_count_.remove(it);
		return;
	}
	it->value = next;
}

int EventHub::subscriber_count(const StringName &p_name) const {
	HashMap<String, int>::ConstIterator it = subscriber_count_.find(String(p_name));
	return it ? it->value : 0;
}

// ---------------------------------------------------------------------------
// 采集源安装（惰性）
// ---------------------------------------------------------------------------

bool EventHub::_connect_source(Object *p_target, const StringName &p_signal, const Callable &p_callable, SourceState &r_state) {
	if (r_state == SOURCE_OK) {
		return true;
	}
	if (r_state == SOURCE_FAILED) {
		return false;
	}
	if (p_target == nullptr) {
		// 宿主单例还没就绪：保持 UNKNOWN，等下一个重试窗口。
		return false;
	}

	// 先 has_signal 再 connect。原因：connect() 遇到不存在的信号会走 ERR_FAIL_*，
	// 往控制台打一条错误——而"某个信号在这个构建里没有"是**预期内的降级**，
	// 不该每帧刷屏（本任务明确要求：连不上就静默不可用，不刷 WARN）。
	if (!p_target->has_signal(p_signal)) {
		r_state = SOURCE_FAILED;
		return false;
	}

	const Error err = p_target->connect(p_signal, p_callable);
	if (err != OK) {
		// connect 失败（理论上只剩"已连接过"等极端情况）。同样按永久不可用处理：
		// 每帧重试一个确定失败的操作没有任何好处。
		r_state = SOURCE_FAILED;
		return false;
	}

	Connection conn;
	conn.target_id = p_target->get_instance_id();
	conn.signal = p_signal;
	conn.callable = p_callable;
	connections_.push_back(conn);
	r_state = SOURCE_OK;
	return true;
}

void EventHub::_install_sources() {
#ifdef TOOLS_ENABLED
	// 编辑器采集源只在**真的**有编辑器时才连。
	//
	// TOOLS_ENABLED 是**编译期**开关，--editor 是**运行期**开关，两者不是一回事：
	// 我们的构建带 TOOLS_ENABLED，但游戏进程（不带 --editor）里 EditorNode 单例
	// 永远是 nullptr。而 EditorInterface 这个单例**是存在的**——main/main.cpp
	// 在 TOOLS_ENABLED 下无条件调 register_editor_types()，其中
	// editor/register_editor_types.cpp:319 直接 EditorInterface::create()，
	// 构造里就 singleton = this。它的转发方法却全是
	// EditorNode::get_singleton()->... 的裸解引用
	// （editor/editor_interface.cpp:105 的 get_selection()、:435 的
	// get_editor_viewport_2d()、:745 的 get_edited_scene_root()）——
	// 于是"判空 EditorInterface"一点用都没有，一路解引用 nullptr 就崩。
	// 2026-11-18 实测:读 EditorInterface 的 get_selection() 时 0xC0000005。
	//
	// 所以判据用 is_editor_hint()，而不是"某个单例非空"。游戏进程把这几个
	// 编辑器源直接钉成 FAILED，如实表达"这个进程没有编辑器"：
	// 钉 UNKNOWN 会让本函数每 15 帧重试一次（UNKNOWN 的语义是"等会儿会好"），
	// 而且 get_stats()/agent.subscribe 会把这些事件报成 pending 而不是 unavailable。
	//
	// 注意**不钉** sig_scene_changed_ / 三条 node_* 信号：SceneTree 在游戏进程里
	// 也在，而且节点的增删改名是游戏里真实发生的事——见 _edited_scene_root()
	// 在游戏模式下退回 get_current_scene() 的说明。
	if (!is_editor_process()) {
		sig_selection_ = SOURCE_FAILED;
		sig_resources_reload_ = SOURCE_FAILED;
		source_editor_state_ = SOURCE_FAILED;
	}

	// 全部信号都有结论（OK 或 FAILED）→ 什么都不做。这是**每帧**都会走到的路径，
	// 必须是 6 次枚举比较，不能再碰 get_singleton()。
	const bool settled = sig_node_added_ != SOURCE_UNKNOWN && sig_node_removed_ != SOURCE_UNKNOWN &&
			sig_node_renamed_ != SOURCE_UNKNOWN && sig_scene_changed_ != SOURCE_UNKNOWN &&
			sig_selection_ != SOURCE_UNKNOWN && sig_resources_reload_ != SOURCE_UNKNOWN;
	if (settled) {
		return;
	}

	if (install_cooldown_ > 0) {
		install_cooldown_--;
		return;
	}
	// 15 帧 ≈ 250ms。为什么不每帧试：AgentHost 在 SCENE 级初始化（register_types）
	// 就构造了，那时 EditorInterface / EditorFileSystem 还不存在；每帧调
	// get_singleton() 属于纯粹的浪费，而编辑器初始化是秒级的事，250ms 粒度足够。
	install_cooldown_ = 15;
	install_attempts_++;

	// --- 场景树 ---
	// 信号注册见 scene_tree.cpp:2010-2012（node_added / node_removed / node_renamed），
	// 发射见 scene_tree.cpp:157 / :165 / :172。scene_changed 注册在 :2008、发射在 :1711。
	//
	// 为什么**不用** tree_changed（注册 :2007、发射 :153）：
	//   它没有节点参数，无法过滤"这个改动是不是在编辑中的场景里"，而编辑器自己的
	//   UI 节点（停靠面板、检查器控件）也在同一棵树里，所以它几乎每帧都在发。
	//   按帧合并之后，scene.changed 会退化成"每帧一条心跳"——那就等于把事件的
	//   信噪比做到 0，比不实现更糟。代价是"只改属性（不动结构）"的改动不会产生事件，
	//   这一条写进报告的 spec 空白里。
	SceneTree *tree = SceneTree::get_singleton();
	if (tree != nullptr) {
		_connect_source(tree, SNAME("node_added"), callable_mp(this, &EventHub::_on_node_added), sig_node_added_);
		_connect_source(tree, SNAME("node_removed"), callable_mp(this, &EventHub::_on_node_removed), sig_node_removed_);
		_connect_source(tree, SNAME("node_renamed"), callable_mp(this, &EventHub::_on_node_renamed), sig_node_renamed_);
		_connect_source(tree, SNAME("scene_changed"), callable_mp(this, &EventHub::_on_scene_changed), sig_scene_changed_);
	}

	// --- 选中项（仅编辑器进程）---
	// EditorSelection::selection_changed 注册在 editor/editor_data.cpp:1339，
	// 发射在 :1398（_emit_change 里）。类定义在 editor/editor_data.h:278。
	// 注意：任务里给的 editor/editor_selection.h 在本 checkout 不存在，
	// EditorSelection 就住在 editor_data.h 里。
	//
	// 这个 if 只看 is_editor_hint() 而**不看** EditorInterface 是否为空：
	// 游戏进程里那个单例是非空的（见函数开头的长注释），一旦进去
	// editor->get_selection() 就直接解引用 EditorNode 的 nullptr。
	EditorInterface *editor = is_editor_process() ? EditorInterface::get_singleton() : nullptr;
	if (editor != nullptr) {
		EditorSelection *selection = editor->get_selection();
		if (selection != nullptr) {
			_connect_source(selection, SNAME("selection_changed"),
					callable_mp(this, &EventHub::_on_selection_changed), sig_selection_);
		}
	}

	// --- 场景文件 ---
	// EditorFileSystem::resources_reload 注册在 editor/file_system/editor_file_system.cpp:3724，
	// 参数是 PackedStringArray（= Vector<String>，见 core/variant/variant.h:88）。
	// 不用 filesystem_changed（:3719）：它没有参数，只能说明"文件系统变了"，
	// 说不出是哪个文件，无法填 scene.file_changed 的 path 字段。
	EditorFileSystem *file_system = EditorFileSystem::get_singleton();
	if (file_system != nullptr) {
		_connect_source(file_system, SNAME("resources_reload"),
				callable_mp(this, &EventHub::_on_resources_reload), sig_resources_reload_);
	}
#else
	// 非编辑器构建：构造函数里已经把所有源钉成 FAILED，这里无事可做。
	// 刻意不写"降级 WARN"：发布版没有事件源是**设计**（没有编辑器就没有场景可采），
	// 不是错误。
#endif
}

void EventHub::_disconnect_all() {
	for (const Connection &conn : connections_) {
		// 源对象可能已先死。绝不能用缓存的裸指针碰它：ObjectDB 是唯一能
		// "按 id 查还活着没有"的地方，这里必须过它。
		Object *target = ObjectDB::get_instance(conn.target_id);
		if (target == nullptr) {
			continue;
		}
		if (target->is_connected(conn.signal, conn.callable)) {
			target->disconnect(conn.signal, conn.callable);
		}
	}
	connections_.clear();
}

EventHub::SourceState EventHub::_source_state(const StringName &p_name) const {
	const String name(p_name);

	// 四条"只在编辑器里存在"的事件：游戏进程里一律 FAILED。
	//
	// 为什么必须在**这里**也判一次，而不是只靠 _install_sources() 把状态钉成
	// FAILED：editor.state_changed 的判据是"sig_scene_changed_ OK 或采样 OK"，
	// 而 sig_scene_changed_ 在游戏进程里是**真的连上了**（SceneTree 是引擎核心）。
	// 只钉采样的话，这条事件会报 SOURCE_OK——但 _sample_editor_state() 在游戏进程
	// 里永远返回 false，于是订阅了它的客户端会拿到一个"可用但永远不来"的事件。
	// 那比报 unavailable 更糟：它会把 agent 留在等一条不存在的事件上。
	//
	// Engine::get_singleton() 在这里可能为空（极早期自检），按"没有编辑器"处理：
	// 那样报 unavailable 是对的，编辑器真起来之后状态会随 _install_sources 更新。
	const Engine *engine = Engine::get_singleton();
	const bool editor_process = engine != nullptr && engine->is_editor_hint();
	if (!editor_process) {
		// 注意 scene.changed **不在**这张表里：游戏进程里 SceneTree 是引擎核心，
		// 三条 node_* 信号真的连上了，而"编辑中的场景根"退回运行中的主场景
		// （见 _edited_scene_root()）。游戏里 agent 改场景照样要发出事件。
		if (name == rpc::kEventEditorSelectionChanged || name == rpc::kEventSceneFileChanged ||
				name == rpc::kEventEditorStateChanged) {
			return SOURCE_FAILED;
		}
	}

	if (name == rpc::kEventSceneChanged) {
		// 三条信号缺一不可：只有 added/removed 而没有 renamed 时，改名会被
		// 当成"没变化"——那比不报更坏（agent 会拿着旧名字的路径去操作）。
		const bool all_ok = sig_node_added_ == SOURCE_OK && sig_node_removed_ == SOURCE_OK &&
				sig_node_renamed_ == SOURCE_OK;
		if (all_ok) {
			return SOURCE_OK;
		}
		const bool any_failed = sig_node_added_ == SOURCE_FAILED || sig_node_removed_ == SOURCE_FAILED ||
				sig_node_renamed_ == SOURCE_FAILED;
		return any_failed ? SOURCE_FAILED : SOURCE_UNKNOWN;
	}

	if (name == rpc::kEventEditorSelectionChanged) {
		return sig_selection_;
	}

	if (name == rpc::kEventSceneFileChanged) {
		return sig_resources_reload_;
	}

	if (name == rpc::kEventEditorStateChanged) {
		// 两个来源任一可用就算可用：scene_changed 信号管"切场景"，
		// 采样管"切主屏幕 / 开始运行"（这两个在引擎里没有信号）。
		if (sig_scene_changed_ == SOURCE_OK || source_editor_state_ == SOURCE_OK) {
			return SOURCE_OK;
		}
		return SOURCE_FAILED;
	}

	// engine.ready / engine.shutting_down / log：**采集源就是本模块自己**，
	// 不依赖任何引擎信号（生命周期由 AgentHost 调 notify_*，日志由
	// event/engine_logger.cpp 的 OS logger 旁听器转进来）。所以这三条在
	// 任何构建里都可用，也不需要等编辑器单例——固定返回 OK。
	//
	// task.progress / task.finished 同理：源是 event/task_queue.cpp 里的
	// 帧切片任务队列（AgentHost 持有、每帧 tick），也不依赖任何引擎信号。
	// 之前它们在这里返回 SOURCE_FAILED，理由是"没有异步任务队列"——
	// 那个理由随任务队列落地已经不成立，继续返回 FAILED 就变成谎报。
	if (name == rpc::kEventEngineReady || name == rpc::kEventEngineShuttingDown ||
			name == rpc::kEventLog || name == rpc::kEventTaskProgress ||
			name == rpc::kEventTaskFinished) {
		return SOURCE_OK;
	}

	// 走到这里说明协议里声明了、但**本进程确实没有采集源**的事件。
	// 返回 FAILED 而不是 UNKNOWN：这样 get_stats() 里它们稳定显示为"不可用"，
	// 订阅回包的 unavailable 也会列出来，不会让人等一个不会发生的升级。
	return SOURCE_FAILED;
}

bool EventHub::has_source(const StringName &p_name) const {
	return _source_state(p_name) == SOURCE_OK;
}

// ---------------------------------------------------------------------------
// 采集回调
// ---------------------------------------------------------------------------

#ifdef TOOLS_ENABLED

Node *EventHub::_edited_scene_root() {
	SceneTree *tree = SceneTree::get_singleton();
	if (tree == nullptr) {
		return nullptr;
	}
	// 编辑器进程里"编辑中的场景"是 EditorNode 打开的那个；游戏进程里没有编辑器，
	// 但**有正在运行的主场景**（SceneTree::current_scene），它才是这个进程里
	// "场景"的全部含义。
	//
	// 为什么游戏模式要退到 current_scene 而不是直接返回 nullptr：
	// 三条 node_* 信号在游戏进程里照样在发（SceneTree 是引擎核心，不是编辑器），
	// 若这里返回 nullptr，_in_edited_scene() 会一律判 false，于是游戏里 agent
	// 改场景**一条 scene.changed 都发不出来**——而"agent 在游戏里改东西，
	// 客户端要知道世界变了"正是这个模块在游戏模式下的主要用途。
	//
	// 判据用 is_editor_process() 而不是 get_edited_scene_root() 非空：
	// 后者在编辑器里"没打开场景"时也是 nullptr，那时退回 current_scene
	// 会让编辑器的 game-run 子进程窗口把 runtime 场景当成编辑场景。
	if (!is_editor_process()) {
		return tree->get_current_scene();
	}
	// get_edited_scene_root() 只在 TOOLS_ENABLED 里存在（scene_tree.h:428），
	// 所以这个函数整体被宏包着。
	return tree->get_edited_scene_root();
}

bool EventHub::_in_edited_scene(const Node *p_node) const {
	const Node *root = _edited_scene_root();
	if (root == nullptr || p_node == nullptr) {
		return false;
	}
	if (p_node == root) {
		return true; // 场景根自己进了/出了树，也算一次结构变更
	}

	// 自己走 parent 链，不用 Node::is_ancestor_of()：
	//   1) 它带 RequiredParam + ERR 检查（node.cpp:is_ancestor_of 开头是
	//      EXTRACT_PARAM_OR_FAIL_V），传空指针会往控制台打错误；
	//   2) node_removed 的发射点（node.cpp:433）在出树流程中段，父链**还在**
	//      （parent 要到本次 _propagate_exit_tree 末尾才清），所以这里走链是可靠的；
	//      而 is_ancestor_of 依赖 data.depth/data.tree，在出树过程中会走捷径返回 false。
	// 代价是 O(depth)：编辑器场景的典型深度是个位数到十几，可以接受；
	// 且这条路径在无人订阅时已经被 _note_scene_change 早退掉了。
	for (const Node *n = p_node->get_parent(); n != nullptr; n = n->get_parent()) {
		if (n == root) {
			return true;
		}
	}
	return false;
}

void EventHub::_on_node_added(Node *p_node) {
	if (!_in_edited_scene(p_node)) {
		return; // 编辑器自己加的 UI 节点：与"编辑中的场景"无关
	}
	_note_scene_change(1, 0, 0);
}

void EventHub::_on_node_removed(Node *p_node) {
	// 注意顺序：node_removed 时节点已不在树上，但父链还在（node.cpp:433），
	// 所以 _in_edited_scene 仍然答得出"它原来在不在编辑中的场景里"。
	if (!_in_edited_scene(p_node)) {
		return;
	}
	_note_scene_change(0, 1, 0);
}

void EventHub::_on_node_renamed(Node *p_node) {
	// 改名与换父都走这条路（node.cpp:1472）。它不增不减节点，所以记成 changed：
	// agent 手里按路径缓存的句柄会因此失效，而 added/removed 的语义套不上去。
	if (!_in_edited_scene(p_node)) {
		return;
	}
	_note_scene_change(0, 0, 1);
}

void EventHub::_on_scene_changed() {
	// 切换编辑中的场景 = 编辑器状态里的 open_scenes 变了。
	// 这里只置"该立刻采一次样"，真正的读取放到 tick()：
	// 信号回调里做重活（构造 PackedStringArray、读 EditorInterface 一堆状态）
	// 会把引擎的切换流程卡住，而切换时的时序是最脆的时候。
	editor_state_dirty_ = true;
}

void EventHub::_on_selection_changed() {
	if (subscriber_count(StringName(rpc::kEventEditorSelectionChanged)) == 0) {
		return; // 没人订阅：连路径都不算（这条信号在编辑器里点一下鼠标就发一次）
	}

	// 游戏进程里这个槽**连不上**（sig_selection_ 被钉成 FAILED），所以理论上到不了这里。
	// 仍然判一次 is_editor_process()：这条路径一进去就是 editor->get_selection()，
	// 而那是 EditorNode 的裸解引用——没有任何理由让"到不了"这种假设挡在崩溃前面。
	if (!is_editor_process()) {
		return;
	}
	EditorInterface *editor = EditorInterface::get_singleton();
	if (editor == nullptr) {
		return;
	}
	EditorSelection *selection = editor->get_selection();
	if (selection == nullptr) {
		return;
	}

	// **在这里就把 Node* 转成 String**，绝不把 Node* 攒到 tick。
	// 从"选中"到"本帧 tick"之间，用户（或另一条工具调用）完全可能把节点删了，
	// 那时队列里留着的就是悬空指针——本文件最容易出事的地方。
	//
	// 本版本的 get_full_selected_node_list() **按值返回** List<Node*> 且不接受
	// 出参（editor/editor_data.h:334）——与旧版 Godot 的 out-param 形式不同。
	List<Node *> selected = selection->get_full_selected_node_list();

	pending_selection_paths_.clear();
	pending_selection_total_ = int(selected.size());
	pending_selection_paths_.reserve(MIN(pending_selection_total_, kMaxSelectionNodes));

	int taken = 0;
	for (Node *node : selected) {
		if (taken >= kMaxSelectionNodes) {
			break; // 截断：剩下的数量由 count 字段说明
		}
		pending_selection_paths_.push_back(_scene_relative_path(node));
		taken++;
	}
	selection_dirty_ = true;
}

void EventHub::_on_resources_reload(const PackedStringArray &p_paths) {
	if (subscriber_count(StringName(rpc::kEventSceneFileChanged)) == 0) {
		return;
	}

	for (int i = 0; i < int(p_paths.size()); i++) {
		const String &path = p_paths[i];
		if (!_is_scene_file(path)) {
			continue;
		}
		// 上限保护：批量 reimport 时这里可能是几百个路径，而 pending 是
		// 攒到 tick 才发的，不设上限就成了"信号频率决定内存用量"。
		if (int(pending_file_paths_.size()) >= kMaxQueuedEvents) {
			suppressed_file_events_++;
			continue;
		}
		pending_file_paths_.push_back(path);
	}
}

String EventHub::_scene_relative_path(const Node *p_node) {
	if (p_node == nullptr) {
		return String();
	}
	const Node *root = _edited_scene_root();
	if (root == nullptr) {
		return String(p_node->get_path());
	}

	// 不用 scene_util/scene_path()：那是 layer 1 的共享纯函数，但 event/README.md
	// 的 depends 只声明了 [protocol, metrics]，tools/check-layout.py 会核对
	// "README 的 depends 与实际依赖"，多引一个目录就得同时改 README 头部块
	// （而头部块是别人写好的、不在本次可写范围的核心内容）。
	// 这里只需要"相对编辑中场景根的路径"，十行等价物足够。
	const String root_path = String(root->get_path());
	const String node_path = String(p_node->get_path());
	if (node_path == root_path) {
		return String("."); // 根自己
	}
	const String prefix = root_path + "/";
	if (node_path.begins_with(prefix)) {
		return node_path.substr(prefix.length());
	}
	// 不在当前编辑场景里（比如选中的是另一个已打开场景的节点）：
	// 退回真实路径。带 @ 实例号的路径不稳定，但"给一个可读的路径"比给空串好，
	// 而且这里的调用方（agent）本来就该对这种情况重新确认。
	return node_path;
}

String EventHub::_main_screen_title() {
	// EditorNode::get_editor_main_screen() 的实现是 `return singleton->editor_main_screen;`
	// （editor/editor_node.h:784）——它**直接解引用** singleton，所以必须自己先判空。
	// 游戏进程里 singleton 是 nullptr，那一行就是空指针读。
	EditorNode *editor_node = EditorNode::get_singleton();
	if (editor_node == nullptr) {
		return String(); // 游戏进程，或编辑器还没起来/正在关
	}
	EditorMainScreen *main_screen = EditorNode::get_editor_main_screen();
	if (main_screen == nullptr) {
		return String(); // 早期启动/关闭中
	}
	const int index = main_screen->get_current_tab();
	if (index < 0) {
		return String();
	}
	// 走 get_dock()->get_display_title() 而不是读标签文本：
	// get_display_title() 已经处理了"名字带 @"的情况（editor/docks/editor_dock.cpp:266），
	// 与 tools/builtin/editor_ui_internal.h:392-413 的取法保持一致。
	EditorDock *dock = main_screen->get_dock(index);
	if (dock == nullptr) {
		return String();
	}
	return dock->get_display_title();
}

bool EventHub::_sample_editor_state(Dictionary &r_state) {
	// 只判 is_editor_process()，不判 EditorInterface 非空：游戏进程里那个单例
	// 存在（见 _install_sources() 开头的长注释），进去就会在 get_open_scenes() /
	// is_playing_scene() 里解引用 EditorNode 的 nullptr。
	if (!is_editor_process()) {
		// 钉 FAILED 而不是 UNKNOWN："这个进程没有编辑器"是永久事实，
		// UNKNOWN 会让 tick 每 15 帧再来一次。
		source_editor_state_ = SOURCE_FAILED;
		return false;
	}
	EditorInterface *editor = EditorInterface::get_singleton();
	if (editor == nullptr) {
		source_editor_state_ = SOURCE_UNKNOWN; // 还没起来，之后重试
		return false;
	}

	Array open_scenes;
	const PackedStringArray scenes = editor->get_open_scenes();
	for (int i = 0; i < int(scenes.size()); i++) {
		open_scenes.push_back(scenes[i]);
	}

	r_state["open_scenes"] = open_scenes;
	r_state["main_screen"] = _main_screen_title();
	r_state["is_running"] = editor->is_playing_scene();
	source_editor_state_ = SOURCE_OK;
	return true;
}

#endif // TOOLS_ENABLED

void EventHub::_note_scene_change(int p_added, int p_removed, int p_changed) {
	// 热路径第一道闸：完全没有任何订阅者时，连 StringName 都不构造。
	// 打开一个大场景时 node_added 会被调用上千次，这里每帧省下的是几千次哈希查找。
	if (subscriber_count_.is_empty()) {
		return;
	}
	if (subscriber_count(StringName(rpc::kEventSceneChanged)) == 0) {
		return;
	}
	pending_added_ += p_added;
	pending_removed_ += p_removed;
	pending_changed_ += p_changed;
}

// ---------------------------------------------------------------------------
// 排队与投递
// ---------------------------------------------------------------------------

void EventHub::emit_event(const StringName &p_name, const Dictionary &p_data) {
	if (sink_ == nullptr) {
		// 没有出站口 = 谁都收不到。这里不计数（emitted_total_ 只统计真的进了队列的），
		// 也不失败——事件是尽力而为的通知，不是请求。
		return;
	}
	if (subscriber_count(p_name) == 0) {
		// README 纪律：未订阅**一条都不发**。O(1) 判断，靠 subscriber_count_。
		return;
	}
	_enqueue(String(p_name), p_data);
}

void EventHub::_enqueue(const String &p_name, const Dictionary &p_data) {
	if (int(queue_.size()) >= kMaxQueuedEvents) {
		// 纪律 1：可丢，且丢**最旧**的。
		// 为什么丢最旧而不是最新：事件的价值随时间衰减，最新的一条才描述"现在"。
		// 为什么用 remove_at(0) 而不是像 dispatcher 那样搬 head 索引：队列每帧
		// 都会被 _flush 排空，"满"只会发生在 tick 没被调用的病态情况（引擎暂停、
		// 每帧预算被别的东西吃光），用 O(n) 的 memmove（最多 512 个 16 字节结构）
		// 换掉一套环形索引是划算的。
		queue_.remove_at(0);
		dropped_total_++;
	}

	QueuedEvent ev;
	ev.name = p_name;
	ev.data = p_data; // Dictionary 是引用计数拷贝，不复制内容
	queue_.push_back(ev);
	emitted_total_++;

	// 面板的原始投递记录（见 get_recent_events）。记在 push_back 之后而不是
	// 函数开头：上面那条 dropped 分支代表"这条没进队列"，它不该出现在面板上。
	{
		RecentEvent re;
		re.name = p_name;
		re.brief = _brief_for(p_name, p_data);
		re.msec = OS::get_singleton()->get_ticks_msec();
		recent_events_.push_back(re);
		recent_event_seq_++;
		if (int(recent_events_.size()) > kMaxRecentEvents) {
			recent_events_.remove_at(0);
		}
	}
}

void EventHub::_flush(int p_budget) {
	if (sink_ == nullptr) {
		return;
	}

	// 每帧投递上限（默认 kMaxFlushPerTick）。超出的留在队列里下一帧继续，
	// 而不是"这一帧必须发完"：一次爆发几百条时，把主线程卡在 JSON 序列化上
	// 会直接违反 docs/08 的每帧预算。
	// 唯一的例外是 notify_shutting_down()：那时没有"下一帧"了，调用方传整个队列长度。
	const int budget = MIN(int(queue_.size()), MAX(p_budget, 0));
	for (int i = 0; i < budget; i++) {
		if (queue_.is_empty()) {
			break; // 理论上 budget 已保证够，防御性保留
		}

		const QueuedEvent ev = queue_[0];
		queue_.remove_at(0);

		// JSON-RPC 通知帧：没有 id（README 纪律 3）。
		// 带 id 会被客户端当成"某条请求的响应"去匹配，而它并没有发过这条请求。
		Dictionary note;
		note["jsonrpc"] = String(rpc::kWireVersion);
		note["method"] = ev.name;
		note["params"] = ev.data;
		// **只序列化一次**：同一条事件的线上字节对所有订阅者完全一样，
		// 逐 peer 重新 stringify 是纯浪费（爆发时 × N 个 peer 就是 N 倍 CPU）。
		const String wire = JSON::stringify(note);

		const uint64_t now = OS::get_singleton()->get_ticks_msec();
		for (HashMap<int, PeerSubscription>::Iterator it = peers_.begin(); it; ++it) {
			PeerSubscription &sub = it->value;
			if (!sub.events.has(ev.name)) {
				continue; // 这个 peer 没订阅这一类：一条都不发
			}

			if (sub.min_interval_ms > 0) {
				HashMap<String, uint64_t>::Iterator last = sub.last_sent_msec.find(ev.name);
				if (last && now - last->value < uint64_t(sub.min_interval_ms)) {
					// 限流挡下：对这个 peer 而言这条事件就是丢了。
					// 记账而不是静默丢弃——scene.changed 的 seq 会跳号，
					// agent 据此知道"我漏了，该全量读"。
					rate_limited_total_++;
					continue;
				}
			}

			// 先记时间戳再发：send_text 在 io/ 里只是入队（io/ws_server.h:112-117），
			// 不存在"发失败就不记账"的分支；即使对端随后断开，丢掉这条也不需要重试。
			sub.last_sent_msec[ev.name] = now;
			sink_->send_text(it->key, wire);
			sent_total_++;
		}
	}
}

void EventHub::tick() {
	_install_sources();

	// --- 1) 场景变更：把这一帧攒下的计数器变成**一条**事件 ---
	if (_has_any_scene_pending()) {
		Dictionary data;
		// spec 的字段是 ["added", "removed", "changed", "seq"]（specs/protocol.toml）。
		// 这里把三个计数写成 int 而不是节点路径数组：
		//   - 一次删除 5000 个节点时，路径数组会变成一份比场景还大的负载；
		//   - 事件的用途是"世界变了，该重读"，不是"把变化内容搬给你"。
		// 想知道具体变了什么，agent 应该重新调 scene.tree.get——那是请求-响应路径，
		// 有分页、有预算，事件通道不该重复实现它。
		data["added"] = pending_added_;
		data["removed"] = pending_removed_;
		data["changed"] = pending_changed_;
		// README 纪律 2 要求带 change_count；spec 里没有这个键，
		// 按"只加不改"补上，它等于 added+removed+changed。
		data["change_count"] = pending_added_ + pending_removed_ + pending_changed_;
		scene_seq_++;
		// seq 用 int64_t 显式转：Dictionary 存 Variant，64 位序号写成 int 会在
		// 大约 2^31 条之后回绕（虽然不现实，但 seq 的唯一用途就是"单调增"，
		// 回绕会直接破坏它的语义）。
		data["seq"] = int64_t(scene_seq_);
		merged_total_++;

		pending_added_ = 0;
		pending_removed_ = 0;
		pending_changed_ = 0;

		// 直接 _enqueue 而不是 emit_event：订阅者存在性**刚刚**已经判断过了
		// （能攒出 pending 就说明有人订阅），再查一次是多余的一次哈希。
		_enqueue(String(rpc::kEventSceneChanged), data);
	}

#ifdef TOOLS_ENABLED
	// --- 2) 选中变更：状态型事件，一帧只发最后一次 ---
	if (selection_dirty_) {
		selection_dirty_ = false;

		Array nodes;
		for (int i = 0; i < int(pending_selection_paths_.size()); i++) {
			nodes.push_back(pending_selection_paths_[i]);
		}
		Dictionary data;
		data["nodes"] = nodes;
		// 只加不改：spec 只声明了 nodes。没有 count/truncated 的话，agent 会把
		// "64 条"当成"只选了 64 个"，在几百个节点的多选场景里给出错误结论。
		data["count"] = pending_selection_total_;
		data["truncated"] = pending_selection_total_ > int(pending_selection_paths_.size());

		pending_selection_paths_.clear();
		pending_selection_total_ = 0;
		emit_event(StringName(rpc::kEventEditorSelectionChanged), data);
	}

	// --- 3) 场景文件变更：逐条发（每个文件是独立事实，合并没有意义）---
	// 上限在信号回调里就卡掉了（kMaxQueuedEvents），这里只管发。
	for (int i = 0; i < int(pending_file_paths_.size()); i++) {
		Dictionary data;
		data["path"] = pending_file_paths_[i];
		// kind 目前只有一种取值：被外部改动后重载。将来若要区分
		// "新建/删除/重导入"，得先有带路径的信号源（见报告）。
		data["kind"] = "reload";
		emit_event(StringName(rpc::kEventSceneFileChanged), data);
	}
	pending_file_paths_.clear();

	// --- 4) 编辑器状态：信号触发 + 周期采样差分 ---
	ticks_since_state_sample_++;
	const bool state_wanted = subscriber_count(StringName(rpc::kEventEditorStateChanged)) > 0;
	if (state_wanted && (editor_state_dirty_ || ticks_since_state_sample_ >= kStateSampleIntervalTicks)) {
		ticks_since_state_sample_ = 0;
		editor_state_dirty_ = false;

		Dictionary state;
		if (_sample_editor_state(state)) {
			state_samples_++;
			// 用 JSON 串当指纹：想比较的字段有数组（open_scenes）与字符串，
			// 逐字段比要写一大堆相等判断，而串比较是 O(n) 且只有"变没变"一个语义。
			// 代价是每次采样一次 stringify（4Hz、只在有人订阅时），可以接受。
			const String signature = JSON::stringify(state);
			if (signature != state_signature_) {
				state_signature_ = signature;
				emit_event(StringName(rpc::kEventEditorStateChanged), state);
			}
		}
	} else if (!state_wanted) {
		// 没人订阅时把指纹清掉：重新订阅的人应当立刻收到一次当前状态，
		// 而不是因为"和很久以前一样"被差分吃掉。
		state_signature_ = String();
	}
#endif

	_flush(kMaxFlushPerTick);
}

// ---------------------------------------------------------------------------
// 生命周期事件与日志（M4 补齐）
// ---------------------------------------------------------------------------

void EventHub::notify_engine_ready(const Dictionary &p_info) {
	if (engine_ready_sent_) {
		return; // 已发过：本方法在启动早期是"每帧一次"的，这一行是主路径
	}
	if (sink_ == nullptr) {
		// 没有出站口 = 谁都收不到。**不置位**：等真有人连上来再发（见头文件注释）。
		return;
	}
	if (subscriber_count(StringName(rpc::kEventEngineReady)) == 0) {
		// 同理：没订阅者不置位，把"只发一次"的机会留给第一个订阅者。
		// 这行让本方法在无人订阅时是 O(1)——正是任务要求的"立刻返回、不做任何事"。
		return;
	}

	engine_ready_sent_ = true;

	Dictionary data;
	// 整个 info 原样带上：调用方（runtime）知道自己的版本号/端口/模式，
	// 这里不该逐字段挑选——挑漏了就是又一处"协议与实现漂移"。
	data["info"] = p_info;
	// spec 的 engine.ready fields = ["version", "mode", "port"]（specs/protocol.toml）。
	// 按"只加不改"把它们从 info 里提一份到顶层：客户端按 spec 读字段时不必先
	// 猜 info 的结构；不在 info 里就不写这个键（不写 null，null 会被当成"有值且为空"）。
	static const char *const kSpecFields[] = { "version", "mode", "port" };
	for (const char *field : kSpecFields) {
		const Variant *value = p_info.getptr(field);
		if (value != nullptr) {
			data[field] = *value;
		}
	}

	// 直接 _enqueue 而不是 emit_event：订阅者存在性上面刚判断过，
	// 再查一次哈希没有意义（与 tick() 里 scene.changed 的做法一致）。
	_enqueue(String(rpc::kEventEngineReady), data);
}

void EventHub::notify_shutting_down() {
	if (shutting_down_sent_ || sink_ == nullptr || subscriber_count_.is_empty()) {
		// 无订阅者 / 无出站口 / 已经发过：退出期不做任何多余工作。
		// 注意这里是**整张订阅表为空**才早退（而不是没人订阅 shutting_down）：
		// 即使没人订阅这一条，队列里可能还压着别人订阅的事件，
		// 那些同样需要在进程死掉之前送出去。
		shutting_down_sent_ = true;
		return;
	}

	shutting_down_sent_ = true;

	Dictionary data;
	// spec fields = ["reason"]。取值刻意保守：这是"进程正常退出"这一条路径发的，
	// 崩溃/被杀发不出来（也没有任何机制能在崩溃里发）。
	data["reason"] = "engine_exit";
	emit_event(StringName(rpc::kEventEngineShuttingDown), data);

	// **同步刷完**：tick() 不会再来，所以这里不能只刷 kMaxFlushPerTick 条。
	// 传整个队列长度即可：_enqueue 保证 queue_.size() <= kMaxQueuedEvents(512)，
	// 而 _flush 内部再取 MIN，所以这一次调用一定把队列排空。
	// 不写成 while 循环：万一将来 sink 侧出现"投递时又入队"的可能，
	// while 会变成退出期死循环——宁可少发几条也不要在退出路径上转不出去。
	_flush(kMaxQueuedEvents);
}

void EventHub::emit_log(const String &p_level, const String &p_text, bool p_truncated) {
	log_attempts_++;

	Dictionary data;
	data["level"] = p_level;
	// spec fields = ["level", "source", "text"]。source 目前恒为 "engine"：
	// 我们只旁听引擎自己的日志（OS::add_logger 那条链），
	// 不区分"脚本打的"还是"引擎打的"——那需要解析日志正文，不可靠。
	data["source"] = "engine";
	data["text"] = p_text;
	// truncated 只在**真的截断**时出现（与 path_is_logical 同一惯用法）：
	// 恒 false 的布尔字段会让人以为"截断随时可能发生"，而它是极端情况。
	if (p_truncated) {
		data["truncated"] = true;
	}

	emit_event(StringName(rpc::kEventLog), data);
}

// ---------------------------------------------------------------------------
// 自检
// ---------------------------------------------------------------------------

bool EventHub::is_known_event(const String &p_name) {
	for (int i = 0; i < kEventNameCount; i++) {
		if (p_name == kEventNames[i]) {
			return true;
		}
	}
	return false;
}

Vector<String> EventHub::known_event_names() {
	Vector<String> names;
	names.reserve(kEventNameCount);
	for (int i = 0; i < kEventNameCount; i++) {
		names.push_back(String(kEventNames[i]));
	}
	return names;
}

Dictionary EventHub::get_stats() const {
	Dictionary stats;

	Array available;
	Array unavailable;
	Dictionary by_event;

	for (int i = 0; i < kEventNameCount; i++) {
		const String name(kEventNames[i]);
		if (_source_state(StringName(name)) == SOURCE_OK) {
			available.push_back(name);
		} else {
			unavailable.push_back(name);
		}
		HashMap<String, int>::ConstIterator it = subscriber_count_.find(name);
		if (it) {
			by_event[name] = it->value;
		}
	}

	stats["available_events"] = available;
	stats["unavailable_events"] = unavailable;
	stats["by_event"] = by_event;

	// 采集源的**真实**状态（ok / failed / pending）。
	// 这一项是为了回答"到底连上了哪些信号"：只看 available_events 分不出
	// "还没到初始化完"（pending）和"这个构建根本没有"（failed）。
	Dictionary sources;
	sources[rpc::kEventSceneChanged] = _source_state(StringName(rpc::kEventSceneChanged)) == SOURCE_OK ? "ok" : (_source_state(StringName(rpc::kEventSceneChanged)) == SOURCE_FAILED ? "failed" : "pending");
	sources[rpc::kEventSceneFileChanged] = _source_state(StringName(rpc::kEventSceneFileChanged)) == SOURCE_OK ? "ok" : (_source_state(StringName(rpc::kEventSceneFileChanged)) == SOURCE_FAILED ? "failed" : "pending");
	sources[rpc::kEventEditorSelectionChanged] = _source_state(StringName(rpc::kEventEditorSelectionChanged)) == SOURCE_OK ? "ok" : (_source_state(StringName(rpc::kEventEditorSelectionChanged)) == SOURCE_FAILED ? "failed" : "pending");
	sources[rpc::kEventEditorStateChanged] = _source_state(StringName(rpc::kEventEditorStateChanged)) == SOURCE_OK ? "ok" : (_source_state(StringName(rpc::kEventEditorStateChanged)) == SOURCE_FAILED ? "failed" : "pending");
	// 生命周期与日志：源是本模块自己，永远是 ok（任何构建都成立）。
	// 写死而不是走 _source_state：它们没有"安装"这一步，走那套三态只会误导。
	sources[rpc::kEventEngineReady] = "ok";
	sources[rpc::kEventEngineShuttingDown] = "ok";
	sources[rpc::kEventLog] = "ok";
	stats["sources"] = sources;

	stats["installed"] = connections_.size() > 0;
	stats["connections"] = int(connections_.size());
	stats["install_attempts"] = install_attempts_;

	stats["peers"] = int(peers_.size());
	stats["queue_depth"] = int(queue_.size());
	stats["max_queue"] = kMaxQueuedEvents;
	stats["max_flush_per_tick"] = kMaxFlushPerTick;

	stats["emitted"] = int64_t(emitted_total_);
	stats["sent"] = int64_t(sent_total_);
	stats["dropped"] = int64_t(dropped_total_);
	stats["rate_limited"] = int64_t(rate_limited_total_);
	stats["merged"] = int64_t(merged_total_);
	stats["state_samples"] = int64_t(state_samples_);
	stats["file_events_suppressed"] = int64_t(suppressed_file_events_);
	stats["scene_seq"] = int64_t(scene_seq_);
	stats["min_interval_cap_ms"] = kMaxMinIntervalMs;

	// 生命周期与日志的观测点：
	//   engine_ready_sent       —— "只发一次"有没有用掉（false + 有 peer = 还没到时机）
	//   log_attempts            —— 进过 emit_log 的次数（含无人订阅早退）
	//   log_attempts - by_event[log] 的发送差额，能看出日志通道是否被限速/丢弃
	stats["engine_ready_sent"] = engine_ready_sent_;
	stats["shutting_down_sent"] = shutting_down_sent_;
	stats["log_attempts"] = int64_t(log_attempts_);

	return stats;
}

String EventHub::_brief_for(const String &p_name, const Dictionary &p_data) {
	if (p_name == "scene.changed") {
		return vformat(String::utf8("+%d -%d ~%d (seq %d)"),
				int(p_data.get("added", 0)), int(p_data.get("removed", 0)),
				int(p_data.get("changed", 0)), int(p_data.get("seq", 0)));
	}
	if (p_name == "scene.file_changed") {
		return vformat(String::utf8("%s %s"), String(p_data.get("kind", "")), String(p_data.get("path", "")));
	}
	if (p_name == "editor.selection_changed") {
		const Array nodes = p_data.get("nodes", Array());
		return vformat(String::utf8("%d 个节点选中"), int(nodes.size()));
	}
	if (p_name == "editor.state_changed") {
		return vformat(String::utf8("%s running=%s"), String(p_data.get("main_screen", "")),
				p_data.get("is_running", false) ? "true" : "false");
	}
	if (p_name == "log") {
		String text = p_data.get("text", String());
		if (text.length() > 96) {
			text = text.substr(0, 96) + String::utf8("…");
		}
		return vformat(String::utf8("[%s] %s"), String(p_data.get("level", "")), text);
	}
	if (p_name == "task.progress") {
		return vformat(String::utf8("%s %d/%d"), String(p_data.get("id", "")),
				int(p_data.get("done", 0)), int(p_data.get("total", 0)));
	}
	if (p_name == "task.finished") {
		return vformat(String::utf8("%s %s"), String(p_data.get("id", "")),
				bool(p_data.get("ok", false)) ? String::utf8("成功") : String::utf8("失败"));
	}
	if (p_name == "engine.ready") {
		return vformat(String::utf8("%s @ %d"), String(p_data.get("mode", "")), int(p_data.get("port", 0)));
	}
	if (p_name == "engine.shutting_down") {
		return String(p_data.get("reason", String()));
	}
	return String();
}

Array EventHub::get_recent_events(int p_max) const {
	Array out;
	if (p_max <= 0) {
		return out;
	}
	const int total = int(recent_events_.size());
	const int begin = total > p_max ? total - p_max : 0;
	for (int i = begin; i < total; i++) {
		const RecentEvent &re = recent_events_[i];
		Dictionary d;
		d["name"] = re.name;
		d["brief"] = re.brief;
		d["msec"] = re.msec;
		out.push_back(d);
	}
	return out;
}

} // namespace agenthost