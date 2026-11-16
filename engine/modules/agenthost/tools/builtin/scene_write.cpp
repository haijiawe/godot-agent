#include "tools/builtin/register_builtin_tools.h"

#include "core/io/resource.h"
#include "core/math/math_funcs.h"
#include "core/object/class_db.h"
#include "core/object/object.h"
#include "core/os/os.h"
#include "core/string/ustring.h"
#include "core/templates/local_vector.h"
#include "core/templates/vector.h"
#include "core/variant/array.h"
#include "core/variant/callable.h"
#include "core/variant/dictionary.h"

#include "dispatch/tool_registry.h"
#include "handle/handle_table.h"
#include "protocol/errors.h"
#include "undo/undo_seam.h"
#include "tools/builtin/scene_internal.h"

#include "scene/main/node.h"
#include "scene/main/scene_tree.h"
// get_root() 返回 Window*，而 Window 在 scene_tree.h 里只有前向声明；
// 把 Window* 当 Node* 返回需要完整类型，否则 MSVC 报 C2440/C2139。
#include "scene/main/window.h"

namespace agenthost {

namespace {

// 写工具用到的共享 helper（_jsonable 用于回读旧值，_resolve_node 用于把句柄
// 解析成 Node*）。定义在 scene_tools.cpp 的 scene_detail 里，这里只引进名字。
using scene_detail::ResolveResult;
using scene_detail::_jsonable;
using scene_detail::_resolve_node;

// ===========================================================================
// 写工具（M3）
//
// 每个写工具都走同一个骨架，顺序固定：
//   1. 前置条件：撤销服务可用、没有开着的事务、编辑器里开着场景；
//   2. 目标与参数校验：全部在 begin() **之前**做完，避免"事务开了才发现参数错"；
//   3. 登记：一串 add_*，do 侧改、undo 侧还原，成对出现；
//   4. commit()：dry_run 时同一串登记落进计划，一行不改（undo_seam.h 的设计意图）。
//
// 三处容易写错的地方（undo/ 的实现注释里有更细的依据）：
//   - 删节点的 undo 侧必须有 add_reference(Undo, node)。撤销栈丢弃历史时会对
//     非 RefCounted 的对象直接 memdelete（core/object/undo_redo.cpp:39-49），
//     没有这条引用的话，撤销之后再重做就是 use-after-free；
//   - undo 列表按**登记顺序正向**执行，不是倒序，所以"add_child → set_owner →
//     move_child"必须按这个顺序登记；
//   - 任何一步登记失败都要 abort()。留一个开着的事务会让后面每次写调用都
//     报 ERR_BUSY，而 agent 只会认为"工具坏了"。
// ===========================================================================

// 删除超过这个节点数就需要人来确认（specs/tools/scene.toml:271、docs/07 §5）。
constexpr int kDeleteConfirmThreshold = 10;

// 撤销动作名前缀。这是**契约**，不是文案：
// specs/tools/scene.toml 的 editor.undo(agent_only=true) 靠这个前缀判断
// "这一步是不是 agent 做的"，好让人能只撤 agent 的操作、不撤自己的。
// 漏加一个的症状是"这一个工具的步骤 agent_only 撤不到"。
constexpr const char *kAgentActionPrefix = "[agent] ";

String _agent_action(const String &p_what) {
	return String(kAgentActionPrefix) + p_what;
}

// 确认令牌活多久。与 specs/capabilities.toml 的 [confirmation] token_ttl_ms 一致。
constexpr uint64_t kConfirmTtlMs = 30000;

// 撤销服务的 Error → RPC 错误码。翻译只发生在这一层：
// undo/ 不认识 rpc::ErrorCode，dispatch 不认识 Godot 的 Error。
rpc::ErrorCode _undo_error_code(const UndoOutcome &p_out) {
	switch (p_out.error) {
		case ERR_UNAVAILABLE:
			return rpc::ErrorCode::CapabilityDenied;
		case ERR_UNCONFIGURED:
			return rpc::ErrorCode::PreconditionFailed;
		case ERR_BUSY:
			return rpc::ErrorCode::Busy;
		case ERR_INVALID_PARAMETER:
			return rpc::ErrorCode::InvalidParams;
		case ERR_DOES_NOT_EXIST:
			return rpc::ErrorCode::StaleHandle;
		default:
			return rpc::ErrorCode::InternalError;
	}
}

ToolOutcome _undo_failure(const UndoOutcome &p_out, const Dictionary &p_data = Dictionary()) {
	Dictionary data = p_data.duplicate();
	if (!p_out.detail.is_empty()) {
		// 撤销层给的是给人看的一句话；放进 data 而不是覆盖 message，
		// 让 dispatch 仍能用生成物里的标准 message（错误码语义不漂）。
		data["detail"] = p_out.detail;
	}
	return ToolOutcome::failure(_undo_error_code(p_out), p_out.detail, data);
}

// 写工具的统一前置检查。失败时 r_out 已填好，调用点直接 return r_out。
bool _require_undo(ToolContext &p_ctx, ToolOutcome &r_out) {
	if (p_ctx.undo == nullptr || !p_ctx.undo->is_available()) {
		r_out = ToolOutcome::failure(rpc::ErrorCode::CapabilityDenied,
				String::utf8("这个进程没有可用的撤销栈（模板构建或编辑器未初始化），写操作一律不可用"));
		return false;
	}
	if (p_ctx.undo->has_open_transaction()) {
		// 走到这里说明上一个工具没正确收尾。报 precondition_failed 而不是 busy：
		// agent 能做的是"稍后重试"，而不是"换个参数再试"。
		r_out = ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("上一个写操作的事务还没结束（commit 或 abort），请稍后重试"));
		return false;
	}
	return true;
}

UndoOutcome _begin_write(ToolContext &p_ctx, const String &p_action_name) {
	return p_ctx.dry_run ? p_ctx.undo->begin_dry_run(p_action_name) : p_ctx.undo->begin(p_action_name);
}

// 本次写操作在撤销栈里的序号。
//
// 撤销栈本身不对外暴露 history id，所以用 service 的 commit 计数当序号：
// 同一进程内单调递增，两次成功的提交不会给出同一个值。0 只表示"没有可撤销步骤"。
// dry_run 不产生可撤销步骤，恒 0。
int64_t _write_seq(ToolContext &p_ctx) {
	if (p_ctx.dry_run || p_ctx.undo == nullptr) {
		return 0;
	}
	const Variant commits = p_ctx.undo->get_stats().get("commit", 0);
	return int64_t(commits);
}

// 写操作的场景根。写工具与读工具的区别：读可以退到 root window（好让自检跑通），
// 写不行——没有打开的场景时，撤销事务压根开不起来，提前报清楚比让 undo/ 报
// ERR_UNCONFIGURED 更好读。
Node *_write_scene_root(String &r_error) {
	SceneTree *tree = SceneTree::get_singleton();
	if (tree == nullptr) {
		r_error = String::utf8("SceneTree 还没初始化（引擎仍在启动，或这不是主循环）");
		return nullptr;
	}
	Node *root = tree->get_edited_scene_root();
	if (root == nullptr) {
		r_error = String::utf8("编辑器当前没有打开场景。写操作需要先打开一个场景（editor.scene.open）");
		return nullptr;
	}
	return root;
}

// 取一个 handle 型参数并解析成节点。失败时 r_out 已填好。
bool _resolve_arg_node(HandleTable &r_handles, const Dictionary &p_args, const char *p_param,
		Node *&r_node, ToolOutcome &r_out, int p_peer_id = -1) {
	const int handle = p_args[p_param];
	String reason;
	const ResolveResult rr = _resolve_node(r_handles, handle, r_node, reason, p_peer_id);

	Dictionary data;
	data["param"] = String(p_param);
	data["handle"] = handle;

	if (rr == ResolveResult::STALE) {
		r_out = ToolOutcome::failure(rpc::ErrorCode::StaleHandle, reason, data);
		return false;
	}
	if (rr == ResolveResult::UNKNOWN) {
		r_out = ToolOutcome::failure(rpc::ErrorCode::NotFound, reason, data);
		return false;
	}
	return true;
}

// 属性名 → 声明类型。找不到返回 false（说明这个名字根本不是属性）。
bool _find_property_type(Object *p_object, const StringName &p_name, Variant::Type &r_type) {
	List<PropertyInfo> props;
	p_object->get_property_list(&props);
	for (const PropertyInfo &pi : props) {
		if (pi.name == p_name) {
			r_type = pi.type;
			return true;
		}
	}
	return false;
}

// 值的类型与声明类型是否兼容。
//
// 为什么要自己判一遍：node->set() 遇到类型不匹配只是打一条 ERROR 然后什么都不做，
// 工具会"成功"返回，agent 以为属性改了。这里提前拒掉，让它拿到明确的 invalid_params。
bool _value_compatible(Variant::Type p_expected, const Variant &p_value) {
	const Variant::Type got = p_value.get_type();
	if (p_expected == Variant::NIL || got == Variant::NIL) {
		return true; // NIL 表示"没声明类型 / 显式置空"，放行
	}
	if (p_expected == got) {
		return true;
	}
	// JSON 来的数字全是 FLOAT（core/io/json.cpp:391-396），校验层已把"恰好是
	// 整数的浮点"归一化成 INT；这里再放行 INT↔FLOAT，但 INT 属性只接受整值浮点，
	// 否则 1.5 会被引擎静默截成 1。
	if (p_expected == Variant::INT && got == Variant::FLOAT) {
		const double d = p_value;
		return Math::is_finite(d) && d == Math::floor(d);
	}
	if (p_expected == Variant::FLOAT && got == Variant::INT) {
		return true;
	}
	// STRING / STRING_NAME 在引擎里可以互相赋；OBJECT 派生由引擎自己判。
	if ((p_expected == Variant::STRING && got == Variant::STRING_NAME) ||
			(p_expected == Variant::STRING_NAME && got == Variant::STRING)) {
		return true;
	}
	return false;
}

// 把 accepts 清单拼成一句话里的"接受 A 或 B 或 C"。
// 拼不出来的类型返回空串，调用方退回原来的通用提示。
String _accepts_text(Variant::Type p_expected) {
	const Array accepts = scene_detail::accepts_for(p_expected);
	String text;
	for (int i = 0; i < int(accepts.size()); i++) {
		if (i > 0) {
			text += String::utf8(i == int(accepts.size()) - 1 ? " 或 " : "、");
		}
		text += String(accepts[i]);
	}
	return text;
}

// 类型不匹配时统一造 error.data。
//
// 这里刻意把"能改对"的信息全塞进 data：accepts 列出全部形状、example 是一个
// 能直接粘贴的完整属性字典。实测真模型拿到通用 hint（"data.schema 给出参数的
// JSON Schema"）之后会原地打转，因为那句话解释的是"去哪查"，不是"该怎么写"。
Dictionary _type_error_data(const String &p_prop, Variant::Type p_expected, Variant::Type p_got) {
	Dictionary data;
	data["param"] = "properties";
	data["property"] = p_prop;
	data["expected"] = Variant::get_type_name(p_expected);
	// got 用**原始** JSON 类型名：agent 传的是 Array 就该看到 Array，
	// 而不是我们内部试转一圈之后的中间类型。
	data["got"] = Variant::get_type_name(p_got);
	const Array accepts = scene_detail::accepts_for(p_expected);
	if (!accepts.is_empty()) {
		data["accepts"] = accepts;
		const Dictionary example = scene_detail::example_for(p_prop, p_expected);
		if (!example.is_empty()) {
			data["example"] = example;
		}
		data["hint"] = String::utf8("按 data.example 的形状重发；data.accepts 列出全部可接受形状");
	}
	return data;
}

// 类型不匹配时的 message。有 accepts 时说清"接受什么"，没有时退回通用说法。
String _type_error_message(const String &p_prop, Variant::Type p_expected, Variant::Type p_got) {
	const String accepts = _accepts_text(p_expected);
	if (accepts.is_empty()) {
		return vformat(String::utf8("属性 \"%s\" 需要 %s，收到 %s"), p_prop,
				Variant::get_type_name(p_expected), Variant::get_type_name(p_got));
	}
	return vformat(String::utf8("属性 \"%s\" 需要 %s；接受 %s，收到 %s"), p_prop,
			Variant::get_type_name(p_expected), accepts, Variant::get_type_name(p_got));
}

// 递归收集要删除的节点（含/不含子节点）。
void _collect_victims(Node *p_node, bool p_include_children, LocalVector<Node *> &r_out) {
	r_out.push_back(p_node);
	if (!p_include_children) {
		return;
	}
	const int count = p_node->get_child_count(false);
	for (int i = 0; i < count; i++) {
		_collect_victims(p_node->get_child(i, false), true, r_out);
	}
}

// 删除范围的指纹。确认令牌绑的就是它：两次调用之间场景变了，令牌自动失效。
String _delete_fingerprint(const LocalVector<Node *> &p_victims) {
	String fp;
	for (const Node *node : p_victims) {
		fp += String(node->get_path());
		fp += String::utf8("\n");
	}
	return fp;
}

// 确认令牌 = 指纹 + 会话 + 句柄 + 时间槽 的哈希。
//
// 为什么不用一张"令牌表"：那需要跨调用的可变状态（过期清理、容量上限、
// 进程退出时的清理），而这张表本身就是个隐患。改成纯函数之后：
//   - 无状态，没有泄漏、没有并发问题；
//   - 令牌只对"同一个人、同一个节点、同一段场景内容、同一个 30 秒窗口"有效。
// 代价是令牌在时间槽边界会提前失效（最多 30 秒），agent 重试拿新令牌即可。
String _confirm_token(int p_peer_id, int p_handle, const String &p_fingerprint, uint64_t p_slot) {
	uint32_t h = 2166136261u; // FNV-1a 32 位，和 dispatcher 的 etag 同一套算法
	const auto feed = [&h](uint64_t p_value) {
		for (int i = 0; i < 8; i++) {
			h ^= uint32_t((p_value >> (i * 8)) & 0xFF);
			h *= 16777619u;
		}
	};
	feed(uint64_t(uint32_t(p_peer_id)));
	feed(uint64_t(uint32_t(p_handle)));
	for (int i = 0; i < p_fingerprint.length(); i++) {
		h ^= uint32_t(p_fingerprint[i]);
		h *= 16777619u;
	}
	feed(p_slot);
	return String::num_uint64(uint64_t(h), 16).pad_zeros(8);
}

uint64_t _confirm_slot() {
	return OS::get_singleton()->get_ticks_msec() / kConfirmTtlMs;
}

String _mint_confirm(int p_peer_id, int p_handle, const String &p_fingerprint) {
	return _confirm_token(p_peer_id, p_handle, p_fingerprint, _confirm_slot());
}

// 校验令牌。容忍前一个时间槽，这样令牌的实际寿命在 (0, 60s) 之间而不是恰好 30s。
bool _verify_confirm(const String &p_token, int p_peer_id, int p_handle, const String &p_fingerprint) {
	if (p_token.is_empty()) {
		return false;
	}
	const uint64_t slot = _confirm_slot();
	if (p_token == _confirm_token(p_peer_id, p_handle, p_fingerprint, slot)) {
		return true;
	}
	return slot > 0 && p_token == _confirm_token(p_peer_id, p_handle, p_fingerprint, slot - 1);
}

// 登记一条 do/undo 调用，失败时立刻返回 false 让调用点 abort。
bool _reg_call(UndoService *p_undo, UndoOp p_side, Object *p_object, const char *p_method,
		const Vector<Variant> &p_args, ToolOutcome &r_out) {
	const UndoOutcome out = p_undo->add_call(p_side, p_object, StringName(p_method), p_args);
	if (!out.ok()) {
		r_out = _undo_failure(out);
		return false;
	}
	return true;
}

bool _reg_prop(UndoService *p_undo, UndoOp p_side, Object *p_object, const StringName &p_property,
		const Variant &p_value, ToolOutcome &r_out) {
	const UndoOutcome out = p_undo->add_property(p_side, p_object, p_property, p_value);
	if (!out.ok()) {
		r_out = _undo_failure(out);
		return false;
	}
	return true;
}

bool _reg_ref(UndoService *p_undo, UndoOp p_side, Object *p_object, ToolOutcome &r_out) {
	const UndoOutcome out = p_undo->add_reference(p_side, p_object);
	if (!out.ok()) {
		r_out = _undo_failure(out);
		return false;
	}
	return true;
}

// ---------------------------------------------------------------------------
// scene.node.create
// ---------------------------------------------------------------------------

// 一个待创建节点的登记序列。
//
// do 侧顺序：keep_alive → 设属性 → add_child → set_name → set_owner
//   - keep_alive 必须在最前：撤销把节点摘下树之后，靠它让节点活到重做；
//   - 属性在 add_child 之前设，此时节点还没有父节点，不会触发任何通知；
//   - set_name 在 add_child 之后：Node::set_name 会经父节点做重名去重
//     （scene/main/node.cpp:1459，force_human_readable=true），
//     放在 add_child 之前的话父节点为空，重名不会被处理；
//   - set_owner 最后：owner 要求节点已经在树里。
// undo 侧只有一条 remove_child —— 属性与 owner 由重做时的 do 侧重新设一遍，
// 所以不需要 undo 侧的属性还原（多登记只会让"撤销一步"变成"撤销好几步"的错觉）。
bool _register_create(UndoService *p_undo, Node *p_parent, Node *p_node, Node *p_owner,
		const Dictionary &p_props, const String &p_desired_name, ToolOutcome &r_out) {
	Dictionary label;
	label["type"] = p_node->get_class();
	label["parent"] = scene_detail::scene_path(p_parent);
	if (!p_desired_name.is_empty()) {
		label["name"] = p_desired_name;
	}
	p_undo->label_next_step("create_node", label);

	if (!_reg_ref(p_undo, UndoOp::Do, p_node, r_out)) {
		return false;
	}

	for (const KeyValue<Variant, Variant> &kv : p_props) {
		if (!_reg_prop(p_undo, UndoOp::Do, p_node, StringName(String(kv.key)), kv.value, r_out)) {
			return false;
		}
	}

	Vector<Variant> node_arg;
	node_arg.push_back(p_node);

	if (!_reg_call(p_undo, UndoOp::Do, p_parent, "add_child", node_arg, r_out)) {
		return false;
	}

	if (!p_desired_name.is_empty()) {
		Vector<Variant> name_arg;
		name_arg.push_back(p_desired_name);
		if (!_reg_call(p_undo, UndoOp::Do, p_node, "set_name", name_arg, r_out)) {
			return false;
		}
	}

	if (p_owner != nullptr) {
		Vector<Variant> owner_arg;
		owner_arg.push_back(p_owner);
		if (!_reg_call(p_undo, UndoOp::Do, p_node, "set_owner", owner_arg, r_out)) {
			return false;
		}
	}

	return _reg_call(p_undo, UndoOp::Undo, p_parent, "remove_child", node_arg, r_out);
}

ToolOutcome _tool_scene_node_create(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	HandleTable &handles = *p_ctx.handles;

	ToolOutcome deny;
	if (!_require_undo(p_ctx, deny)) {
		return deny;
	}

	String scene_error;
	Node *scene_root = _write_scene_root(scene_error);
	if (scene_root == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, scene_error);
	}

