#include "tools/builtin/register_builtin_tools.h"

#include "core/object/object.h"
#include "core/string/ustring.h"
#include "core/templates/hash_map.h"
#include "core/templates/local_vector.h"
#include "core/templates/vector.h"
#include "core/variant/array.h"
#include "core/variant/callable.h"
#include "core/variant/dictionary.h"

#include "dispatch/tool_registry.h"
#include "handle/handle_table.h"
#include "protocol/errors.h"
#include "undo/undo_seam.h"
#include "tools/builtin/scene/scene_internal.h"

#include "scene/main/node.h"
#include "scene/main/scene_tree.h"
#include "scene/main/window.h"

namespace agenthost {

namespace {

// 写事务骨架与 scene_write.cpp 保持同一顺序：校验全在 begin() 之前，do/undo
// 成对登记，任何一步失败立刻 abort()。这里只复制了少量薄封装（tilemap_tools.cpp
// 也自己保留了一份 _agent_action），没有复制任何业务判断。
constexpr const char *kAgentActionPrefix = "[agent] ";

String _agent_action(const String &p_what) {
	return String(kAgentActionPrefix) + p_what;
}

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
		data["detail"] = p_out.detail;
	}
	return ToolOutcome::failure(_undo_error_code(p_out), p_out.detail, data);
}

bool _require_undo(ToolContext &p_ctx, ToolOutcome &r_out) {
	if (p_ctx.undo == nullptr || !p_ctx.undo->is_available()) {
		r_out = ToolOutcome::failure(rpc::ErrorCode::CapabilityDenied,
				String::utf8("这个进程没有可用的撤销栈（模板构建或编辑器未初始化），写操作一律不可用"));
		return false;
	}
	if (p_ctx.undo->has_open_transaction()) {
		r_out = ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("上一个写操作的事务还没结束（commit 或 abort），请稍后重试"));
		return false;
	}
	return true;
}

UndoOutcome _begin_write(ToolContext &p_ctx, const String &p_action_name) {
	return p_ctx.dry_run ? p_ctx.undo->begin_dry_run(p_action_name) : p_ctx.undo->begin(p_action_name);
}

int64_t _write_seq(ToolContext &p_ctx) {
	if (p_ctx.dry_run || p_ctx.undo == nullptr) {
		return 0;
	}
	const Variant commits = p_ctx.undo->get_stats().get("commit", 0);
	return int64_t(commits);
}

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

bool _resolve_arg_node(HandleTable &r_handles, const Dictionary &p_args, const char *p_param,
		Node *&r_node, ToolOutcome &r_out, int p_peer_id = -1) {
	const int handle = p_args[p_param];
	String reason;
	const scene_detail::ResolveResult rr =
			scene_detail::_resolve_node(r_handles, handle, r_node, reason, p_peer_id);

	Dictionary data;
	data["param"] = String(p_param);
	data["handle"] = handle;

	if (rr == scene_detail::ResolveResult::STALE) {
		r_out = ToolOutcome::failure(rpc::ErrorCode::StaleHandle, reason, data);
		return false;
	}
	if (rr == scene_detail::ResolveResult::UNKNOWN) {
		r_out = ToolOutcome::failure(rpc::ErrorCode::NotFound, reason, data);
		return false;
	}
	return true;
}

