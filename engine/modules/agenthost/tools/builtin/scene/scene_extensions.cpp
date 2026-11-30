#include "tools/builtin/register_builtin_tools.h"

#include "core/io/resource_loader.h"
#include "core/object/object.h"
#include "core/string/ustring.h"
#include "core/templates/list.h"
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
#include "scene/resources/packed_scene.h"

namespace agenthost {

namespace {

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
// scene.node.group.add / remove
// ---------------------------------------------------------------------------

Array _group_list(Node *p_node) {
	List<Node::GroupInfo> groups;
	p_node->get_groups(&groups);
	Array out;
	for (const Node::GroupInfo &gi : groups) {
		Dictionary item;
		item["name"] = String(gi.name);
		item["persistent"] = gi.persistent;
		out.push_back(item);
	}
	return out;
}

bool _find_group(Node *p_node, const StringName &p_group, Node::GroupInfo &r_info) {
	List<Node::GroupInfo> groups;
	p_node->get_groups(&groups);
	for (const Node::GroupInfo &gi : groups) {
		if (gi.name == p_group) {
			r_info = gi;
			return true;
		}
	}
	return false;
}

ToolOutcome _tool_scene_node_group_add(ToolContext &p_ctx) {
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

	Node *node = nullptr;
	ToolOutcome err;
	if (!_resolve_arg_node(*p_ctx.handles, args, "handle", node, err, p_ctx.peer_id)) {
		return err;
	}
	if (!_in_scene(scene_root, node)) {
		Dictionary data;
		data["param"] = "handle";
		data["path"] = scene_detail::scene_path(node);
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("目标节点不在当前编辑场景里"), data);
	}

	const String group = String(args["group"]).strip_edges();
	if (group.is_empty()) {
		Dictionary data;
		data["param"] = "group";
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("group 不能为空"), data);
	}
	const StringName group_name(group);
	const bool persistent = args.has("persistent") ? bool(args["persistent"]) : false;

	Node::GroupInfo existing;
	if (_find_group(node, group_name, existing)) {
		Dictionary result;
		result["handle"] = int(args["handle"]);
		result["group"] = group;
		result["persistent"] = existing.persistent;
		result["added"] = false;
		result["groups"] = _group_list(node);
		return ToolOutcome::success(result);
	}

	const UndoOutcome begun = _begin_write(p_ctx,
			_agent_action(vformat(String::utf8("把 %s 加入组 %s"), String(node->get_name()), group)));
	if (!begun.ok()) {
		return _undo_failure(begun);
	}

	Dictionary label;
	label["path"] = scene_detail::scene_path(node);
	label["group"] = group;
	p_ctx.undo->label_next_step("group_add", label);

	Vector<Variant> add_arg;
	add_arg.push_back(group_name);
	add_arg.push_back(persistent);
	Vector<Variant> remove_arg;
	remove_arg.push_back(group_name);

	ToolOutcome reg_err;
	bool ok = p_ctx.undo->add_call(UndoOp::Do, node, "add_to_group", add_arg).ok();
	if (ok) {
		ok = p_ctx.undo->add_call(UndoOp::Undo, node, "remove_from_group", remove_arg).ok();
	}
	if (!ok) {
		p_ctx.undo->abort();
		return ToolOutcome::failure(rpc::ErrorCode::InternalError,
				String::utf8("登记节点组撤销步骤失败"));
	}

	const UndoOutcome committed = p_ctx.undo->commit();
	if (!committed.ok()) {
		return _undo_failure(committed);
	}
	if (p_ctx.dry_run) {
		return ToolOutcome::success(committed.data);
	}

	Dictionary result;
	result["handle"] = int(args["handle"]);
	result["group"] = group;
	result["persistent"] = persistent;
	result["added"] = true;
	result["groups"] = _group_list(node);
	ToolOutcome out = ToolOutcome::success(result);
	out.undo_seq = _write_seq(p_ctx);
	return out;
}