	Node *parent = scene_root;
	if (args.has("parent")) {
		ToolOutcome err;
		if (!_resolve_arg_node(handles, args, "parent", parent, err, p_ctx.peer_id)) {
			return err;
		}
	}
	if (!parent->is_inside_tree()) {
		Dictionary data;
		data["param"] = "parent";
		data["path"] = scene_detail::scene_path(parent);
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("父节点不在场景树里，挂上去的节点也不会在树里（无法设 owner）"), data);
	}

	Node *owner = scene_root;
	if (args.has("owner")) {
		ToolOutcome err;
		if (!_resolve_arg_node(handles, args, "owner", owner, err, p_ctx.peer_id)) {
			return err;
		}
	}
	if (owner != parent && !owner->is_ancestor_of(parent)) {
		Dictionary data;
		data["param"] = "owner";
		data["path"] = scene_detail::scene_path(owner);
		return ToolOutcome::failure(rpc::ErrorCode::Conflict,
				String::utf8("owner 必须是父节点本身或它的祖先，否则这个节点不会被存进场景"), data);
	}

	const String type_name = args["type"];
	if (type_name.is_empty() || !ClassDB::can_instantiate(type_name)) {
		Dictionary data;
		data["param"] = "type";
		data["type"] = type_name;
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				vformat(String::utf8("\"%s\" 不是一个可实例化的类（必须是 Node 的派生类）"), type_name), data);
	}

	int64_t count = 1;
	if (args.has("count")) {
		if (!coerce_int(args["count"], count) || count < 1) {
			Dictionary data;
			data["param"] = "count";
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					String::utf8("count 必须是 >=1 的整数"), data);
		}
	}
	if (count > 100) {
		Dictionary data;
		data["count"] = count;
		data["milestone"] = "M4";
		return ToolOutcome::failure(rpc::ErrorCode::Unsupported,
				String::utf8("count>100 需要异步任务基础设施（task_id + task.finished 事件），当前里程碑还没有："
							  "请分多次调用，每次 <=100"),
				data);
	}

	const String requested_name = args.has("name") ? String(args["name"]) : String();

	Dictionary props;
	if (args.has("properties")) {
		props = args["properties"];
	}

	// 先把节点造出来：属性名校验必须有真实对象（get_property_list 是虚函数）。
	LocalVector<Node *> created;
	for (int i = 0; i < int(count); i++) {
		Object *obj = ClassDB::instantiate(type_name);
		Node *node = Object::cast_to<Node>(obj);
		if (node == nullptr) {
			if (obj != nullptr) {
				memdelete(obj);
			}
			for (Node *done : created) {
				memdelete(done);
			}
			Dictionary data;
			data["param"] = "type";
			data["type"] = type_name;
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("\"%s\" 不是 Node 的派生类"), type_name), data);
		}
		created.push_back(node);
	}

	// 属性校验（只校验一次：同一个类，第一份就是代表）。
	// 校验的同时把 JSON 形状的值收敛成引擎类型（docs/06-tool-surface.md §3.3.2），
	// 因为 JSON 里没有 Vector3/Color 这些类型——不收就根本没法设置 position。
	Dictionary coerced_props;
	if (!props.is_empty()) {
		ToolOutcome prop_err;
		bool props_ok = true;
		for (const KeyValue<Variant, Variant> &kv : props) {
			const StringName prop_name = StringName(String(kv.key));
			Variant::Type expected = Variant::NIL;
			if (!_find_property_type(created[0], prop_name, expected)) {
				Dictionary data;
				data["param"] = "properties";
				data["property"] = String(prop_name);
				prop_err = ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						vformat(String::utf8("%s 没有名为 \"%s\" 的属性"), type_name, String(prop_name)), data);
				props_ok = false;
				break;
			}
			// 先按转换表收敛；表外类型返回 false，此时原样保留交给
			// _value_compatible() 判（表外类型刻意不做隐式转换）。
			Variant coerced;
			const Variant value = scene_detail::coerce_to_type(kv.value, expected, coerced) ? coerced : kv.value;
			if (!_value_compatible(expected, value)) {
				prop_err = ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
						_type_error_message(String(prop_name), expected, kv.value.get_type()),
						_type_error_data(String(prop_name), expected, kv.value.get_type()));
				props_ok = false;
				break;
			}
			coerced_props[prop_name] = value;
		}
		if (!props_ok) {
			for (Node *node : created) {
				memdelete(node);
			}
			return prop_err;
		}
	}

	const String action_name = (count > 1)
			? _agent_action(vformat(String::utf8("新建 %d 个 %s"), int(count), type_name))
			: _agent_action(vformat(String::utf8("新建 %s"), type_name));

	const UndoOutcome begun = _begin_write(p_ctx, action_name);
	if (!begun.ok()) {
		for (Node *node : created) {
			memdelete(node);
		}
		return _undo_failure(begun);
	}

	for (Node *node : created) {
		const String desired = requested_name.is_empty() ? String(node->get_class()) : requested_name;
		ToolOutcome reg_err;
		if (!_register_create(p_ctx.undo, parent, node, owner, coerced_props, desired, reg_err)) {
			p_ctx.undo->abort();
			for (Node *n : created) {
				memdelete(n);
			}
			return reg_err;
		}
	}

	const UndoOutcome committed = p_ctx.undo->commit();
	if (!committed.ok()) {
		// commit 失败时 undo/ 已经把事务关掉了（staged 也清空），这里只需要回收
		// 还没挂进树的对象。
		for (Node *node : created) {
			memdelete(node);
		}
		return _undo_failure(committed);
	}

	if (p_ctx.dry_run) {
		// 干跑什么都没执行，节点仍游离，必须自己回收，否则每次 dry_run 泄漏 N 个节点。
		for (Node *node : created) {
			memdelete(node);
		}
		return ToolOutcome::success(committed.data);
	}

	Array out_handles;
	Array out_paths;
	Array warnings;

	for (Node *node : created) {
		const int handle = handles.acquire(node, p_ctx.peer_id);
		// 节点此刻已挂进树，用逻辑路径（/root/...）而不是真实路径（带 @EditorNode@）。
		const String logical_path = scene_detail::scene_path(node);
		if (handle == 0) {
			Dictionary w;
			w["kind"] = "no_handle";
			w["path"] = logical_path;
			w["reason"] = String::utf8("句柄租约已满，这个节点暂时拿不到句柄（节点本身已经创建）");
			warnings.push_back(w);
		} else {
			out_handles.push_back(handle);
		}
		out_paths.push_back(logical_path);

		if (!requested_name.is_empty() && String(node->get_name()) != requested_name) {
			Dictionary w;
			w["kind"] = "renamed";
			w["requested"] = requested_name;
			w["actual"] = String(node->get_name());
			w["path"] = logical_path;
			warnings.push_back(w);
		}
	}

	Dictionary result;
	result["handles"] = out_handles;
	result["paths"] = out_paths;
	result["warnings"] = warnings;
	// task_id 刻意不返回：M4 的任务队列落地前，这里没有异步任务可轮询。
	// 回一个恒 null 的字段会让 agent 以为该去轮询它，然后空转。
	// （specs/tools/scene.toml 头部全局约定第 3 条）

	ToolOutcome ok = ToolOutcome::success(result);
	ok.undo_seq = _write_seq(p_ctx);
	return ok;
}