bool _reg_call(UndoService *p_undo, UndoOp p_side, Object *p_object, const char *p_method,
		const Vector<Variant> &p_args, ToolOutcome &r_out) {
	const UndoOutcome out = p_undo->add_call(p_side, p_object, StringName(p_method), p_args);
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

bool _in_scene(Node *p_root, Node *p_node) {
	return p_node == p_root || p_root->is_ancestor_of(p_node);
}

int _count_nodes(Node *p_node) {
	int count = 1;
	for (int i = 0; i < p_node->get_child_count(false); i++) {
		count += _count_nodes(p_node->get_child(i, false));
	}
	return count;
}

// ---------------------------------------------------------------------------
// scene.node.rename
// ---------------------------------------------------------------------------

ToolOutcome _tool_scene_node_rename(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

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
	if (!_resolve_arg_node(*p_ctx.handles, args, "handle", node, err, p_ctx.peer_id)) {
		return err;
	}

	const String requested = String(args["name"]);
	if (requested.is_empty()) {
		Dictionary data;
		data["param"] = "name";
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("name 不能为空"), data);
	}
	const String validated = requested.validate_node_name();
	if (validated != requested) {
		Dictionary data;
		data["param"] = "name";
		data["name"] = requested;
		data["sanitized"] = validated;
		data["fix"] = String::utf8("节点名不能含 . : @ / \" % 这些字符；按 data.sanitized 重发，或换一个名字");
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				vformat(String::utf8("name \"%s\" 含节点名不允许的字符"), requested), data);
	}

	const String old_name = String(node->get_name());
	if (old_name == requested) {
		Dictionary result;
		result["handle"] = int(args["handle"]);
		result["old_name"] = old_name;
		result["name"] = old_name;
		result["renamed"] = false;
		return ToolOutcome::success(result);
	}

	const UndoOutcome begun = _begin_write(p_ctx,
			_agent_action(vformat(String::utf8("重命名 %s"), old_name)));
	if (!begun.ok()) {
		return _undo_failure(begun);
	}

	Dictionary label;
	label["old_name"] = old_name;
	label["name"] = requested;
	p_ctx.undo->label_next_step("rename_node", label);

	Vector<Variant> do_arg;
	do_arg.push_back(requested);
	Vector<Variant> undo_arg;
	undo_arg.push_back(old_name);

	ToolOutcome reg_err;
	bool ok = _reg_call(p_ctx.undo, UndoOp::Do, node, "set_name", do_arg, reg_err);
	ok = ok && _reg_call(p_ctx.undo, UndoOp::Undo, node, "set_name", undo_arg, reg_err);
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

	const String actual = String(node->get_name());
	Dictionary result;
	result["handle"] = int(args["handle"]);
	result["old_name"] = old_name;
	result["name"] = actual;
	result["renamed"] = actual != old_name;
	if (actual != requested) {
		Dictionary warning;
		warning["kind"] = "renamed";
		warning["requested"] = requested;
		warning["actual"] = actual;
		Array warnings;
		warnings.push_back(warning);
		result["warnings"] = warnings;
	}

	ToolOutcome out = ToolOutcome::success(result);
	out.undo_seq = _write_seq(p_ctx);
	return out;
}

// ---------------------------------------------------------------------------
// scene.node.duplicate
// ---------------------------------------------------------------------------

