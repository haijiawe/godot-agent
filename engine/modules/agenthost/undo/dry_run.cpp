/**************************************************************************/
/*  dry_run.cpp                                                           */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GodotAgent                                 */
/**************************************************************************/

#include "dry_run.h"

#include "scene_util/scene_path.h"

#include "scene/main/node.h"

namespace agenthost {

namespace {

// do/undo 的字符串形式。计划里必须写清楚是"执行"还是"撤销"那一侧，
// 否则 agent 看到 remove_child 会以为要删节点，其实那只是撤销动作。
const char *_side_name(UndoOp p_side) {
	return p_side == UndoOp::Do ? "do" : "undo";
}

} // namespace

String DryRunPlan::_describe_object(const Object *p_object) {
	if (!p_object) {
		// 空对象是工具实现的 bug，不是 agent 的。照实写出来，让它在计划里刺眼。
		return "<null>";
	}

	const Node *node = Object::cast_to<Node>(p_object);
	if (node) {
		// 在树上给场景路径——这是人看得懂、agent 也能直接拿去调别的工具的形式。
		if (node->is_inside_tree()) {
			// 必须走 scene_util::scene_path()，不能直接 String(node->get_path())。
			//
			// 真实路径长这样：/root/@EditorNode@20502/@Panel@14/.../@SubViewport@9892/Main/Box。
			// @EditorNode@20502 是实例号，每次启动都变。若计划里写真实路径，而工具
			// 回包里写的是逻辑路径（/root/Main/Box），同一份计划就有两种路径，
			// 人和模型都会困惑、也没法按路径对齐日志与截图。
			//
			// 这就是本函数所在的层为什么必须能拿到 scene_util/（layer 1）：
			// undo 是 layer 2，不能依赖 tools/builtin（layer 3）。
			// r_is_logical 传 nullptr：计划里没有 path_is_logical 这个键，
			// 若拿不到逻辑路径就照实给真实路径（下游能看出它带 @ 实例号）。
			return scene_path(node, nullptr);
		}
		// 游离节点没有路径（刚 new 出来还没 add_child 的就属于这类），
		// 给类名 + 实例号，至少能区分"A 节点"和"B 节点"。
		return vformat("%s#%s(游离)", node->get_class(), String::num_uint64(node->get_instance_id()));
	}

	return vformat("%s#%s", p_object->get_class(), String::num_uint64(p_object->get_instance_id()));
}

Variant DryRunPlan::_describe_variant(const Variant &p_value) {
	if (p_value.get_type() == Variant::OBJECT) {
		// 对象参数换成描述串。直接塞进 Dictionary 也能塞，但序列化成 JSON 时
		// Object 会变成一个裸数字，读计划的人完全无法判断那是哪个节点。
		return _describe_object(p_value);
	}
	return p_value;
}

void DryRunPlan::reset(const String &p_action_name) {
	active_ = true;
	action_name_ = p_action_name;
	steps_.clear();
	pending_op_ = String();
	pending_fields_ = Dictionary();
}

void DryRunPlan::set_label(const String &p_op, const Dictionary &p_fields) {
	if (!active_) {
		return;
	}
	pending_op_ = p_op;
	pending_fields_ = p_fields;
}

Dictionary DryRunPlan::_push_step(const String &p_default_op, UndoOp p_side) {
	Dictionary step;
	step["op"] = pending_op_.is_empty() ? p_default_op : pending_op_;
	step["side"] = _side_name(p_side);

	// 标签里的附加字段（type、name、parent_path …）平铺进去，
	// 让计划读起来像 docs/07 §3 的示例，而不是一堆 method/args。
	const Array keys = pending_fields_.keys();
	for (int i = 0; i < keys.size(); i++) {
		const Variant &key = keys[i];
		if (key.get_type() == Variant::STRING || key.get_type() == Variant::STRING_NAME) {
			step[key] = _describe_variant(pending_fields_[key]);
		}
	}

	steps_.push_back(step);

	pending_op_ = String();
	pending_fields_ = Dictionary();

	// Dictionary 是引用语义（内部 Ref<DictionaryPrivate>），push_back 之后
	// 继续改这个局部变量，数组里看到的就是同一份数据。所以不用回写。
	return step;
}

void DryRunPlan::add_call(UndoOp p_side, const Object *p_object, const StringName &p_method, const Vector<Variant> &p_args) {
	if (!active_) {
		return;
	}

	Dictionary last = _push_step("call", p_side);
	last["target"] = _describe_object(p_object);
	last["method"] = String(p_method);

	if (!p_args.is_empty()) {
		Array args;
		args.resize(int(p_args.size()));
		for (int i = 0; i < p_args.size(); i++) {
			args[i] = _describe_variant(p_args[i]);
		}
		last["args"] = args;
	}
}

void DryRunPlan::add_property(UndoOp p_side, const Object *p_object, const StringName &p_property, const Variant &p_value) {
	if (!active_) {
		return;
	}

	Dictionary last = _push_step("set_property", p_side);
	last["target"] = _describe_object(p_object);
	last["property"] = String(p_property);
	last["value"] = _describe_variant(p_value);
}

void DryRunPlan::add_reference(UndoOp p_side, const Object *p_object) {
	if (!active_) {
		return;
	}

	Dictionary last = _push_step("keep_alive", p_side);
	last["target"] = _describe_object(p_object);
}

Dictionary DryRunPlan::take(bool p_undo_available) {
	Dictionary out;
	out["dry_run"] = true;
	out["action_name"] = action_name_;
	// 必须 duplicate()：Dictionary 里存的是 Array 的**同一个** ArrayPrivate。
	// Array::clear() 不触发写时复制（core/variant/array.cpp 里它是直接
	// _p->array.clear()），所以下面那句 steps_.clear() 会把已经交出去的
	// 数组就地清空 —— 于是调用方看到 steps: [] 而 step_count: 6。
	// 这就是 M3 实测里 C4（step_count != len(steps)）的真因，不是覆盖成整数。
	out["steps"] = steps_.duplicate();
	out["step_count"] = steps_.size();
	// 能不能撤，是 agent 决定"要不要真做"的第一个判据。
	// false 时计划里通常只有 do 侧没有 undo 侧，这种操作不该给 agent 用。
	out["undo_available"] = p_undo_available;

	active_ = false;
	action_name_ = String();
	steps_.clear();
	pending_op_ = String();
	pending_fields_ = Dictionary();

	return out;
}

} // namespace agenthost