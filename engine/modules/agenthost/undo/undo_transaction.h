/**************************************************************************/
/*  undo_transaction.h                                                    */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GodotAgent                                 */
/**************************************************************************/

#pragma once

#include "undo_seam.h"

#include "core/object/object_id.h"
#include "core/templates/vector.h"
#include "core/variant/variant.h"

#ifdef TOOLS_ENABLED
class EditorUndoRedoManager;
#endif

namespace agenthost {

#ifdef TOOLS_ENABLED

// 一个事务 = 一个 UndoRedo action = 用户按一次 Ctrl+Z 撤掉的东西。
//
// 关键设计：**延迟登记**（staging）。
//
// 直觉写法是 add_call 当场就调 urm->add_do_methodp()，但那样会踩三个坑：
//   1. 第一个 add_* 就会让 EditorUndoRedoManager 建立 pending action
//      （editor_undo_redo_manager.cpp:117-120 的惰性创建）。此后调用方如果
//      想"算了不做了"，既不能取消（没有 cancel API），commit_action(false)
//      又会把一个"do 没执行过"的动作压进用户的历史栈——用户按 Ctrl+Z
//      会执行它的 undo，把一个从未发生的操作再反做一遍，场景直接坏掉。
//   2. 批量执行到第 3 步失败时，前 2 步已经在 pending action 里，进退两难。
//   3. 中途对象被释放时，裸指针会变成悬垂引用。
//
// 改成"先攒在自己这里、commit 时一次性 flush"，三个坑同时消失：
//   - abort() 只是把本地数组清空，引擎侧 pending_action.history_id 一直是
//     INVALID_HISTORY，而 commit_action() 对这种情况直接 return
//     （editor_undo_redo_manager.cpp:246-249），所以不会留下脏状态；
//   - 校验全部前置：flush 是最后一步，能过就一定能提交；
//   - 暂存的是 ObjectID 而不是 Object*，flush 时用 ObjectDB::get_instance()
//     重新解析，对象没了就干净失败。
//
// 代价：一次事务要等 commit 才能"看见"登记结果，无法在事务中途读回。
// 我们的工具都是一次调用一个事务，这个代价不存在。
class UndoTransaction {
public:
	UndoTransaction() = default;
	~UndoTransaction();

	UndoTransaction(const UndoTransaction &) = delete;
	UndoTransaction &operator=(const UndoTransaction &) = delete;

	bool is_open() const { return open_; }

	int staged_count() const { return (int)staged_.size(); }

	// 开事务。会记下名字（决定用户在撤销历史里看到什么）。
	UndoOutcome begin(const String &p_action_name, UndoMerge p_merge);

	UndoOutcome add_call(UndoOp p_side, Object *p_object, const StringName &p_method, const Vector<Variant> &p_args);
	UndoOutcome add_property(UndoOp p_side, Object *p_object, const StringName &p_property, const Variant &p_value);
	UndoOutcome add_reference(UndoOp p_side, Object *p_object);

	// 一次性把暂存的登记刷进 UndoRedo 并提交。p_execute=false 表示"调用方已经
	// 自己执行过了，别再执行一遍"（编辑器自己也这么用，见 scene_tree_dock.cpp:3483）。
	UndoOutcome commit(bool p_execute = true);

	// 放弃。因为什么都没交给引擎，这里只需要清本地暂存。
	UndoOutcome abort();

private:
	enum class StagedKind {
		Call,
		Property,
		Reference,
	};

	struct StagedOp {
		StagedKind kind = StagedKind::Call;
		UndoOp side = UndoOp::Do;
		uint64_t object = 0; // ObjectID 的原始 64 位值
		StringName name; // 方法名或属性名
		Vector<Variant> args;
		Variant value;
		// 只用于错误信息：登记时对象的类名，对象事后被释放也能说清是谁。
		String object_class;
	};

	UndoOutcome _require_open(const char *p_what) const;

	// 按 ObjectID 取回对象；失败时填好 r_detail。
	Object *_resolve(const StagedOp &p_op, String &r_detail) const;

	UndoOutcome _stage(const StagedOp &p_op);

	EditorUndoRedoManager *urm_ = nullptr;
	bool open_ = false;
	UndoMerge merge_ = UndoMerge::Disable;
	String action_name_;
	Vector<StagedOp> staged_;
};

#endif // TOOLS_ENABLED

} // namespace agenthost