ToolOutcome _tool_scene_node_group_remove(ToolContext &p_ctx) {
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

	Node *node = nullptr;
	ToolOutcome err;
	if (!_resolve_arg_node(*p_ctx.handles, args, "handle", node, err, p_ctx.peer_id)) {
		return err;
	}
	if (!_in_scene(scene_root, node)) {
		Dictionary data;
		data["param"] = "handle";
		data["path"] = scene_detail::scene_path(node);
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("目标节点不在当前编辑场景里"), data);
	}

	const String group = String(args["group"]).strip_edges();
	if (group.is_empty()) {
		Dictionary data;
		data["param"] = "group";
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("group 不能为空"), data);
	}
	const StringName group_name(group);

	Node::GroupInfo existing;
	if (!_find_group(node, group_name, existing)) {
		Dictionary data;
		data["reason"] = "not_in_group";
		data["group"] = group;
		data["groups"] = _group_list(node);
		return ToolOutcome::failure(rpc::ErrorCode::Conflict,
				vformat(String::utf8("节点 %s 不在组 \"%s\" 里"), String(node->get_name()), group), data);
	}

	const UndoOutcome begun = _begin_write(p_ctx,
			_agent_action(vformat(String::utf8("把 %s 移出组 %s"), String(node->get_name()), group)));
	if (!begun.ok()) {
		return _undo_failure(begun);
	}

	Dictionary label;
	label["path"] = scene_detail::scene_path(node);
	label["group"] = group;
	label["persistent"] = existing.persistent;
	p_ctx.undo->label_next_step("group_remove", label);

	Vector<Variant> remove_arg;
	remove_arg.push_back(group_name);
	Vector<Variant> add_arg;
	add_arg.push_back(group_name);
	add_arg.push_back(existing.persistent);

	ToolOutcome reg_err;
	bool ok = p_ctx.undo->add_call(UndoOp::Do, node, "remove_from_group", remove_arg).ok();
	if (ok) {
		ok = p_ctx.undo->add_call(UndoOp::Undo, node, "add_to_group", add_arg).ok();
	}
	if (!ok) {
		p_ctx.undo->abort();
		return ToolOutcome::failure(rpc::ErrorCode::InternalError,
				String::utf8("登记节点组撤销步骤失败"));
	}

	const UndoOutcome committed = p_ctx.undo->commit();
	if (!committed.ok()) {
		return _undo_failure(committed);
	}
	if (p_ctx.dry_run) {
		return ToolOutcome::success(committed.data);
	}

	Dictionary result;
	result["handle"] = int(args["handle"]);
	result["group"] = group;
	result["persistent"] = existing.persistent;
	result["removed"] = true;
	result["groups"] = _group_list(node);
	ToolOutcome out = ToolOutcome::success(result);
	out.undo_seq = _write_seq(p_ctx);
	return out;
}

// ---------------------------------------------------------------------------
// scene.instantiate
// ---------------------------------------------------------------------------

bool _resolve_scene_path(const String &p_input, String &r_path, ToolOutcome &r_out) {
	if (p_input.is_empty()) {
		Dictionary data;
		data["param"] = "path";
		r_out = ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("path 不能为空"), data);
		return false;
	}
	if (!p_input.begins_with("res://")) {
		Dictionary data;
		data["path"] = p_input;
		data["reason"] = "not_res_path";
		r_out = ToolOutcome::failure(rpc::ErrorCode::PathDenied,
				String::utf8("只允许实例化 res:// 下的场景文件"), data);
		return false;
	}
	if (p_input.contains("..") || p_input.contains("\\")) {
		Dictionary data;
		data["path"] = p_input;
		data["reason"] = "path_traversal";
		r_out = ToolOutcome::failure(rpc::ErrorCode::PathDenied,
				String::utf8("场景路径不能包含 .. 或反斜杠"), data);
		return false;
	}
	if (!p_input.ends_with(".tscn") && !p_input.ends_with(".scn")) {
		Dictionary data;
		data["path"] = p_input;
		data["reason"] = "not_scene_extension";
		r_out = ToolOutcome::failure(rpc::ErrorCode::PathDenied,
				String::utf8("只允许实例化 .tscn / .scn 场景文件"), data);
		return false;
	}
	if (!ResourceLoader::exists(p_input)) {
		Dictionary data;
		data["path"] = p_input;
		r_out = ToolOutcome::failure(rpc::ErrorCode::NotFound,
				String::utf8("场景文件不存在"), data);
		return false;
	}
	r_path = p_input;
	return true;
}

