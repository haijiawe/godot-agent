/**************************************************************************/
/*  undo_seam.h                                                           */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GodotAgent                                 */
/**************************************************************************/

#pragma once

#include "core/error/error_list.h"
#include "core/object/object.h"
#include "core/string/string_name.h"
#include "core/string/ustring.h"
#include "core/templates/vector.h"
#include "core/variant/dictionary.h"
#include "core/variant/variant.h"

#include <cstdint>

namespace agenthost {

// 本文件是 undo/ 对 dispatch/ 暴露的**唯一**接口。
//
// 设计意图（与 protocol/rpc_seam.h 同一思路）：dispatch 只认三件事——
//   1. 开一个事务（begin）；
//   2. 往里登记若干「做什么 / 怎么撤」（add_call / add_property / add_reference）；
//   3. 提交或放弃（commit / abort）。
// 它不需要知道 EditorUndoRedoManager 长什么样，也不需要知道这是编辑器模式还是
// 模板构建（模板构建下 UndoService::is_available() 恒为 false）。
//
// 这样做的直接好处：undo/ 可以独立编译、独立单元测试，把编辑器依赖关在
// undo_transaction.cpp / undo_service.cpp 两个 TU 里（由 TOOLS_ENABLED 守卫），
// dispatch/ 那侧永远看不到 editor/ 的头文件。

// do / undo 两侧。写成参数而不是两个函数名，是为了让"逆操作表"
// （docs/07-safety-undo.md §2）在调用点就是**成对出现**的：
//
//   svc.add_call(UndoOp::Do,   parent, "add_child", {node});
//   svc.add_call(UndoOp::Undo, parent, "remove_child", {node});
//
// 一眼能看出有没有漏掉撤销动作。
enum class UndoOp {
	Do,
	Undo,
};

// 合并模式。数值与 UndoRedo::MergeMode 一一对应（undo_service.cpp 有 static_assert 兜底）。
//
// 默认 Disable：一次工具调用就是一个独立的历史步骤，不跟 agent 的上一次操作合并。
// agent 连发 20 次 scene.node.create 应该是 20 步撤销，而不是糊成 1 步——
// 用户按 Ctrl+Z 时的心智模型是"我撤回刚才那一下"，不是"撤回整个会话"。
enum class UndoMerge {
	Disable = 0,
	Ends = 1,
	All = 2,
};

// 每个入口的返回值。故意不用 Dictionary 直接返回，是因为调用方必须**先看错误**：
// 拿一个空 Dictionary 当失败会让"成功但无数据"和"失败"混在一起。
struct UndoOutcome {
	Error error = OK;
	// 给 agent 看的一句话（会进 JSON-RPC 错误响应的 data.detail）。
	String detail;
	// 成功时的附加数据。dry-run 下是 {"dry_run": true, "plan": [...], ...}。
	Dictionary data;

	bool ok() const { return error == OK; }

	static UndoOutcome success() { return UndoOutcome(); }

	static UndoOutcome success(const Dictionary &p_data) {
		UndoOutcome out;
		out.data = p_data;
		return out;
	}

	static UndoOutcome failure(Error p_error, const String &p_detail) {
		UndoOutcome out;
		out.error = p_error;
		out.detail = p_detail;
		return out;
	}
};

// 撤销能力的抽象。两个实现：
//   - EditorUndoService（undo_service.cpp，TOOLS_ENABLED）：委托 EditorUndoRedoManager；
//   - NullUndoService  （undo_service.cpp，始终编译）：没有编辑器时统一回 ERR_UNAVAILABLE。
//
// 所有方法都必须在主线程调用（实现里有 Thread::is_main_thread() 断言）。
class UndoService {
public:
	virtual ~UndoService() = default;

	// 这一层能不能用。false 时调用方应把写工具从 tools.list 里去掉，
	// 而不是让调用失败——"压根没有撤销能力"和"这次撤销失败"是两件不同的事。
	virtual bool is_available() const = 0;

	// 是否已经有一个事务开着。dispatch 用它拒绝嵌套事务。
	virtual bool has_open_transaction() const = 0;