// ---------------------------------------------------------------------------
// scene.node.delete
// ---------------------------------------------------------------------------

ToolOutcome _tool_scene_node_delete(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	HandleTable &handles = *p_ctx.handles;

	ToolOutcome deny;
	if (!_require_undo(p_ctx, deny)) {
		return deny;
	}

	String scene_error;
	Node *scene_root = _write_scene_root(scene_error);
	if (scene_root == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, scene_error);
	}

	Node *node = nullptr;
	ToolOutcome err;
	if (!_resolve_arg_node(handles, args, "handle", node, err, p_ctx.peer_id)) {
		return err;
	}

	if (node == scene_root) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("不能删除当前编辑场景的根节点。要换场景请用 editor.scene.open"));
	}

	Node *parent = node->get_parent();
	if (parent == nullptr) {
		Dictionary data;
		data["handle"] = int(args["handle"]);
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("要删的节点没有父节点（游离节点），没有可撤销的删除动作"), data);
	}

	const bool include_children = args.has("include_children") ? bool(args["include_children"]) : true;

	LocalVector<Node *> victims;
	_collect_victims(node, include_children, victims);
	const int victim_count = int(victims.size());

	// 用于确认令牌的指纹：删除范围 + 每个节点的路径。场景一变令牌就失效。
	const String fingerprint = _delete_fingerprint(victims);

	if (victim_count > kDeleteConfirmThreshold) {
		const String provided = args.has("confirm") ? String(args["confirm"]) : String();
		if (!_verify_confirm(provided, p_ctx.peer_id, int(args["handle"]), fingerprint)) {
			Dictionary data;
			data["confirm_token"] = _mint_confirm(p_ctx.peer_id, int(args["handle"]), fingerprint);
			data["node_count"] = victim_count;
			data["threshold"] = kDeleteConfirmThreshold;
			data["ttl_ms"] = int64_t(kConfirmTtlMs);
			data["hint"] = String::utf8("把 data.confirm_token 原样填进 confirm 再调用一次；场景在这之间变化会让令牌失效");
			return ToolOutcome::failure(rpc::ErrorCode::ConfirmationRequired,
					vformat(String::utf8("这次删除会影响 %d 个节点（超过阈值 %d），需要确认"), victim_count,
							kDeleteConfirmThreshold),
					data);
		}
	}

	// 摘下树之后就取不到 path 了，先把要返回的信息捕获下来。
	// 逻辑路径（/root/...）同样必须在摘之前算：摘下来之后就不在树里，
	// scene_path() 会退回真实路径，返回值会跟"删除前查到的路径"对不上。
	const String node_path = scene_detail::scene_path(node);
	const String node_type = node->get_class();
	const String node_name = String(node->get_name());
	const int old_index = node->get_index(false);
	Node *old_owner = node->get_owner();

	LocalVector<Node *> kids_keep;
	if (!include_children) {
		const int kid_count = node->get_child_count(false);
		for (int i = 0; i < kid_count; i++) {
			kids_keep.push_back(node->get_child(i, false));
		}
	}

	const String action_name = victim_count > 1
			? _agent_action(vformat(String::utf8("删除 %s（含 %d 个子节点）"), node_name, victim_count - 1))
			: _agent_action(vformat(String::utf8("删除 %s"), node_name));

	const UndoOutcome begun = _begin_write(p_ctx, action_name);
	if (!begun.ok()) {
		return _undo_failure(begun);
	}

	Dictionary label;
	label["path"] = node_path;
	label["type"] = node_type;
	label["nodes"] = victim_count;
	p_ctx.undo->label_next_step("delete_node", label);

	ToolOutcome reg_err;
	bool ok = true;

	Vector<Variant> node_arg;
	node_arg.push_back(node);

	Vector<Variant> owner_arg;
	owner_arg.push_back(old_owner);

	Vector<Variant> index_arg;
	index_arg.push_back(node);
	index_arg.push_back(old_index);

	if (include_children) {
		// do：一条 remove_child 就带走整棵子树（子节点仍然挂在它下面）。
		ok = _reg_call(p_ctx.undo, UndoOp::Do, parent, "remove_child", node_arg, reg_err);
		// undo：先保住对象，再按 add_child → set_owner → move_child 的顺序放回。
		ok = ok && _reg_ref(p_ctx.undo, UndoOp::Undo, node, reg_err);
		ok = ok && _reg_call(p_ctx.undo, UndoOp::Undo, parent, "add_child", node_arg, reg_err);
		ok = ok && _reg_call(p_ctx.undo, UndoOp::Undo, node, "set_owner", owner_arg, reg_err);
		ok = ok && _reg_call(p_ctx.undo, UndoOp::Undo, parent, "move_child", index_arg, reg_err);
	} else {
		// 只删自己：子节点要顶到自己的位置上。整段是可逆的，但顺序不能错——
		// do 侧先把子节点搬到 parent 的原位置，undo 侧反向搬回自己名下。
		ok = _reg_call(p_ctx.undo, UndoOp::Do, parent, "remove_child", node_arg, reg_err);
		ok = ok && _reg_ref(p_ctx.undo, UndoOp::Undo, node, reg_err);

		for (int i = 0; i < int(kids_keep.size()) && ok; i++) {
			Vector<Variant> kid_arg;
			kid_arg.push_back(kids_keep[i]);
			Vector<Variant> kid_index_arg;
			kid_index_arg.push_back(kids_keep[i]);
			kid_index_arg.push_back(old_index + i);
			ok = _reg_call(p_ctx.undo, UndoOp::Do, parent, "add_child", kid_arg, reg_err);
			ok = ok && _reg_call(p_ctx.undo, UndoOp::Do, parent, "move_child", kid_index_arg, reg_err);
		}

		for (int i = 0; i < int(kids_keep.size()) && ok; i++) {
			Vector<Variant> kid_arg;
			kid_arg.push_back(kids_keep[i]);
			Vector<Variant> kid_index_arg;
			kid_index_arg.push_back(kids_keep[i]);
			kid_index_arg.push_back(i);
			ok = _reg_call(p_ctx.undo, UndoOp::Undo, node, "add_child", kid_arg, reg_err);
			ok = ok && _reg_call(p_ctx.undo, UndoOp::Undo, node, "move_child", kid_index_arg, reg_err);
		}

		ok = ok && _reg_call(p_ctx.undo, UndoOp::Undo, parent, "add_child", node_arg, reg_err);
		ok = ok && _reg_call(p_ctx.undo, UndoOp::Undo, node, "set_owner", owner_arg, reg_err);
		ok = ok && _reg_call(p_ctx.undo, UndoOp::Undo, parent, "move_child", index_arg, reg_err);
	}

	if (!ok) {
		p_ctx.undo->abort();
		return reg_err;
	}

	const UndoOutcome committed = p_ctx.undo->commit();
	if (!committed.ok()) {
		return _undo_failure(committed);
	}

	if (p_ctx.dry_run) {
		return ToolOutcome::success(committed.data);
	}

	// 一个能被直接喂回工具的节点描述。handle 用调用方传进来的那个（它就是
	// 这次删除的根），path 用摘树前算好的逻辑路径。
	Dictionary removed_root;
	removed_root["handle"] = int(args["handle"]);
	removed_root["path"] = node_path;
	removed_root["type"] = node_type;

	Array removed_nodes;
	removed_nodes.push_back(removed_root);

	Dictionary result;
	// 契约（specs/tools/scene.toml 的 scene.node.delete returns）：
	//   removed             = 真正从树里摘掉的节点总数（含子树）
	//   removed_nodes       = 被删的根节点（本次调用只有一个根）
	//   removed_subtree_nodes = 其中属于子树的后代数量
	// 三者满足 removed == len(removed_nodes) + removed_subtree_nodes。
	// 早期实现把 removed 填成了节点对象、把 removed_subtree_nodes 填成了总数，
	// 与 spec 的 int 定义冲突，client 拿它做算术会当场崩。
	result["removed"] = victim_count;
	result["removed_nodes"] = removed_nodes;
	result["removed_subtree_nodes"] = victim_count - 1;

	ToolOutcome out = ToolOutcome::success(result);
	out.undo_seq = _write_seq(p_ctx);
	return out;
}

