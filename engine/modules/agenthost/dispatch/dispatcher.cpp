#include "dispatcher.h"

#include "core/config/engine.h"
#include "core/io/json.h"
#include "core/os/os.h"
#include "core/variant/array.h"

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
// 与只读档的差别是下面这 8 个能力位：
//   scene.write / resource.write / fs.write / editor.scene / editor.select /
//   editor.undo / undo.inspect / editor.ui.write
//
// 其中 6 个是"改动必然进撤销栈"的（scene/resource 改动、开场景、改选中、撤销本身、
// 读撤销栈）；fs.write 与 editor.ui.write 是例外，理由见下面各自的注释。
//
// 危险档（editor.ui.input / editor.ui.dialog 等）**不在**这里：它们要
// --agent-allow-danger，那是 M6 的事。少一个能力位只是"工具不出现"，
// 多一个能力位可能就是"agent 把你的场景删了"，所以这份清单只加不减。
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
	"undo.inspect",
	// editor.ui.write 是"动用户的视线不动项目内容"的那一类（切主屏幕、聚焦、
	// 换工具模式、开关面板）。它**刻意不进 UndoRedo**：撤销栈是给场景内容用的，
	// agent 切了个面板之后用户按 Ctrl+Z，不该把界面弹回去。
	// 这类操作仍然不可撤销地改变了用户当下的工作状态，所以归写入档而不是只读档。
	"editor.ui.write",
};

constexpr int kEditorWriteCapabilityCount = int(sizeof(kEditorWriteCapabilities) / sizeof(kEditorWriteCapabilities[0]));

// FNV-1a，32 位。etag 只需"内容变了就变"，不需要抗碰撞强度。
uint32_t _fnv1a(uint32_t p_hash, const String &p_text) {
	uint32_t h = p_hash;
	for (int i = 0; i < p_text.length(); i++) {
		h ^= uint32_t(p_text[i]);
		h *= 16777619u;
	}
	return h;
}

String _hex8(uint32_t p_value) {
	return String::num_uint64(p_value, 16).pad_zeros(8);
}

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
		if (ps_type == "int") {
			if (ps.min_value != INT64_MIN) {
				p["min"] = ps.min_value;
			}
			if (ps.max_value != INT64_MAX) {
				p["max"] = ps.max_value;
			}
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
	// 只读 6 个 + 写入 6 个 = [profiles.editor] 的 12 个。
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
	if (p_def.undo && !is_undo_available()) {
		return false;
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
		h = _fnv1a(h, String::utf8(def->name));
		h = _fnv1a(h, String::utf8(def->capability));
	}

	// 协议版本进 etag：协议升级后即使工具集不变，控制面也该重新拉一次 schema。
	return vformat("t%d-%s", rpc::kProtocolVersion, _hex8(h));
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
	requests_total_++;

	String method;
	Variant id;
	bool has_id = false;
	rpc::ErrorCode frame_error = rpc::ErrorCode::InvalidRequest;
	String frame_message;
	Dictionary frame_data;

	if (!_check_frame(p_msg, method, id, has_id, frame_error, frame_message, frame_data)) {
		errors_total_++;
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
			if (!out.response.is_empty()) {
				sink_->send_text(p_peer_id, JSON::stringify(out.response));
			}
			sink_->close_peer(p_peer_id, out.close_code, out.close_reason);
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
		errors_total_++;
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
			if (!out.response.is_empty()) {
				sink_->send_text(q.peer_id, JSON::stringify(out.response));
			}
			if (out.close_after) {
				sink_->close_peer(q.peer_id, out.close_code, out.close_reason);
			}
		}
	}

	// 队头积压到一定量再整体前移，避免每条请求都 O(n) 搬移。
	if (queue_head_ >= 128) {
		_compact_queue();
	}

	const uint64_t used = OS::get_singleton()->get_ticks_usec() - start;
	frame_budget_used_us_.observe(used);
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

	CallResult cr = _route(s, method, params);
	if (!cr.ok) {
		errors_total_++;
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
	return out;
}