ToolOutcome _tool_scene_instantiate(ToolContext &p_ctx) {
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

	Node *parent = nullptr;
	ToolOutcome err;
	if (!_resolve_arg_node(*p_ctx.handles, args, "parent", parent, err, p_ctx.peer_id)) {
		return err;
	}
	if (!_in_scene(scene_root, parent)) {
		Dictionary data;
		data["param"] = "parent";
		data["path"] = scene_detail::scene_path(parent);
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("目标父节点不在当前编辑场景里"), data);
	}

	const String path = String(args["path"]);
	String resolved;
	if (!_resolve_scene_path(path, resolved, err)) {
		return err;
	}

	const String requested_name = args.has("name") ? String(args["name"]) : String();
	if (!requested_name.is_empty()) {
		const String validated = requested_name.validate_node_name();
		if (validated != requested_name) {
			Dictionary data;
			data["param"] = "name";
			data["name"] = requested_name;
			data["sanitized"] = validated;
			data["fix"] = String::utf8("节点名不能含 . : @ / \" % 这些字符；按 data.sanitized 重发");
			return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
					vformat(String::utf8("name \"%s\" 含节点名不允许的字符"), requested_name), data);
		}
	}

	Ref<Resource> loaded = ResourceLoader::load(resolved, "PackedScene", ResourceLoader::CACHE_MODE_REUSE);
	PackedScene *packed = Object::cast_to<PackedScene>(loaded.ptr());
	if (packed == nullptr) {
		Dictionary data;
		data["path"] = path;
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("资源不是 PackedScene，无法实例化"), data);
	}
	if (!packed->can_instantiate()) {
		Dictionary data;
		data["path"] = path;
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("PackedScene 当前不可实例化"), data);
	}

	Node *inst = packed->instantiate(PackedScene::GEN_EDIT_STATE_INSTANCE);
	if (inst == nullptr) {
		Dictionary data;
		data["path"] = path;
		return ToolOutcome::failure(rpc::ErrorCode::InternalError,
				String::utf8("PackedScene::instantiate 返回空"), data);
	}
	if (!requested_name.is_empty()) {
		inst->set_name(requested_name);
	}

	const UndoOutcome begun = _begin_write(p_ctx,
			_agent_action(vformat(String::utf8("实例化 %s"), path.get_file())));
	if (!begun.ok()) {
		memdelete(inst);
		return _undo_failure(begun);
	}

	Dictionary label;
	label["path"] = path;
	label["parent"] = scene_detail::scene_path(parent);
	p_ctx.undo->label_next_step("instantiate_scene", label);

	Vector<Variant> add_arg;
	add_arg.push_back(inst);
	add_arg.push_back(true);
	Vector<Variant> remove_arg;
	remove_arg.push_back(inst);
	Vector<Variant> owner_arg;
	owner_arg.push_back(scene_root);

	ToolOutcome reg_err;
	bool ok = p_ctx.undo->add_reference(UndoOp::Do, inst).ok();
	if (ok) {
		ok = p_ctx.undo->add_call(UndoOp::Do, parent, "add_child", add_arg).ok();
	}
	if (ok && !requested_name.is_empty()) {
		Vector<Variant> name_arg;
		name_arg.push_back(requested_name);
		ok = p_ctx.undo->add_call(UndoOp::Do, inst, "set_name", name_arg).ok();
	}
	if (ok) {
		ok = p_ctx.undo->add_call(UndoOp::Do, inst, "set_owner", owner_arg).ok();
	}
	if (ok) {
		ok = p_ctx.undo->add_call(UndoOp::Undo, parent, "remove_child", remove_arg).ok();
	}
	if (!ok) {
		p_ctx.undo->abort();
		memdelete(inst);
		return ToolOutcome::failure(rpc::ErrorCode::InternalError,
				String::utf8("登记场景实例化撤销步骤失败"));
	}

	const UndoOutcome committed = p_ctx.undo->commit();
	if (!committed.ok()) {
		memdelete(inst);
		return _undo_failure(committed);
	}
	if (p_ctx.dry_run) {
		memdelete(inst);
		return ToolOutcome::success(committed.data);
	}

	Array warnings;
	const int handle = p_ctx.handles->acquire(inst, p_ctx.peer_id);
	if (handle == 0) {
		Dictionary warning;
		warning["kind"] = "no_handle";
		warning["path"] = scene_detail::scene_path(inst);
		warning["reason"] = String::utf8("句柄租约已满，实例化的节点暂时拿不到句柄");
		warnings.push_back(warning);
	}

	Dictionary result;
	result["handle"] = handle;
	result["path"] = scene_detail::scene_path(inst);
	result["name"] = String(inst->get_name());
	result["scene_path"] = resolved;
	result["node_count"] = _count_nodes(inst);
	result["warnings"] = warnings;
	ToolOutcome out = ToolOutcome::success(result);
	out.undo_seq = _write_seq(p_ctx);
	return out;
}