// ---------------------------------------------------------------------------
// scene.node.set
// ---------------------------------------------------------------------------

ToolOutcome _tool_scene_node_set(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	HandleTable &handles = *p_ctx.handles;

	ToolOutcome deny;
	if (!_require_undo(p_ctx, deny)) {
		return deny;
	}

	String scene_error;
	if (_write_scene_root(scene_error) == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, scene_error);
	}

	Node *node = nullptr;
	ToolOutcome err;
	if (!_resolve_arg_node(handles, args, "handle", node, err, p_ctx.peer_id)) {
		return err;
	}

	const Dictionary props = args["properties"];
	if (props.is_empty()) {
		Dictionary data;
		data["param"] = "properties";
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("properties 不能为空。没有要改的属性时不要调用这个工具"), data);
	}

	// 逐项校验 + 取出旧值，同时丢掉"值没变"的项——把 no-op 登记进撤销栈只会
	// 让用户按 Ctrl+Z 时撤到一个看起来没变化的步骤。
	struct PendingSet {
		StringName property;
		Variant value;
		Variant old_value;
	};
	LocalVector<PendingSet> pending;

	for (const KeyValue<Variant, Variant> &kv : props) {
		const StringName prop_name = StringName(String(kv.key));
		Variant::Type expected = Variant::NIL;
		if (!_find_property_type(node, prop_name, expected)) {
			Dictionary data;
			data["param"] = "properties";
			data["property"] = String(prop_name);
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("%s 没有名为 \"%s\" 的属性"), node->get_class(), String(prop_name)), data);
		}
		// JSON 形状 → 引擎类型（docs/06-tool-surface.md §3.3.2）。
		// 表外类型返回 false，此时保留原值交给 _value_compatible() 报错。
		Variant coerced;
		const Variant value = scene_detail::coerce_to_type(kv.value, expected, coerced) ? coerced : kv.value;
		if (!_value_compatible(expected, value)) {
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					_type_error_message(String(prop_name), expected, kv.value.get_type()),
					_type_error_data(String(prop_name), expected, kv.value.get_type()));
		}

		const Variant old_value = node->get(prop_name);
		// 必须用**转换后**的值比较：JSON 传 {"x":3,"y":0,"z":0} 时 kv.value 是
		// Dictionary，永远不等于已有的 Vector3(3,0,0)，no-op 会被误当成变化登记进
		// 撤销栈（用户按 Ctrl+Z 会看到一个没有任何变化的步骤）。
		if (old_value.hash_compare(value)) {
			continue;
		}

		PendingSet ps;
		ps.property = prop_name;
		ps.value = value;
		ps.old_value = old_value;
		pending.push_back(ps);
	}

	if (pending.is_empty()) {
		// 全部是 no-op：不碰撤销栈，如实回答"没有变化"。
		Dictionary result;
		result["changed"] = Array();
		result["old_values"] = Dictionary();
		return ToolOutcome::success(result);
	}

	const UndoOutcome begun = _begin_write(p_ctx,
			_agent_action(vformat(String::utf8("修改 %s 属性"), String(node->get_name()))));
	if (!begun.ok()) {
		return _undo_failure(begun);
	}

	Dictionary label;
	label["path"] = scene_detail::scene_path(node);
	label["properties"] = int(pending.size());
	p_ctx.undo->label_next_step("set_properties", label);

	ToolOutcome reg_err;
	bool ok = true;
	for (const PendingSet &ps : pending) {
		ok = _reg_prop(p_ctx.undo, UndoOp::Do, node, ps.property, ps.value, reg_err);
		ok = ok && _reg_prop(p_ctx.undo, UndoOp::Undo, node, ps.property, ps.old_value, reg_err);
		if (!ok) {
			break;
		}
	}

	if (!ok) {
		p_ctx.undo->abort();
		return reg_err;
	}

	const UndoOutcome committed = p_ctx.undo->commit();
	if (!committed.ok()) {
		return _undo_failure(committed);
	}

	if (p_ctx.dry_run) {
		return ToolOutcome::success(committed.data);
	}

	Array changed;
	Dictionary old_values;
	for (const PendingSet &ps : pending) {
		changed.push_back(String(ps.property));
		old_values[String(ps.property)] = _jsonable(ps.old_value, false, 0);
	}

	Dictionary result;
	result["changed"] = changed;
	result["old_values"] = old_values;

	ToolOutcome out = ToolOutcome::success(result);
	out.undo_seq = _write_seq(p_ctx);
	return out;
}