	// 开事务。p_action_name 会原样出现在编辑器的撤销历史里（用户能看见），
	// 所以调用方要给人类可读的中文名，例如 "[agent] 新建 Node3D"。
	//
	// **前缀是契约**：`specs/tools/scene.toml` 的 `editor.undo(agent_only=true)` 靠
	// "[agent] " 这个前缀判断"这一步是不是 agent 做的"。前缀写成别的样子（"agent:"、
	// "[Agent]"）会让 agent_only 永远匹配不上，症状是 agent 撤不动自己刚做的事。
	// 统一由 tools/builtin/ 里的辅助函数拼，不要在调用点手写。
	//
	// 失败情形：已有事务未提交（ERR_BUSY）、编辑器没打开场景（ERR_UNCONFIGURED）、
	// 当前正处在别人的 commit 过程中（ERR_BUSY，见 docs/07 §2 的边界情况）。
	virtual UndoOutcome begin(const String &p_action_name, UndoMerge p_merge = UndoMerge::Disable) = 0;

	// 登记一次方法调用。p_object 为空、p_method 为空一律 ERR_INVALID_PARAMETER。
	virtual UndoOutcome add_call(UndoOp p_side, Object *p_object, const StringName &p_method, const Vector<Variant> &p_args = Vector<Variant>()) = 0;

	// 登记一次属性写入。属性走 UndoRedo 的 TYPE_PROPERTY 通道（不是 set() 方法调用），
	// 因为撤销属性时引擎会顺手把 Resource 标成已编辑（undo_redo.cpp:405-410）。
	virtual UndoOutcome add_property(UndoOp p_side, Object *p_object, const StringName &p_property, const Variant &p_value) = 0;

	// 引用占位：让 UndoRedo 持有对象的所有权。
	//   - 删节点时用 UndoOp::Undo（对象变成孤儿后靠它活着，直到撤销把它加回去）；
	//   - 建节点时用 UndoOp::Do（撤销把节点摘下树后靠它活着，好让 redo 再加回去）。
	// 依据 core/object/undo_redo.cpp:39-49 —— Operation::delete_reference() 对非 RefCounted
	// 的对象直接 memdelete，所以这条引用的语义是"所有权转移给撤销栈"。
	virtual UndoOutcome add_reference(UndoOp p_side, Object *p_object) = 0;

	// 提交。p_execute=true 时引擎会执行登记的 do 操作；false 时只记录不执行
	// （调用点已经自己改完了，见 editor/docks/scene_tree_dock.cpp:3483 的同款用法）。
	virtual UndoOutcome commit(bool p_execute = true) = 0;

	// 放弃。**不做任何回滚**：调用方还没真正改过场景时用它。
	// 已经执行过的 do 操作要回滚，请用 commit() 之后再 undo()，或者干脆别执行。
	virtual UndoOutcome abort() = 0;

	// 撤销 / 重做最近一步（作用于编辑器当前历史）。两个都不是本层自己维护的栈。
	virtual UndoOutcome undo() = 0;
	virtual UndoOutcome redo() = 0;

	virtual bool can_undo() const = 0;
	virtual bool can_redo() const = 0;

	// 最近一步撤销动作的名字，给 undo.inspect 用。
	virtual String current_action_name() const = 0;

	// 下一步将被重做的动作名（redo 栈顶）。没有可重做的返回空串。
	// 给 editor.redo(agent_only=true) 用：它必须在执行前判断这一步是不是
	// agent 自己做的，事后就来不及了。
	virtual String next_redo_action_name() const = 0;

	// ---- 干跑（docs/07 §3）----
	// begin_dry_run 之后，add_* 只往计划里写，不碰 UndoRedo；commit() 返回计划本身。
	// 这样工具实现**不需要**为 dry_run 分支：同一串登记代码，两种落点。
	virtual UndoOutcome begin_dry_run(const String &p_action_name) = 0;
	virtual bool is_dry_run() const = 0;

	// 给下一步登记打语义标签，例如 label_next_step("create_node", {{"type","Node3D"}})。
	// 只影响计划里那一项的 "op"/附加字段，不影响真实执行路径。
	virtual void label_next_step(const String &p_op, const Dictionary &p_fields) = 0;

	// 计数：begin/commit/abort/undo/redo 各多少次，进 agent.stats。
	virtual Dictionary get_stats() const = 0;
};

// 工厂。返回的指针由调用方持有，用 destroy_undo_service() 释放。
// 没有编辑器能力时返回 NullUndoService（is_available() == false）。
UndoService *create_undo_service();
void destroy_undo_service(UndoService *p_service);

} // namespace agenthost