// ---------------------------------------------------------------------------
// scene.signal.emit
// ---------------------------------------------------------------------------

bool _find_signal_info(Object *p_object, const StringName &p_signal, MethodInfo &r_info) {
	List<MethodInfo> signals;
	p_object->get_signal_list(&signals);
	for (const MethodInfo &mi : signals) {
		if (mi.name == p_signal) {
			r_info = mi;
			return true;
		}
	}
	return false;
}

ToolOutcome _tool_scene_signal_emit(ToolContext &p_ctx) {
	const Dictionary &args = *p_ctx.args;

	String scene_error;
	Node *scene_root = _write_scene_root(scene_error);
	if (scene_root == nullptr) {
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed, scene_error);
	}

	Node *node = nullptr;
	ToolOutcome err;
	if (!_resolve_arg_node(*p_ctx.handles, args, "handle", node, err, p_ctx.peer_id)) {
		return err;
	}
	if (!_in_scene(scene_root, node)) {
		Dictionary data;
		data["param"] = "handle";
		data["path"] = scene_detail::scene_path(node);
		return ToolOutcome::failure(rpc::ErrorCode::PreconditionFailed,
				String::utf8("目标节点不在当前编辑场景里"), data);
	}

	const String signal_text = String(args["signal"]);
	const StringName signal_name(signal_text);
	if (signal_name == StringName()) {
		Dictionary data;
		data["param"] = "signal";
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				String::utf8("signal 不能为空"), data);
	}
	if (!node->has_signal(signal_name)) {
		Dictionary data;
		data["param"] = "signal";
		data["signal"] = signal_text;
		data["class"] = node->get_class();
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("%s 没有名为 \"%s\" 的信号"), node->get_class(), signal_text), data);
	}

	MethodInfo signal_info;
	if (!_find_signal_info(node, signal_name, signal_info)) {
		Dictionary data;
		data["param"] = "signal";
		data["signal"] = signal_text;
		data["class"] = node->get_class();
		return ToolOutcome::failure(rpc::ErrorCode::NotFound,
				vformat(String::utf8("%s 的信号表里找不到 \"%s\""), node->get_class(), signal_text), data);
	}
	const int expected = signal_info.arguments.size();
	const int min_args = expected - signal_info.default_arguments.size();
	Array raw_args = args.has("args") ? Array(args["args"]) : Array();
	if (raw_args.size() < min_args || raw_args.size() > expected) {
		Dictionary data;
		data["handle"] = int(args["handle"]);
		data["signal"] = signal_text;
		data["min_args"] = min_args;
		data["max_args"] = expected;
		data["got"] = raw_args.size();
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				vformat(String::utf8("信号 \"%s\" 需要 %d..%d 个参数，收到 %d 个"),
						signal_text, min_args, expected, raw_args.size()), data);
	}

	Vector<Variant> values;
	values.resize(raw_args.size());
	for (int i = 0; i < raw_args.size(); i++) {
		values.write[i] = raw_args[i];
	}
	for (int i = 0; i < values.size() && i < signal_info.arguments.size(); i++) {
		const PropertyInfo &pi = signal_info.arguments[i];
		if (pi.type == Variant::OBJECT) {
			Dictionary data;
			String message;
			Variant converted;
			const scene_detail::ObjectValueResult result = scene_detail::_object_property_value(
					*p_ctx.handles, p_ctx.peer_id, signal_text, pi, values[i], converted, data, message);
			if (!scene_detail::_object_failure(result, message, data, err)) {
				return err;
			}
			values.write[i] = converted;
		} else {
			Variant coerced;
			if (scene_detail::coerce_to_type(values[i], pi.type, coerced)) {
				values.write[i] = coerced;
			}
		}
	}

	if (p_ctx.dry_run) {
		Dictionary result;
		result["handle"] = int(args["handle"]);
		result["signal"] = signal_text;
		result["argc"] = values.size();
		result["would_emit"] = true;
		return ToolOutcome::success(result);
	}

	if (!p_ctx.confirmed) {
		Dictionary data;
		data["handle"] = int(args["handle"]);
		data["signal"] = signal_text;
		data["argc"] = values.size();
		data["confirm_request"] = vformat(String::utf8("触发 %s 的信号 %s（会执行已连接的脚本，结果不保证可回滚）"),
				node->get_class(), signal_text);
		data["fix"] = String::utf8("确认要触发，就按协议把 data.confirm_token 原样放进下一次 tools.call 的 params.confirm（30 秒内有效，参数不能改）");
		return ToolOutcome::failure(rpc::ErrorCode::ConfirmationRequired,
				vformat(String::utf8("触发信号 %s 需要确认"), signal_text), data);
	}

	Vector<const Variant *> arg_ptrs;
	arg_ptrs.resize(values.size());
	for (int i = 0; i < values.size(); i++) {
		arg_ptrs.write[i] = &values[i];
	}
	List<Object::Connection> connections;
	node->get_signal_connection_list(signal_name, &connections);
	const Error emit_error = node->emit_signalp(signal_name,
			values.is_empty() ? nullptr : (const Variant **)arg_ptrs.ptr(), values.size());
	// emit_signalp 在“没有任何连接”时返回 ERR_UNAVAILABLE（object.cpp 的
	// signal_map.getptr 为空分支）。这不是失败：信号确实被调用了一次，只是没人听。
	// 真正失败的只有信号被 _block_signals 挡住（ERR_CANT_ACQUIRE_RESOURCE）等。
	if (emit_error != OK && emit_error != ERR_UNAVAILABLE) {
		Dictionary data;
		data["handle"] = int(args["handle"]);
		data["signal"] = signal_text;
		data["error"] = int(emit_error);
		return ToolOutcome::failure(rpc::ErrorCode::InvalidParams,
				vformat(String::utf8("触发信号 \"%s\" 失败（Error=%d）"), signal_text, int(emit_error)), data);
	}

	Dictionary result;
	result["handle"] = int(args["handle"]);
	result["signal"] = signal_text;
	result["argc"] = values.size();
	result["listeners"] = int(connections.size());
	result["emitted"] = emit_error == OK;
	return ToolOutcome::success(result);
}