// ---------------------------------------------------------------------------
// scene.node.reparent
// ---------------------------------------------------------------------------

ToolOutcome _tool_scene_node_reparent(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	HandleTable &handles = *p_ctx.handles;

	ToolOutcome deny;
	if (!_require_undo(p_ctx, deny)) {
		return deny;
	}

	String scene_error;
	Node *scene_root = _write_scene_root(scene_error);
	if (scene_root == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, scene_error);
	}

	Node *node = nullptr;
	ToolOutcome err;
	if (!_resolve_arg_node(handles, args, "handle", node, err, p_ctx.peer_id)) {
		return err;
	}
	Node *new_parent = nullptr;
	if (!_resolve_arg_node(handles, args, "new_parent", new_parent, err, p_ctx.peer_id)) {
		return err;
	}

	if (node == scene_root) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("不能移动当前编辑场景的根节点"));
	}
	if (new_parent == node) {
		Dictionary data;
		data["param"] = "new_parent";
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("new_parent 不能是节点自己"), data);
	}
	if (node->is_ancestor_of(new_parent)) {
		Dictionary data;
		data["param"] = "new_parent";
		data["path"] = scene_detail::scene_path(new_parent);
		return ToolOutcome::failure(rpc::ErrorCode::Conflict,
				String::utf8("不能把节点移进它自己的子树里（会形成环）"), data);
	}
	if (!new_parent->is_inside_tree()) {
		Dictionary data;
		data["param"] = "new_parent";
		data["path"] = scene_detail::scene_path(new_parent);
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("新的父节点不在场景树里"), data);
	}

	Node *old_parent = node->get_parent();
	if (old_parent == nullptr) {
		Dictionary data;
		data["handle"] = int(args["handle"]);
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("要移动的节点没有父节点（游离节点），没有可撤销的移动动作"), data);
	}

	const bool keep_global = args.has("keep_global_transform") ? bool(args["keep_global_transform"]) : true;
	int64_t index = -1;
	if (args.has("index")) {
		index = args["index"];
	}

	const String old_parent_path = scene_detail::scene_path(old_parent);
	const int old_index = node->get_index(false);

	const UndoOutcome begun = _begin_write(p_ctx,
			_agent_action(vformat(String::utf8("移动 %s"), String(node->get_name()))));
	if (!begun.ok()) {
		return _undo_failure(begun);
	}

	Dictionary label;
	label["path"] = scene_detail::scene_path(node);
	label["to"] = scene_detail::scene_path(new_parent);
	p_ctx.undo->label_next_step("reparent", label);

	ToolOutcome reg_err;
	bool ok = true;

	Vector<Variant> reparent_new;
	reparent_new.push_back(new_parent);
	reparent_new.push_back(keep_global);

	Vector<Variant> reparent_old;
	reparent_old.push_back(old_parent);
	reparent_old.push_back(keep_global);

	// do：换父（Node::reparent 自己会处理 keep_global_transform 与 owner 归属），
	//     再按 index 摆位。
	ok = _reg_call(p_ctx.undo, UndoOp::Do, node, "reparent", reparent_new, reg_err);
	if (ok && index >= 0) {
		Vector<Variant> idx_arg;
		idx_arg.push_back(node);
		idx_arg.push_back(index);
		ok = _reg_call(p_ctx.undo, UndoOp::Do, new_parent, "move_child", idx_arg, reg_err);
	}

	// undo：换回原父，再恢复原位置（顺序不能反：move_child 要求节点已在目标父下）。
	ok = ok && _reg_call(p_ctx.undo, UndoOp::Undo, node, "reparent", reparent_old, reg_err);
	if (ok) {
		Vector<Variant> idx_arg;
		idx_arg.push_back(node);
		idx_arg.push_back(old_index);
		ok = _reg_call(p_ctx.undo, UndoOp::Undo, old_parent, "move_child", idx_arg, reg_err);
	}

	if (!ok) {
		p_ctx.undo->abort();
		return reg_err;
	}

	const UndoOutcome committed = p_ctx.undo->commit();
	if (!committed.ok()) {
		return _undo_failure(committed);
	}

	if (p_ctx.dry_run) {
		return ToolOutcome::success(committed.data);
	}

	Dictionary result;
	result["old_parent_path"] = old_parent_path;
	result["old_index"] = old_index;

	ToolOutcome out = ToolOutcome::success(result);
	out.undo_seq = _write_seq(p_ctx);
	return out;
}

