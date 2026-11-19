/**************************************************************************/
/*  undo_transaction.cpp                                                  */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GodotAgent                                 */
/**************************************************************************/

#include "undo_transaction.h"

#ifdef TOOLS_ENABLED

#include "core/object/object.h"
#include "core/os/thread.h"
#include "editor/editor_interface.h"
// EditorNode 不是可选的 include：EditorInterface::get_edited_scene_root() 内部是
// `EditorNode::get_singleton()->get_edited_scene()`（editor/editor_interface.cpp:745-747），
// 不判空。游戏进程里那一步就是空指针，所以要先拿 EditorNode::get_singleton() 判。
#include "editor/editor_node.h"
#include "editor/editor_undo_redo_manager.h"
#include "scene/main/node.h"

#endif // TOOLS_ENABLED

namespace agenthost {

#ifdef TOOLS_ENABLED

// UndoMerge 是给 dispatch/ 看的、不含编辑器依赖的枚举；它的数值必须和
// UndoRedo::MergeMode 一致，否则映射表会悄悄错位。用 static_assert 把这条
// 约定钉死在编译期——上游哪天改了枚举顺序，这里立刻编不过。
static_assert((int)UndoMerge::Disable == (int)UndoRedo::MERGE_DISABLE, "UndoMerge::Disable 必须对应 MERGE_DISABLE");
static_assert((int)UndoMerge::Ends == (int)UndoRedo::MERGE_ENDS, "UndoMerge::Ends 必须对应 MERGE_ENDS");
static_assert((int)UndoMerge::All == (int)UndoRedo::MERGE_ALL, "UndoMerge::All 必须对应 MERGE_ALL");

namespace {

UndoRedo::MergeMode _to_engine_merge(UndoMerge p_merge) {
	switch (p_merge) {
		case UndoMerge::Ends:
			return UndoRedo::MERGE_ENDS;
		case UndoMerge::All:
			return UndoRedo::MERGE_ALL;
		case UndoMerge::Disable:
		default:
			return UndoRedo::MERGE_DISABLE;
	}
}

} // namespace

UndoTransaction::~UndoTransaction() {
	// 没提交的事务直接丢掉暂存即可：因为一次都没 flush 给引擎，
	// EditorUndoRedoManager 的 pending_action.history_id 仍然是 INVALID_HISTORY，
	// 引擎侧没有任何需要清理的遗留。这里不做 ERR_PRINT——工具实现可能只是
	// 在参数校验阶段提前 return，那属于正常路径。
	staged_.clear();
	open_ = false;
	urm_ = nullptr;
}

UndoOutcome UndoTransaction::_require_open(const char *p_what) const {
	if (!open_) {
		return UndoOutcome::failure(ERR_UNCONFIGURED, vformat(String::utf8("没有打开的事务，无法%s。先调用 begin()。"), String::utf8(p_what)));
	}
	return UndoOutcome::success();
}

UndoOutcome UndoTransaction::begin(const String &p_action_name, UndoMerge p_merge) {
	if (!Thread::is_main_thread()) {
		return UndoOutcome::failure(ERR_UNCONFIGURED, "撤销事务只能在主线程开启。");
	}

	if (open_) {
		return UndoOutcome::failure(ERR_BUSY, vformat(String::utf8("上一个事务「%s」还没提交或放弃，拒绝嵌套事务。"), action_name_));
	}

	urm_ = EditorUndoRedoManager::get_singleton();
	if (!urm_) {
		return UndoOutcome::failure(ERR_UNAVAILABLE, "没有编辑器撤销栈（模板构建，或编辑器还没初始化）。");
	}

	// 别人正在 commit：此时 create_action 会落进对方的 action 里，
	// 我们的操作会被算到用户那一步的撤销里，语义全乱。
	if (urm_->is_committing_action()) {
		return UndoOutcome::failure(ERR_BUSY, "引擎正在提交另一个撤销动作，稍后再试。");
	}

	// 没有打开的场景就没有可撤销的对象。静默失败会让 agent 以为改成功了。
	// get_edited_scene_root() 内部是 `EditorNode::get_singleton()->get_edited_scene()`，
	// 不判空（editor/editor_interface.cpp:745-747），所以必须先确认 EditorNode 在。
	// 游戏进程里它永远不在（这里本来就该在 urm_ 判空处失败，这一行只是不让
	// "urm_ 恰好非空"的假设把崩溃留给下一句）。
	EditorInterface *ei = EditorNode::get_singleton() != nullptr ? EditorInterface::get_singleton() : nullptr;
	if (!ei || !ei->get_edited_scene_root()) {
		return UndoOutcome::failure(ERR_UNCONFIGURED, "编辑器当前没有打开任何场景，写操作需要先打开场景。");
	}

	// custom_context **必须**传编辑场景根。EditorUndoRedoManager::create_action() 在
	// p_custom_context 非空时会立刻调 get_history_for_object() 给它钉上历史
	// （editor/editor_undo_redo_manager.cpp:149-156，源码注释原话是
	// "This assigns history to pending action"）。
	//
	// 不传的后果（实测踩到的）：历史要等第一条 add_do_* 才由**那个操作数**决定。
	// scene.node.create 的第一条登记是 keep_alive，而那时新节点还没有父节点；
	// 游离节点算不出编辑场景历史（同文件 :70-77 只认 edited_scene 及其后代），
	// 于是整条 action 被钉到 GLOBAL_HISTORY；紧接着 add_child 的操作数父节点在
	// 场景内、算出场景历史，于是报 "UndoRedo history mismatch: expected 0, got 1"，
	// 而这条 action 留在了全局历史里。全局历史与场景无关 —— 用户切到别的场景
	// 按 Ctrl+Z 仍会撤掉它，这违反 docs/07「agent 的动作必须和用户的动作在同一个
	// 撤销栈里」的底线。
	urm_->create_action(p_action_name, _to_engine_merge(p_merge),
			/*p_custom_context=*/ei->get_edited_scene_root(),
			/*p_backward_undo_ops=*/false,
			/*p_mark_unsaved=*/true);

	action_name_ = p_action_name;
	merge_ = p_merge;
	staged_.clear();
	open_ = true;

	return UndoOutcome::success();
}

UndoOutcome UndoTransaction::_stage(const StagedOp &p_op) {
	if (staged_.size() >= 100000) {
		// 兜底：一个 action 里塞十万个操作，几乎肯定是工具实现写错了（比如遍历全场景）。
		// 与其让用户的撤销栈被一条巨型 action 撑爆，不如提前失败。
		return UndoOutcome::failure(ERR_OUT_OF_MEMORY, "单个事务登记的操作数超过 100000，疑似工具实现有误。");
	}
	staged_.push_back(p_op);
	return UndoOutcome::success();
}

UndoOutcome UndoTransaction::add_call(UndoOp p_side, Object *p_object, const StringName &p_method, const Vector<Variant> &p_args) {
	UndoOutcome guard = _require_open("登记操作");
	if (!guard.ok()) {
		return guard;
	}
	if (!p_object) {
		return UndoOutcome::failure(ERR_INVALID_PARAMETER, "add_call 收到了空对象。");
	}
	if (p_method == StringName()) {
		return UndoOutcome::failure(ERR_INVALID_PARAMETER, "add_call 收到了空方法名。");
	}

	StagedOp op;
	op.kind = StagedKind::Call;
	op.side = p_side;
	op.object = p_object->get_instance_id();
	op.name = p_method;
	op.args = p_args;
	op.object_class = p_object->get_class();
	return _stage(op);
}

UndoOutcome UndoTransaction::add_property(UndoOp p_side, Object *p_object, const StringName &p_property, const Variant &p_value) {
	UndoOutcome guard = _require_open("登记属性写入");
	if (!guard.ok()) {
		return guard;
	}
	if (!p_object) {
		return UndoOutcome::failure(ERR_INVALID_PARAMETER, "add_property 收到了空对象。");
	}
	if (p_property == StringName()) {
		return UndoOutcome::failure(ERR_INVALID_PARAMETER, "add_property 收到了空属性名。");
	}

	StagedOp op;
	op.kind = StagedKind::Property;
	op.side = p_side;
	op.object = p_object->get_instance_id();
	op.name = p_property;
	op.value = p_value;
	op.object_class = p_object->get_class();
	return _stage(op);
}

UndoOutcome UndoTransaction::add_reference(UndoOp p_side, Object *p_object) {
	UndoOutcome guard = _require_open("登记引用");
	if (!guard.ok()) {
		return guard;
	}
	if (!p_object) {
		return UndoOutcome::failure(ERR_INVALID_PARAMETER, "add_reference 收到了空对象。");
	}

	StagedOp op;
	op.kind = StagedKind::Reference;
	op.side = p_side;
	op.object = p_object->get_instance_id();
	op.object_class = p_object->get_class();
	return _stage(op);
}

Object *UndoTransaction::_resolve(const StagedOp &p_op, String &r_detail) const {
	Object *object = ObjectDB::get_instance(ObjectID(p_op.object));
	if (!object) {
		// 暂存期间对象被释放了。整笔事务作废——半个事务比没有更危险。
		r_detail = vformat(String::utf8("登记时存在的对象（%s）在提交前已被释放，整笔事务放弃。"), p_op.object_class);
	}
	return object;
}

UndoOutcome UndoTransaction::commit(bool p_execute) {
	UndoOutcome guard = _require_open("提交");
	if (!guard.ok()) {
		return guard;
	}

	if (staged_.is_empty()) {
		// 空的 action 不提交：否则用户按 Ctrl+Z 会撤掉一个什么都没做的步骤，
		// 只会让人困惑（而且会让"还有几步可撤"的计数不对）。
		open_ = false;
		urm_ = nullptr;
		Dictionary data;
		data["noop"] = true;
		return UndoOutcome::success(data);
	}

	if (!urm_ || urm_->is_committing_action()) {
		open_ = false;
		staged_.clear();
		urm_ = nullptr;
		return UndoOutcome::failure(ERR_BUSY, "提交时引擎正在处理另一个撤销动作。");
	}

	// ---- 校验阶段：先把所有对象解析一遍，任何一个没了就整体失败 ----
	for (int i = 0; i < staged_.size(); i++) {
		String detail;
		if (!_resolve(staged_[i], detail)) {
			open_ = false;
			staged_.clear();
			urm_ = nullptr;
			return UndoOutcome::failure(ERR_DOES_NOT_EXIST, detail);
		}
	}

	// ---- 落地阶段：一次性 flush 进 UndoRedo ----
	for (int i = 0; i < staged_.size(); i++) {
		const StagedOp &op = staged_[i];
		Object *object = ObjectDB::get_instance(ObjectID(op.object));
		if (!object) {
			// 上面刚校验过，这里再没了说明中间跑过别的主线程代码（正常不会发生）。
			// 已经到了这一步就无法干净撤销了，只能如实报错，让调用方按错误处理。
			open_ = false;
			staged_.clear();
			urm_ = nullptr;
			return UndoOutcome::failure(ERR_DOES_NOT_EXIST, vformat(String::utf8("提交过程中对象（%s）被释放，事务不完整。"), op.object_class));
		}

		switch (op.kind) {
			case StagedKind::Call: {
				Vector<const Variant *> argptrs;
				argptrs.resize(op.args.size());
				for (int a = 0; a < op.args.size(); a++) {
					argptrs.write[a] = &op.args[a];
				}
				// Vector::ptr() 返回 const Variant *const *，而 add_*_methodp 要的是
				// const Variant **（数组本身可变、元素不可变）。元素确实不会被改动，
				// 这里只是丢掉顶层 const，用 const_cast 而不是把 Vector 声明成可变指针。
				const Variant **args = argptrs.is_empty() ? nullptr : const_cast<const Variant **>(argptrs.ptr());
				const int argcount = int(argptrs.size());

				if (op.side == UndoOp::Do) {
					urm_->add_do_methodp(object, op.name, args, argcount);
				} else {
					urm_->add_undo_methodp(object, op.name, args, argcount);
				}
			} break;
			case StagedKind::Property: {
				if (op.side == UndoOp::Do) {
					urm_->add_do_property(object, op.name, op.value);
				} else {
					urm_->add_undo_property(object, op.name, op.value);
				}
			} break;
			case StagedKind::Reference: {
				if (op.side == UndoOp::Do) {
					urm_->add_do_reference(object);
				} else {
					urm_->add_undo_reference(object);
				}
			} break;
		}
	}

	const int flushed = int(staged_.size());
	staged_.clear();
	open_ = false;

	// p_execute=true：引擎替我们执行登记的 do 操作。
	// p_execute=false：调用方已经自己改完了，只记录不重复执行。
	urm_->commit_action(p_execute);
	urm_ = nullptr;

	Dictionary data;
	data["ops"] = flushed;
	data["action_name"] = action_name_;
	data["executed"] = p_execute;
	return UndoOutcome::success(data);
}

UndoOutcome UndoTransaction::abort() {
	if (!open_) {
		return UndoOutcome::success();
	}

	// 因为从没 flush 给引擎，pending_action.history_id 还是 INVALID_HISTORY，
	// 引擎侧没有留下任何东西。清本地暂存就够。
	staged_.clear();
	open_ = false;
	urm_ = nullptr;

	Dictionary data;
	data["aborted"] = true;
	return UndoOutcome::success(data);
}

#endif // TOOLS_ENABLED

} // namespace agenthost
