/**************************************************************************/
/*  undo_service.h                                                        */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GodotAgent                                 */
/**************************************************************************/

#pragma once

#include "dry_run.h"
#include "undo_seam.h"
#include "undo_transaction.h"

namespace agenthost {

// 没有编辑器撤销栈时的实现：模板构建、headless 且未走编辑器主循环等。
//
// 存在意义不是"占个位"，而是让 dispatch/ 的代码只有一条路径：
// 它永远拿到一个非空 UndoService*，用 is_available() 判断能力，
// 不需要在各处写 #ifdef TOOLS_ENABLED。模板构建下写工具会统一回
// ERR_UNAVAILABLE，再由 dispatch 映射成 protocol 的 precondition_failed。
class NullUndoService : public UndoService {
public:
	NullUndoService() = default;

	bool is_available() const override { return false; }
	bool has_open_transaction() const override { return false; }

	UndoOutcome begin(const String &p_action_name, UndoMerge p_merge = UndoMerge::Disable) override;
	UndoOutcome add_call(UndoOp p_side, Object *p_object, const StringName &p_method, const Vector<Variant> &p_args = Vector<Variant>()) override;
	UndoOutcome add_property(UndoOp p_side, Object *p_object, const StringName &p_property, const Variant &p_value) override;
	UndoOutcome add_reference(UndoOp p_side, Object *p_object) override;
	UndoOutcome commit(bool p_execute = true) override;
	UndoOutcome abort() override;

	UndoOutcome undo() override;
	UndoOutcome redo() override;
	bool can_undo() const override { return false; }
	bool can_redo() const override { return false; }
	String current_action_name() const override { return String(); }
	String next_redo_action_name() const override { return String(); }

	UndoOutcome begin_dry_run(const String &p_action_name) override;
	bool is_dry_run() const override { return plan_.is_active(); }
	void label_next_step(const String &p_op, const Dictionary &p_fields) override;
	Dictionary get_stats() const override;

private:
	// 刻意不持有 UndoTransaction：那个类整个活在 #ifdef TOOLS_ENABLED 里
	// （它直接 include editor_undo_redo_manager.h），模板构建下连类型都不存在。
	// has_open_transaction() 恒为 false 即可——没有撤销栈就不可能有打开的事务。
	DryRunPlan plan_;
};

#ifdef TOOLS_ENABLED

// 真正干活的那个：把 UndoTransaction 和引擎的 EditorUndoRedoManager 接起来。
class EditorUndoService : public UndoService {
public:
	EditorUndoService() = default;
	~EditorUndoService() override;

	bool is_available() const override;
	bool has_open_transaction() const override { return transaction_.is_open(); }

	UndoOutcome begin(const String &p_action_name, UndoMerge p_merge = UndoMerge::Disable) override;
	UndoOutcome add_call(UndoOp p_side, Object *p_object, const StringName &p_method, const Vector<Variant> &p_args = Vector<Variant>()) override;
	UndoOutcome add_property(UndoOp p_side, Object *p_object, const StringName &p_property, const Variant &p_value) override;
	UndoOutcome add_reference(UndoOp p_side, Object *p_object) override;
	UndoOutcome commit(bool p_execute = true) override;
	UndoOutcome abort() override;

	UndoOutcome undo() override;
	UndoOutcome redo() override;
	bool can_undo() const override;
	bool can_redo() const override;
	String current_action_name() const override;
	String next_redo_action_name() const override;

	UndoOutcome begin_dry_run(const String &p_action_name) override;
	bool is_dry_run() const override { return plan_.is_active(); }
	void label_next_step(const String &p_op, const Dictionary &p_fields) override;
	Dictionary get_stats() const override;

private:
	UndoOutcome _guard_main_thread(const char *p_what) const;

	UndoTransaction transaction_;
	DryRunPlan plan_;

	// 计数只用于 agent.stats 和排障，主线程独占，不加锁。
	int begin_count_ = 0;
	int commit_count_ = 0;
	int abort_count_ = 0;
	int undo_count_ = 0;
	int redo_count_ = 0;
	int dry_run_count_ = 0;
	int ops_total_ = 0;
};

#endif // TOOLS_ENABLED

} // namespace agenthost