// ---------------------------------------------------------------------------
// scene.signal.connect
// ---------------------------------------------------------------------------

ToolOutcome _tool_scene_signal_connect(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;
	HandleTable &handles = *p_ctx.handles;

	ToolOutcome deny;
	if (!_require_undo(p_ctx, deny)) {
		return deny;
	}

	String scene_error;
	if (_write_scene_root(scene_error) == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, scene_error);
	}

	Node *node = nullptr;
	ToolOutcome err;
	if (!_resolve_arg_node(handles, args, "handle", node, err, p_ctx.peer_id)) {
		return err;
	}
	Node *target = nullptr;
	if (!_resolve_arg_node(handles, args, "target", target, err, p_ctx.peer_id)) {
		return err;
	}

	const StringName signal_name = StringName(String(args["signal"]));
	const StringName method_name = StringName(String(args["method"]));

	if (signal_name == StringName()) {
		Dictionary data;
		data["param"] = "signal";
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("signal 不能为空"), data);
	}
	if (!node->has_signal(signal_name)) {
		Dictionary data;
		data["param"] = "signal";
		data["signal"] = String(signal_name);
		data["type"] = node->get_class();
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("%s 没有名为 \"%s\" 的信号"), node->get_class(), String(signal_name)), data);
	}
	if (method_name == StringName()) {
		Dictionary data;
		data["param"] = "method";
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams, String::utf8("method 不能为空"), data);
	}
	if (!target->has_method(method_name)) {
		Dictionary data;
		data["param"] = "method";
		data["method"] = String(method_name);
		data["target"] = scene_detail::scene_path(target);
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("%s 没有名为 \"%s\" 的方法"), target->get_class(), String(method_name)), data);
	}

	int64_t flags = 0;
	if (args.has("flags")) {
		flags = args["flags"];
	}
	if (flags < 0 || flags > 15) {
		Dictionary data;
		data["param"] = "flags";
		data["got"] = flags;
		Array allowed;
		allowed.push_back(1);
		allowed.push_back(2);
		allowed.push_back(4);
		allowed.push_back(8);
		data["values"] = allowed;
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("flags 必须是 0..15 的整数（1=DEFERRED, 2=PERSIST, 4=ONE_SHOT, 8=REFERENCE_COUNTED）"), data);
	}

	// 参数个数对不上时引擎会 ERR_FAIL 并拒绝连接，提前报清楚是哪一边不匹配。
	{
		List<MethodInfo> signals;
		node->get_signal_list(&signals);
		int signal_args = -1;
		for (const MethodInfo &mi : signals) {
			if (mi.name == signal_name) {
				signal_args = int(mi.arguments.size());
				break;
			}
		}
		if (signal_args >= 0) {
			List<MethodInfo> methods;
			target->get_method_list(&methods);
			int method_args = -1;
			int method_defaults = 0;
			for (const MethodInfo &mi : methods) {
				if (mi.name == method_name) {
					method_args = int(mi.arguments.size());
					method_defaults = int(mi.default_arguments.size());
					break;
				}
			}
			// 带默认参数的方法，Callable 的实参个数可以少于声明个数，所以不能要求
			// 严格相等：只要 signal 的参数个数落在 [声明数-默认值数, 声明数] 之间即可。
			// 严格相等会把 "func _on_pressed(x := 1)" 这种合法连接误拒。
			if (method_args >= 0) {
				const int min_args = method_args - method_defaults;
				if (signal_args < min_args || signal_args > method_args) {
					Dictionary data;
					data["param"] = "method";
					data["signal_args"] = signal_args;
					data["method_args"] = method_args;
					data["method_default_args"] = method_defaults;
					return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
							vformat(String::utf8("信号 \"%s\" 带 %d 个参数，而方法 \"%s\" 接收 %d..%d 个"),
									String(signal_name), signal_args, String(method_name), min_args, method_args),
							data);
				}
			}
		}
	}

	const Callable callable(target, method_name);

	// 已经连上了就直接报 conflict，别让引擎在 commit 阶段把它变成 internal_error。
	//
	// 为什么必须提前判：connect 是幂等的"已经是连接状态"，Godot 会在
	// ERR_FAIL_COND_MSG 里打一条 ERROR 并拒绝这次调用，于是事务提交失败、
	// 工具回一个 internal_error —— 对 agent 来说这看起来像我们的 bug，
	// 实际上是一个可判定的业务冲突（它重复调用了同一个连接）。
	// spec 把这种情形定为 conflict(-32014)，并给 reason 让它能自己决定要不要跳过。
	if (node->is_connected(signal_name, callable)) {
		Dictionary data;
		data["reason"] = "already_connected";
		data["signal"] = String(signal_name);
		data["target"] = scene_detail::scene_path(target);
		data["method"] = String(method_name);
		data["hint"] = String::utf8("这个连接已经存在，不用再连一次；要重建就先 disconnect（当前没有对应的工具，可删除节点或重开场景）");
		return ToolOutcome::failure(rpc::ErrorCode::Conflict,
				vformat(String::utf8("信号 \"%s\" 已经连接到 %s.%s"), String(signal_name),
						scene_detail::scene_path(target), String(method_name)),
				data);
	}

	const UndoOutcome begun = _begin_write(p_ctx,
			_agent_action(vformat(String::utf8("连接信号 %s"), String(signal_name))));
	if (!begun.ok()) {
		return _undo_failure(begun);
	}

	Dictionary label;
	label["path"] = scene_detail::scene_path(node);
	label["signal"] = String(signal_name);
	label["method"] = String(method_name);
	p_ctx.undo->label_next_step("connect_signal", label);

	Vector<Variant> connect_args;
	connect_args.push_back(signal_name);
	connect_args.push_back(callable);
	connect_args.push_back(int(flags));

	Vector<Variant> disconnect_args;
	disconnect_args.push_back(signal_name);
	disconnect_args.push_back(callable);

	ToolOutcome reg_err;
	bool ok = _reg_call(p_ctx.undo, UndoOp::Do, node, "connect", connect_args, reg_err);
	ok = ok && _reg_call(p_ctx.undo, UndoOp::Undo, node, "disconnect", disconnect_args, reg_err);

	if (!ok) {
		p_ctx.undo->abort();
		return reg_err;
	}

	const UndoOutcome committed = p_ctx.undo->commit();
	if (!committed.ok()) {
		return _undo_failure(committed);
	}

	if (p_ctx.dry_run) {
		return ToolOutcome::success(committed.data);
	}

	Dictionary connection;
	connection["signal"] = String(signal_name);
	connection["target"] = scene_detail::scene_path(target);
	connection["method"] = String(method_name);
	connection["flags"] = int(flags);

	Dictionary result;
	result["connection"] = connection;

	ToolOutcome out = ToolOutcome::success(result);
	out.undo_seq = _write_seq(p_ctx);
	return out;
}