// ---------------------------------------------------------------------------
// 声明表
// ---------------------------------------------------------------------------

const ParamSpec kGroupAddParams[] = {
	{ "handle", "handle", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"节点句柄" },
	{ "group", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"组名；空串会被拒绝" },
	{ "persistent", "bool", false, dv_bool(false), INT64_MIN, INT64_MAX, false, nullptr,
			"true = 组关系写进场景文件（persistent group）" },
};

const ParamSpec kGroupRemoveParams[] = {
	{ "handle", "handle", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"节点句柄" },
	{ "group", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"要移出的组名" },
};

const ParamSpec kInstantiateParams[] = {
	{ "parent", "handle", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"新实例挂到哪个节点下" },
	{ "path", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"res:// 下的 .tscn / .scn 场景路径" },
	{ "name", "string", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"实例根节点的名字；省略沿用场景根名，重名自动加序号" },
};

const ParamSpec kSignalEmitParams[] = {
	{ "handle", "handle", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"发出信号的节点" },
	{ "signal", "string", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"信号名，如 pressed、body_entered" },
	{ "args", "array", false, dv_none(), INT64_MIN, INT64_MAX, false, nullptr,
			"信号参数数组；按信号声明的类型收敛，对象参数用句柄整数" },
};

} // namespace

namespace scene_detail {

const ToolDef kSceneExtensionTools[] = {
	{ "scene.node.group.add", "scene", "scene.write",
			"把节点加入一个组。可撤销；persistent=true 时组关系写进场景文件",
			"T1", true, true, false, kGroupAddParams, 3, &_tool_scene_node_group_add },
	{ "scene.node.group.remove", "scene", "scene.write",
			"把节点移出一个组。可撤销：undo 会按原 persistent 标志加回去",
			"T1", true, true, false, kGroupRemoveParams, 2, &_tool_scene_node_group_remove },
	{ "scene.instantiate", "scene", "scene.write",
			"实例化一个 PackedScene 并挂到父节点下。可撤销，保留嵌套场景实例",
			"T1", true, true, false, kInstantiateParams, 3, &_tool_scene_instantiate },
	{ "scene.signal.emit", "scene", "editor.scene",
			"触发节点上的一个信号。会执行已连接的脚本；不撤销，真执行前需要确认",
			"T2", false, true, false, kSignalEmitParams, 3, &_tool_scene_signal_emit },
};
const int kSceneExtensionToolCount = 4;

} // namespace scene_detail

} // namespace agenthost