Dispatcher::CallResult Dispatcher::_route(Session &r_session, const String &p_method, const Dictionary &p_params) {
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
		return _method_tools_call(r_session, p_params);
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
	if (m == StringName(rpc::kMethodAgentSubscribe) || m == StringName(rpc::kMethodAgentUnsubscribe)) {
		return _method_unsupported(p_method);
	}
	if (m == StringName(rpc::kMethodCancel)) {
		// M1 没有异步任务，取消是空操作但要回成功：失败会误导控制面以为协议坏了。
		CallResult cr;
		Dictionary r;
		cr.value = r;
		return cr;
	}
	if (m == StringName(rpc::kMethodProgress)) {
		CallResult cr;
		Dictionary r;
		cr.value = r;
		return cr;
	}

	CallResult cr;
	cr.ok = false;
	cr.error = rpc::ErrorCode::MethodNotFound;
	cr.data["method"] = p_method;
	return cr;
}

Dispatcher::CallResult Dispatcher::_method_unsupported(const String &p_method) const {
	CallResult cr;
	cr.ok = false;
	cr.error = rpc::ErrorCode::Unsupported;
	cr.message = vformat(String::utf8("%s 在 M1 还未实现：事件流属于 M2（docs/11-roadmap.md）"), p_method);
	cr.data["method"] = p_method;
	cr.data["milestone"] = "M2";
	return cr;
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
		cr.message = String::utf8("申请的能力位超出启动层上限（默认只读 6 个；写能力需启动时加 --agent-write）");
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
			_hex8(uint32_t(uint64_t(r_session.peer_id) * 2654435761u)),
			_hex8(uint32_t(salt ^ (salt >> 32))));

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
// tools.call
// ---------------------------------------------------------------------------

Dispatcher::CallResult Dispatcher::_method_tools_call(Session &r_session, const Dictionary &p_params) {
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
	if (def == nullptr || !_is_visible(r_session, *def)) {
		cr.ok = false;
		cr.error = rpc::ErrorCode::ToolNotVisible;
		cr.data["tool"] = name;
		return cr;
	}

	Dictionary args;
	if (p_params.has("args")) {
		const Variant &av = p_params["args"];
		if (av.get_type() == Variant::DICTIONARY) {
			args = av;
		} else if (av.get_type() != Variant::NIL) {
			cr.ok = false;
			cr.error = rpc::ErrorCode::InvalidParams;
			cr.message = String::utf8("args 必须是对象");
			cr.data["param"] = "args";
			cr.data["got"] = av;
			return cr;
		}
	}

	bool dry_run = false;
	if (p_params.has("dry_run")) {
		if (p_params["dry_run"].get_type() != Variant::BOOL) {
			cr.ok = false;
			cr.error = rpc::ErrorCode::InvalidParams;
			cr.data["param"] = "dry_run";
			return cr;
		}
		dry_run = p_params["dry_run"];
	}

	if (dry_run && !def->dry_run) {
		cr.ok = false;
		cr.error = rpc::ErrorCode::InvalidParams;
		cr.message = vformat(String::utf8("%s 不支持 dry_run（它是只读工具，本身就没有副作用）"), name);
		cr.data["param"] = "dry_run";
		cr.data["tool"] = name;
		return cr;
	}

	if (p_params.has("timeout_ms")) {
		const Variant &tv = p_params["timeout_ms"];
		// 同样：线上整数一律是 FLOAT，必须归一化后再比范围。
		int64_t timeout_ms = 0;
		if (!coerce_int(tv, timeout_ms)) {
			cr.ok = false;
			cr.error = rpc::ErrorCode::InvalidParams;
			cr.message = String::utf8("timeout_ms 必须是整数");
			cr.data["param"] = "timeout_ms";
			cr.data["got"] = tv;
			return cr;
		}
		if (timeout_ms < 1 || timeout_ms > limits_.max_request_timeout_ms) {
			cr.ok = false;
			cr.error = rpc::ErrorCode::InvalidParams;
			cr.message = vformat(String::utf8("timeout_ms 应在 [1, %d] 之间"), limits_.max_request_timeout_ms);
			cr.data["param"] = "timeout_ms";
			return cr;
		}
	}

	// 参数校验在这里做，工具实现里不再重复检查：一个决定只写一次。
	Dictionary filled;
	String bad_param;
	String bad_reason;
	bool args_clamped = false;
	if (!registry_.validate_args(*def, args, filled, bad_param, bad_reason, args_clamped)) {
		cr.ok = false;
		cr.error = rpc::ErrorCode::InvalidParams;
		cr.message = vformat(String::utf8("%s 的 %s %s"), name, bad_param, bad_reason);
		cr.data["tool"] = name;
		cr.data["param"] = bad_param;
		if (args.has(bad_param)) {
			cr.data["got"] = args[bad_param];
		}
		// hint 说 "data.schema 给出该参数的 JSON Schema"，那就真的给。
		cr.data["schema"] = build_tool_schema(*def);
		return cr;
	}

	ToolContext ctx;
	ctx.peer_id = r_session.peer_id;
	ctx.args = &filled;
	ctx.handles = &handles_;
	ctx.dry_run = dry_run;
	// limit 被夹取过就要让工具知道，它会并进自己的 truncated 判断。
	ctx.args_clamped = args_clamped;
	// 撤销通道：可能为空（模板构建）或不可用（无编辑器）。写工具必须自己
	// 区分这两种情况，因为"压根没有撤销能力"要在 tools.list 阶段就消失，
	// 而"这次撤销失败"是一条错误响应。
	ctx.undo = undo_;

	const uint64_t t0 = OS::get_singleton()->get_ticks_usec();
	const ToolOutcome outcome = def->fn(ctx);
	const uint64_t elapsed_us = OS::get_singleton()->get_ticks_usec() - t0;

	if (!outcome.ok) {
		cr.ok = false;
		cr.error = outcome.error;
		cr.message = outcome.message;
		cr.data = outcome.error_data;
		cr.data["tool"] = name;
		return cr;
	}

	Dictionary r;
	r["ok"] = true;
	r["result"] = outcome.value;
	// 有撤销步骤就给序号，没有就回 null——**不回 0**：0 会被误读成"第 0 步"。
	// dry_run 与只读工具都不会产生序号，这里统一走 else 分支。
	if (outcome.undo_seq > 0) {
		r["undo_seq"] = outcome.undo_seq;
	} else {
		r["undo_seq"] = Variant();
	}
	r["ms"] = int64_t(elapsed_us / 1000);
	r["dry_run"] = dry_run;

	cr.value = r;
	return cr;
}