ToolOutcome _tool_scene_node_duplicate(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	ToolOutcome deny;
	if (!_require_undo(p_ctx, deny)) {
		return deny;
	}

	String scene_error;
	Node *scene_root = _write_scene_root(scene_error);
	if (scene_root == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, scene_error);
	}

	Node *source = nullptr;
	ToolOutcome err;
	if (!_resolve_arg_node(*p_ctx.handles, args, "handle", source, err, p_ctx.peer_id)) {
		return err;
	}
	if (source == scene_root) {
		Dictionary data;
		data["handle"] = int(args["handle"]);
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("不支持复制编辑场景根：它没有父节点，无法作为兄弟节点挂回去"), data);
	}
	if (!_in_scene(scene_root, source)) {
		Dictionary data;
		data["handle"] = int(args["handle"]);
		data["path"] = scene_detail::scene_path(source);
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("要复制的节点不在当前编辑场景里"), data);
	}

	Node *parent = source->get_parent();
	if (parent == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("源节点没有父节点，无法确定复制到哪里"));
	}
	if (args.has("parent")) {
		if (!_resolve_arg_node(*p_ctx.handles, args, "parent", parent, err, p_ctx.peer_id)) {
			return err;
		}
	}
	if (!_in_scene(scene_root, parent)) {
		Dictionary data;
		data["param"] = "parent";
		data["path"] = scene_detail::scene_path(parent);
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("目标父节点不在当前编辑场景里"), data);
	}

	const String requested_name = args.has("name") ? String(args["name"]) : String();
	if (!requested_name.is_empty()) {
		const String validated = requested_name.validate_node_name();
		if (validated != requested_name) {
			Dictionary data;
			data["param"] = "name";
			data["name"] = requested_name;
			data["sanitized"] = validated;
			data["fix"] = String::utf8("节点名不能含 . : @ / \" % 这些字符；按 data.sanitized 重发，或换一个名字");
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("name \"%s\" 含节点名不允许的字符"), requested_name), data);
		}
	}

	// duplicate_from_editor 会保留信号、组、脚本，并按实例化路径复制嵌套场景；
	// 它不负责 owner，owner 必须等节点进树后逐个补（编辑器自己也是这么做的）。
	HashMap<const Node *, Node *> duplimap;
	Node *dup = source->duplicate_from_editor(duplimap);
	if (dup == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::InternalError,
				String::utf8("duplicate_from_editor 返回空：源节点可能引用了无法加载的实例场景"));
	}
	if (!requested_name.is_empty()) {
		dup->set_name(requested_name);
	}

	// 先把 owner 算好，避免 begin() 之后再发现目标 owner 不在树上。
	// 规则：源 owner 在复制子树里就映射到复制出来的那个节点，否则挂到场景根。
	struct OwnerEntry {
		Node *node = nullptr;
		Node *owner = nullptr;
	};
	LocalVector<OwnerEntry> owners;
	for (const KeyValue<const Node *, Node *> &kv : duplimap) {
		Node *src = const_cast<Node *>(kv.key);
		Node *dst = kv.value;
		Node *src_owner = src->get_owner();
		Node *target_owner = nullptr;
		if (src_owner != nullptr && duplimap.has(src_owner)) {
			target_owner = duplimap[src_owner];
		} else {
			target_owner = scene_root;
		}
		OwnerEntry entry;
		entry.node = dst;
		entry.owner = target_owner;
		owners.push_back(entry);
	}

	const UndoOutcome begun = _begin_write(p_ctx,
			_agent_action(vformat(String::utf8("复制 %s"), String(source->get_name()))));
	if (!begun.ok()) {
		memdelete(dup);
		return _undo_failure(begun);
	}

	Dictionary label;
	label["type"] = source->get_class();
	label["source"] = scene_detail::scene_path(source);
	label["parent"] = scene_detail::scene_path(parent);
	p_ctx.undo->label_next_step("duplicate_node", label);

	Vector<Variant> add_arg;
	add_arg.push_back(dup);
	add_arg.push_back(true);
	Vector<Variant> remove_arg;
	remove_arg.push_back(dup);

	ToolOutcome reg_err;
	bool ok = _reg_ref(p_ctx.undo, UndoOp::Do, dup, reg_err);
	ok = ok && _reg_call(p_ctx.undo, UndoOp::Do, parent, "add_child", add_arg, reg_err);

	if (ok && !requested_name.is_empty()) {
		Vector<Variant> name_arg;
		name_arg.push_back(requested_name);
		ok = _reg_call(p_ctx.undo, UndoOp::Do, dup, "set_name", name_arg, reg_err);
	}
	for (const OwnerEntry &entry : owners) {
		if (!ok) {
			break;
		}
		Vector<Variant> owner_arg;
		owner_arg.push_back(entry.owner);
		ok = _reg_call(p_ctx.undo, UndoOp::Do, entry.node, "set_owner", owner_arg, reg_err);
	}
	ok = ok && _reg_call(p_ctx.undo, UndoOp::Undo, parent, "remove_child", remove_arg, reg_err);

	if (!ok) {
		p_ctx.undo->abort();
		memdelete(dup);
		return reg_err;
	}

	const UndoOutcome committed = p_ctx.undo->commit();
	if (!committed.ok()) {
		memdelete(dup);
		return _undo_failure(committed);
	}

	if (p_ctx.dry_run) {
		memdelete(dup);
		return ToolOutcome::success(committed.data);
	}

	Array warnings;
	const int handle = p_ctx.handles->acquire(dup, p_ctx.peer_id);
	if (handle == 0) {
		Dictionary warning;
		warning["kind"] = "no_handle";
		warning["path"] = scene_detail::scene_path(dup);
		warning["reason"] = String::utf8("句柄租约已满，复制出的节点暂时拿不到句柄");
		warnings.push_back(warning);
	}

	const String actual_name = String(dup->get_name());
	if (!requested_name.is_empty() && actual_name != requested_name) {
		Dictionary warning;
		warning["kind"] = "renamed";
		warning["requested"] = requested_name;
		warning["actual"] = actual_name;
		warning["path"] = scene_detail::scene_path(dup);
		warnings.push_back(warning);
	}

	Dictionary result;
	result["handle"] = handle;
	result["path"] = scene_detail::scene_path(dup);
	result["name"] = actual_name;
	result["node_count"] = _count_nodes(dup);
	result["warnings"] = warnings;

	ToolOutcome out = ToolOutcome::success(result);
	out.undo_seq = _write_seq(p_ctx);
	return out;
}

// ---------------------------------------------------------------------------
// scene.signal.disconnect
// ---------------------------------------------------------------------------