// ---------------------------------------------------------------------------
// 声明表
//
// 每个参数的 name/type/required/default/min/max 都必须与
// specs/tools/scene.toml 完全一致。改一边不改另一边，tools.schema 就会开始骗 agent。
// ---------------------------------------------------------------------------

const ParamSpec kNodeCreateParams[] = {
	{ "parent", "handle", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"父节点句柄。省略则挂到当前编辑场景根" },
	{ "type", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"要创建的类名，如 Node3D、Sprite2D。必须是 Node 的派生类" },
	{ "name", "string", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"节点名。省略用类名；重名时自动加序号（见 returns.warnings）" },
	{ "properties", "object", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"创建后立即设置的属性，如 {position: [0,2,0]}" },
	{ "owner", "handle", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"设置 owner（影响场景保存）。省略 = 编辑场景根" },
	{ "count", "int", false, dv_int(1), 1, 10000, false, nullptr,
			"批量创建同名节点数。>100 需要异步任务（当前里程碑不支持，回 unsupported）" },
};

const ParamSpec kNodeDeleteParams[] = {
	{ "handle", "handle", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"要删的节点" },
	{ "include_children", "bool", false, dv_bool(true), INT64_MIN, INT64_MAX, false, nullptr,
			"false = 只删自己并把子节点上移到自己的位置" },
	{ "confirm", "string", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"删超过 10 个节点时，把上次 error.data.confirm_token 填这里" },
};