// ---------------------------------------------------------------------------
// agent.stats
// ---------------------------------------------------------------------------

Dispatcher::CallResult Dispatcher::_method_stats(const Session &r_session, const Dictionary &p_params) const {
	CallResult cr;

	Dictionary latency;
	latency["count"] = int64_t(request_latency_us_.count());
	latency["p50_us"] = int64_t(request_latency_us_.percentile(50.0));
	latency["p99_us"] = int64_t(request_latency_us_.percentile(99.0));
	latency["max_us"] = int64_t(request_latency_us_.max());

	// 帧预算是另一个指标：每帧一次采样，用来判断"我们有没有占满主线程"。
	// 空转帧也要记，否则刚好在空闲时看到的数字会显得一切正常。
	Dictionary frame_budget;
	frame_budget["samples"] = int64_t(frame_budget_used_us_.count());
	frame_budget["p50_us"] = int64_t(frame_budget_used_us_.percentile(50.0));
	frame_budget["p99_us"] = int64_t(frame_budget_used_us_.percentile(99.0));
	frame_budget["max_us"] = int64_t(frame_budget_used_us_.max());

	Dictionary tasks;
	tasks["queued"] = queued_count();
	tasks["inflight"] = 0; // M1 全是同步工具，没有在飞的任务

	Dictionary r;
	r["requests"] = int64_t(requests_total_);
	r["errors"] = int64_t(errors_total_);
	r["latency"] = latency;
	r["frame_budget"] = frame_budget;
	r["tasks"] = tasks;
	r["handles"] = handles_.handle_count();
	r["leases"] = handles_.lease_count();
	r["peers"] = sessions_.size();
	r["session_id"] = r_session.session_id;

	cr.value = r;
	return cr;
}

} // namespace agenthost