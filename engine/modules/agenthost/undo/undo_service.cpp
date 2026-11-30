/**************************************************************************/
/*  undo_service.cpp                                                      */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GodotAgent                                 */
/**************************************************************************/

#include "undo_service.h"

#include "core/os/memory.h"
#include "core/os/thread.h"

#ifdef TOOLS_ENABLED
#include "editor/editor_interface.h"
#include "editor/editor_node.h"
#include "editor/editor_undo_redo_manager.h"
#endif

namespace agenthost {

namespace {

// 模板构建 / 无编辑器时的统一回答。
//
// 注意用词：不说"失败"，说"当前构建没有这个能力"。因为对 agent 来说这两种情况
// 的应对完全不同——后者应该从 tools.list 里根本不出现这个工具
// （见 docs/07 §1 的强制点），而不是让 agent 反复重试。
UndoOutcome _no_undo_stack(const char *p_what) {
	return UndoOutcome::failure(ERR_UNAVAILABLE,
			vformat(String::utf8("当前构建没有撤销能力（%s 不可用）：非编辑器构建不带 EditorUndoRedoManager。"), String::utf8(p_what)));
}

} // namespace

// ===========================================================================
// NullUndoService
// ===========================================================================

UndoOutcome NullUndoService::begin(const String &p_action_name, UndoMerge p_merge) {
	(void)p_action_name;
	(void)p_merge;
	return _no_undo_stack("begin");
}

UndoOutcome NullUndoService::add_call(UndoOp p_side, Object *p_object, const StringName &p_method, const Vector<Variant> &p_args) {
	(void)p_side;
	(void)p_object;
	(void)p_method;
	(void)p_args;
	return _no_undo_stack("add_call");
}

UndoOutcome NullUndoService::add_property(UndoOp p_side, Object *p_object, const StringName &p_property, const Variant &p_value) {
	(void)p_side;
	(void)p_object;
	(void)p_property;
	(void)p_value;
	return _no_undo_stack("add_property");
}

UndoOutcome NullUndoService::add_reference(UndoOp p_side, Object *p_object) {
	(void)p_side;
	(void)p_object;
	return _no_undo_stack("add_reference");
}

UndoOutcome NullUndoService::commit(bool p_execute) {
	(void)p_execute;
	return _no_undo_stack("commit");
}

UndoOutcome NullUndoService::abort() {
	return UndoOutcome::success();
}

UndoOutcome NullUndoService::undo() {
	return _no_undo_stack("undo");
}

UndoOutcome NullUndoService::redo() {
	return _no_undo_stack("redo");
}

UndoOutcome NullUndoService::begin_dry_run(const String &p_action_name) {
	(void)p_action_name;
	return _no_undo_stack("begin_dry_run");
}

void NullUndoService::label_next_step(const String &p_op, const Dictionary &p_fields) {
	plan_.set_label(p_op, p_fields);
}

Dictionary NullUndoService::get_stats() const {
	Dictionary stats;
	stats["available"] = false;
	stats["dry_run"] = plan_.is_active();
	return stats;
}

#ifdef TOOLS_ENABLED

// ===========================================================================
// EditorUndoService
// ===========================================================================

EditorUndoService::~EditorUndoService() = default;

UndoOutcome EditorUndoService::_guard_main_thread(const char *p_what) const {
	if (!Thread::is_main_thread()) {
		return UndoOutcome::failure(ERR_UNCONFIGURED,
				vformat(String::utf8("%s 只能在主线程调用（引擎对象不是线程安全的）。"), String::utf8(p_what)));
	}
	return UndoOutcome::success();
}

bool EditorUndoService::is_available() const {
	// 不要缓存这个结果：模块在 SCENE 级初始化时编辑器还没起来，
	// 那时 get_singleton() 是 nullptr，缓存下来会永久失效。
	return EditorUndoRedoManager::get_singleton() != nullptr && EditorInterface::get_singleton() != nullptr;
}

UndoOutcome EditorUndoService::begin(const String &p_action_name, UndoMerge p_merge) {
	UndoOutcome guard = _guard_main_thread("begin");
	if (!guard.ok()) {
		return guard;
	}
	if (plan_.is_active()) {
		return UndoOutcome::failure(ERR_BUSY, "上一笔干跑还没结束（commit 或 abort），不能同时开真事务。");
	}

	UndoOutcome out = transaction_.begin(p_action_name, p_merge);
	if (out.ok()) {
		begin_count_++;
	}
	return out;
}

UndoOutcome EditorUndoService::add_call(UndoOp p_side, Object *p_object, const StringName &p_method, const Vector<Variant> &p_args) {
	if (plan_.is_active()) {
		// 干跑：只记不登记。这样工具实现里同一串 add_call 代码两种落点，
		// 计划与真实执行路径不可能漂移。
		plan_.add_call(p_side, p_object, p_method, p_args);
		return UndoOutcome::success();
	}
	return transaction_.add_call(p_side, p_object, p_method, p_args);
}

UndoOutcome EditorUndoService::add_property(UndoOp p_side, Object *p_object, const StringName &p_property, const Variant &p_value) {
	if (plan_.is_active()) {
		plan_.add_property(p_side, p_object, p_property, p_value);
		return UndoOutcome::success();
	}
	return transaction_.add_property(p_side, p_object, p_property, p_value);
}

UndoOutcome EditorUndoService::add_reference(UndoOp p_side, Object *p_object) {
	if (plan_.is_active()) {
		plan_.add_reference(p_side, p_object);
		return UndoOutcome::success();
	}
	return transaction_.add_reference(p_side, p_object);
}

UndoOutcome EditorUndoService::commit(bool p_execute) {
	UndoOutcome guard = _guard_main_thread("commit");
	if (!guard.ok()) {
		return guard;
	}

	if (plan_.is_active()) {
		// 干跑的"提交"= 交计划。绝不执行、绝不登记。
		// 注意：**不要**在这里把 steps 覆盖成整数。契约 §3.3.3 规定
		// steps 是数组、step_count 是它的长度；plan_.take() 已经把两者都填好了
		// （见 dry_run.cpp 的 take()），再写一行 data["steps"] = step_count
		// 会把数组变成整数，调用方拿 steps 做 for 循环就会直接崩。
		Dictionary data = plan_.take(is_available());
		dry_run_count_++;
		return UndoOutcome::success(data);
	}

	UndoOutcome out = transaction_.commit(p_execute);
	if (out.ok()) {
		commit_count_++;
		if (out.data.has("ops")) {
			ops_total_ += int(out.data["ops"]);
		}
	}
	return out;
}

UndoOutcome EditorUndoService::abort() {
	if (plan_.is_active()) {
		// 丢弃计划。take() 顺带把 active_ 复位。
		plan_.take(is_available());
		Dictionary data;
		data["aborted"] = true;
		return UndoOutcome::success(data);
	}

	UndoOutcome out = transaction_.abort();
	if (out.ok()) {
		abort_count_++;
	}
	return out;
}

UndoOutcome EditorUndoService::undo() {
	UndoOutcome guard = _guard_main_thread("undo");
	if (!guard.ok()) {
		return guard;
	}
	if (transaction_.is_open()) {
		return UndoOutcome::failure(ERR_BUSY, "还有事务没提交，不能撤销。");
	}
	if (plan_.is_active()) {
		return UndoOutcome::failure(ERR_BUSY, "还在干跑中，撤销没有意义（干跑不产生副作用）。");
	}

	EditorUndoRedoManager *urm = EditorUndoRedoManager::get_singleton();
	if (!urm) {
		return _no_undo_stack("undo");
	}
	if (!urm->has_undo()) {
		return UndoOutcome::failure(ERR_DOES_NOT_EXIST, "撤销栈是空的，没有可撤销的动作。");
	}

	// 先记名字：undo() 之后 get_current_action_name() 会变成更早那一步。
	const String undone = urm->get_current_action_name();
	if (!urm->undo()) {
		return UndoOutcome::failure(ERR_CANT_CREATE, "引擎拒绝了这次撤销。");
	}
	undo_count_++;

	Dictionary data;
	data["action_name"] = undone;
	data["can_undo"] = urm->has_undo();
	data["can_redo"] = urm->has_redo();
	return UndoOutcome::success(data);
}

UndoOutcome EditorUndoService::redo() {
	UndoOutcome guard = _guard_main_thread("redo");
	if (!guard.ok()) {
		return guard;
	}
	if (transaction_.is_open()) {
		return UndoOutcome::failure(ERR_BUSY, "还有事务没提交，不能重做。");
	}
	if (plan_.is_active()) {
		return UndoOutcome::failure(ERR_BUSY, "还在干跑中。");
	}

	EditorUndoRedoManager *urm = EditorUndoRedoManager::get_singleton();
	if (!urm) {
		return _no_undo_stack("redo");
	}
	if (!urm->has_redo()) {
		return UndoOutcome::failure(ERR_DOES_NOT_EXIST, "没有可重做的动作。");
	}

	if (!urm->redo()) {
		return UndoOutcome::failure(ERR_CANT_CREATE, "引擎拒绝了这次重做。");
	}
	redo_count_++;

	Dictionary data;
	data["can_undo"] = urm->has_undo();
	data["can_redo"] = urm->has_redo();
	return UndoOutcome::success(data);
}

bool EditorUndoService::can_undo() const {
	EditorUndoRedoManager *urm = EditorUndoRedoManager::get_singleton();
	return urm && urm->has_undo();
}

bool EditorUndoService::can_redo() const {
	EditorUndoRedoManager *urm = EditorUndoRedoManager::get_singleton();
	return urm && urm->has_redo();
}

String EditorUndoService::current_action_name() const {
	EditorUndoRedoManager *urm = EditorUndoRedoManager::get_singleton();
	if (!urm) {
		return String();
	}
	return urm->get_current_action_name();
}

String EditorUndoService::next_redo_action_name() const {
	EditorUndoRedoManager *urm = EditorUndoRedoManager::get_singleton();
	if (!urm) {
		return String();
	}

	// 场景编辑的动作住在"当前编辑场景"的历史里，不在 GLOBAL_HISTORY。
	// 早期只查 GLOBAL 拿到空串，agent_only 于是把下一步误判成用户动作。
	// 三份历史按 manager 的候选范围查；任一候选的下一步不是 agent 的，
	// 就保守地返回它，让 agent_only 拒绝而不是误重做用户操作。
	const int current_scene =
			EditorNode::get_editor_data().get_current_edited_scene_history_id();
	const int ids[] = { current_scene, EditorUndoRedoManager::GLOBAL_HISTORY,
		EditorUndoRedoManager::REMOTE_HISTORY };

	String first_agent;
	for (int id : ids) {
		UndoRedo *ur = urm->get_history_undo_redo(id);
		if (!ur || !ur->has_redo()) {
			continue;
		}
		const int next = ur->get_current_action() + 1;
		const String name = ur->get_action_name(next);
		if (!name.begins_with("[agent] ")) {
			return name;
		}
		if (first_agent.is_empty()) {
			first_agent = name;
		}
	}
	return first_agent;
}

UndoOutcome EditorUndoService::begin_dry_run(const String &p_action_name) {
	UndoOutcome guard = _guard_main_thread("begin_dry_run");
	if (!guard.ok()) {
		return guard;
	}
	if (transaction_.is_open()) {
		return UndoOutcome::failure(ERR_BUSY, "有真事务开着，不能开始干跑。");
	}

	plan_.reset(p_action_name);
	return UndoOutcome::success();
}

void EditorUndoService::label_next_step(const String &p_op, const Dictionary &p_fields) {
	plan_.set_label(p_op, p_fields);
}

Dictionary EditorUndoService::get_stats() const {
	Dictionary stats;
	stats["available"] = is_available();
	stats["dry_run"] = plan_.is_active();
	stats["open_transaction"] = transaction_.is_open();
	stats["pending_ops"] = transaction_.staged_count();
	stats["begin"] = begin_count_;
	stats["commit"] = commit_count_;
	stats["abort"] = abort_count_;
	stats["undo"] = undo_count_;
	stats["redo"] = redo_count_;
	stats["dry_run_runs"] = dry_run_count_;
	stats["ops_total"] = ops_total_;
	stats["can_undo"] = can_undo();
	stats["can_redo"] = can_redo();
	return stats;
}

#endif // TOOLS_ENABLED

// ===========================================================================
// 工厂
// ===========================================================================

UndoService *create_undo_service() {
#ifdef TOOLS_ENABLED
	return memnew(EditorUndoService);
#else
	return memnew(NullUndoService);
#endif
}

void destroy_undo_service(UndoService *p_service) {
	if (p_service) {
		memdelete(p_service);
	}
}

} // namespace agenthost