ToolOutcome _tool_scene_signal_disconnect(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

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
	if (!_resolve_arg_node(*p_ctx.handles, args, "handle", node, err, p_ctx.peer_id)) {
		return err;
	}
	Node *target = nullptr;
	if (!_resolve_arg_node(*p_ctx.handles, args, "target", target, err, p_ctx.peer_id)) {
		return err;
	}

	const StringName signal_name = StringName(String(args["signal"]));
	const StringName method_name = StringName(String(args["method"]));
	if (signal_name == StringName()) {
		Dictionary data;
		data["param"] = "signal";
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("signal 不能为空"), data);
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
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("method 不能为空"), data);
	}
	if (!target->has_method(method_name)) {
		Dictionary data;
		data["param"] = "method";
		data["method"] = String(method_name);
		data["target"] = scene_detail::scene_path(target);
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("%s 没有名为 \"%s\" 的方法"), target->get_class(), String(method_name)), data);
	}

	const Callable callable(target, method_name);
	if (!node->is_connected(signal_name, callable)) {
		Dictionary data;
		data["reason"] = "not_connected";
		data["signal"] = String(signal_name);
		data["target"] = scene_detail::scene_path(target);
		data["method"] = String(method_name);
		data["hint"] = String::utf8("这个连接不存在；先用 scene.signal.connect 建，或核对 target/method");
		return ToolOutcome::failure(rpc::ErrorCode::Conflict,
				vformat(String::utf8("信号 \"%s\" 没有连接到 %s.%s"), String(signal_name),
						scene_detail::scene_path(target), String(method_name)),
				data);
	}

	// 断开的 undo 侧必须原样重连，所以 flags 不能由调用方猜：从引擎当前的连接表里读。
	// is_connected 已经为真，这里的 0 是合法的 flags（不是"没找到"）。
	const int flags = int(node->get_signal_connection_flags(signal_name, callable));

	const UndoOutcome begun = _begin_write(p_ctx,
			_agent_action(vformat(String::utf8("断开信号 %s"), String(signal_name))));
	if (!begun.ok()) {
		return _undo_failure(begun);
	}

	Dictionary label;
	label["path"] = scene_detail::scene_path(node);
	label["signal"] = String(signal_name);
	label["method"] = String(method_name);
	p_ctx.undo->label_next_step("disconnect_signal", label);

	Vector<Variant> disconnect_args;
	disconnect_args.push_back(signal_name);
	disconnect_args.push_back(callable);
	Vector<Variant> connect_args;
	connect_args.push_back(signal_name);
	connect_args.push_back(callable);
	connect_args.push_back(flags);

	ToolOutcome reg_err;
	bool ok = _reg_call(p_ctx.undo, UndoOp::Do, node, "disconnect", disconnect_args, reg_err);
	ok = ok && _reg_call(p_ctx.undo, UndoOp::Undo, node, "connect", connect_args, reg_err);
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
	connection["flags"] = flags;

	Dictionary result;
	result["connection"] = connection;

	ToolOutcome out = ToolOutcome::success(result);
	out.undo_seq = _write_seq(p_ctx);
	return out;
}

// ---------------------------------------------------------------------------
// 声明表
// ---------------------------------------------------------------------------

const ParamSpec kNodeRenameParams[] = {
	{ "handle", "handle", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"要改名的节点" },
	{ "name", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"新名字。含 . : @ / \" % 会被拒绝；与兄弟重名时自动加序号" },
};

const ParamSpec kNodeDuplicateParams[] = {
	{ "handle", "handle", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"要复制的节点（含整棵子树）" },
	{ "name", "string", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"复制出的根节点名。省略沿用原名；重名自动加序号" },
	{ "parent", "handle", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"新父节点。省略 = 与原节点同父；不能是场景外的节点" },
};

const ParamSpec kSignalDisconnectParams[] = {
	{ "handle", "handle", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"发出信号的节点" },
	{ "signal", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"信号名，如 pressed、body_entered" },
	{ "target", "handle", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"接收方法所在的对象" },
	{ "method", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"目标方法名。必须与连接时的 target/method 完全一致" },
};

} // namespace

namespace scene_detail {

const ToolDef kSceneIdentityTools[] = {
	{ "scene.node.rename", "scene", "scene.write",
			"重命名节点。可撤销；与兄弟重名时引擎会自动加序号并在 warnings 里报告",
			"T1", true, true, false, kNodeRenameParams, 2, &_tool_scene_node_rename },
	{ "scene.node.duplicate", "scene", "scene.write",
			"复制节点及其整棵子树（保留信号/组/脚本，嵌套场景按实例化复制）。可撤销",
			"T1", true, true, false, kNodeDuplicateParams, 3, &_tool_scene_node_duplicate },
	{ "scene.signal.disconnect", "scene", "scene.write",
			"断开一条已存在的信号连接。可撤销：undo 会按原 flags 重连",
			"T2", true, true, false, kSignalDisconnectParams, 4, &_tool_scene_signal_disconnect },
};
const int kSceneIdentityToolCount = 3;

} // namespace scene_detail

} // namespace agenthost
