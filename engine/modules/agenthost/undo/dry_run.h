/**************************************************************************/
/*  dry_run.h                                                             */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GodotAgent                                 */
/**************************************************************************/

#pragma once

#include "core/object/object.h"
#include "core/string/string_name.h"
#include "core/string/ustring.h"
#include "core/templates/vector.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"
#include "core/variant/variant.h"

#include "undo_seam.h"

namespace agenthost {

// 干跑计划（docs/07-safety-undo.md §3）。
//
// 记录的是"如果真做，会向 UndoRedo 登记哪些操作"，而不是"场景会变成什么样"。
// 这个差别很重要，说明一下为什么这样设计：
//
//   - 推断"场景变成什么样"需要每个工具自己写一份模拟器，10 个工具 10 份，
//     而且一定和真实执行路径不同步（第二周就开始漂移）。
//   - 记录"会登记哪些操作"是**免费的**：工具实现里本来就要写 add_call/add_property，
//     干跑只是把同一串调用换了个落点。所以计划永远不会说谎——
//     计划里有 3 步，真做就一定登记 3 步。
//
// agent 拿到计划后能判断的事：
//   1. 我要动几个对象（steps 里 target 去重）；
//   2. 会不会删东西（有没有 remove_child/queue_free 这类 op）；
//   3. 撤销能不能恢复（undo_available + 有没有 undo 侧登记）；
//   4. 有没有我没预料到的副作用（计划里出现了我没写的操作 = 工具实现有问题）。
//
// 它**不能**告诉 agent 的：节点最终算出来的变换、资源导入后的字节内容。
// 那些要靠事后 scene.tree.get 比对，不要指望干跑。
class DryRunPlan {
public:
	DryRunPlan() = default;

	// 开始一份新计划。会清掉上一步留下的所有状态。
	void reset(const String &p_action_name);

	// 结束并交出计划。之后 is_active() 为 false。
	Dictionary take(bool p_undo_available);

	bool is_active() const { return active_; }

	int step_count() const { return steps_.size(); }

	// 给**下一步**登记打语义标签。例如 create_node + {"type":"Node3D"}。
	// 用完之后自动清空，不会粘到后续步骤上。
	void set_label(const String &p_op, const Dictionary &p_fields);

	void add_call(UndoOp p_side, const Object *p_object, const StringName &p_method, const Vector<Variant> &p_args);
	void add_property(UndoOp p_side, const Object *p_object, const StringName &p_property, const Variant &p_value);
	void add_reference(UndoOp p_side, const Object *p_object);

private:
	// 把对象描述成人和 agent 都能认的一行。
	// Node 给场景路径，其它给 "类名#实例号"。空指针给 "<null>"（这是工具实现的 bug）。
	static String _describe_object(const Object *p_object);

	// Variant → 可序列化的描述。Object* 参数换成上面那行字符串，
	// 否则 Dictionary 里塞 ObjectID，序列化出去就是一串没意义的数字。
	static Variant _describe_variant(const Variant &p_value);

	// 压入一步，并把这一步的 Dictionary 交回给调用方继续填字段。
	// （Dictionary 是引用语义，push 之后再改，数组里看到的是同一份数据。）
	Dictionary _push_step(const String &p_default_op, UndoOp p_side);

	bool active_ = false;
	String action_name_;
	Array steps_;

	// 下一步的标签；空字符串表示没设过。
	String pending_op_;
	Dictionary pending_fields_;
};

} // namespace agenthost