const ParamSpec kNodeSetParams[] = {
	{ "handle", "handle", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"目标节点" },
	{ "properties", "object", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"属性名 → 新值。值类型必须匹配引擎类型（用 scene.node.get 看当前值推断）" },
};

const ParamSpec kNodeReparentParams[] = {
	{ "handle", "handle", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"要移动的节点" },
	{ "new_parent", "handle", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"新父节点" },
	{ "index", "int", false, dv_int(-1), -1, 1000000, false, nullptr,
			"在新父下的位置。-1 = 末尾" },
	{ "keep_global_transform", "bool", false, dv_bool(true), INT64_MIN, INT64_MAX, false, nullptr,
			"true = 世界坐标不变（视觉上不动）" },
};

const ParamSpec kSignalConnectParams[] = {
	{ "handle", "handle", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"发出信号的节点" },
	{ "signal", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"信号名，如 pressed、body_entered" },
	{ "target", "handle", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"接收方法所在的对象" },
	{ "method", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"目标方法名。必须已存在且参数个数与信号一致" },
	{ "flags", "int", false, dv_int(0), 0, 15, false, nullptr,
			"ConnectFlags：1=DEFERRED, 2=PERSIST, 4=ONE_SHOT, 8=REFERENCE_COUNTED" },
};

} // namespace

namespace scene_detail {

// 写表：5 个写工具。全部 undo=true、dry_run=true：
// dispatcher 在撤销不可用时会按 ToolDef::undo 把它们从 tools.list 里摘掉。
const ToolDef kSceneWriteTools[] = {
	{ "scene.node.create", "scene", "scene.write",
			"创建节点并挂到父节点下。整个调用是一个 UndoRedo action，Ctrl+Z 一次全撤",
			"T1", true, true, false, kNodeCreateParams, 6, &_tool_scene_node_create },
	{ "scene.node.delete", "scene", "scene.write",
			"删除节点（含子树）。可撤销：Ctrl+Z 恢复节点、owner 与 index。超过 10 个节点需要确认",
			"T1", true, true, false, kNodeDeleteParams, 3, &_tool_scene_node_delete },
	{ "scene.node.set", "scene", "scene.write",
			"设置节点属性。只写传入的属性；每项都会生成对应的 undo",
			"T1", true, true, false, kNodeSetParams, 2, &_tool_scene_node_set },
	{ "scene.node.reparent", "scene", "scene.write",
			"换父节点。同时处理变换保持（keep_global_transform）与 index 恢复",
			"T1", true, true, false, kNodeReparentParams, 4, &_tool_scene_node_reparent },
	{ "scene.signal.connect", "scene", "scene.write",
			"连接信号到目标方法。比手写 connect 语句更安全（校验目标存在）",
			"T2", true, true, false, kSignalConnectParams, 5, &_tool_scene_signal_connect },
};
const int kSceneWriteToolCount = 5;

} // namespace scene_detail

} // namespace agenthost