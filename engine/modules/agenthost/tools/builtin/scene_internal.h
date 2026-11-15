#pragma once

// tools/builtin 下 scene 工具的共享内部面（只给 scene_tools.cpp / scene_write.cpp 用）。
//
// 为什么需要这个头：scene.node.set 要用 _jsonable()（把 Variant 收敛成 JSON 安全值），
// 而 scene.node.create 与全部写工具共用 _resolve_node()。这两个 helper 拆分前住在
// scene_tools.cpp 的匿名 namespace 里，拆成两个 .cpp 之后必须有**唯一**的定义处——
// 复制一份就是两份需要同步维护的代码，而它们出错的方式（Object 序列化成 null、
// STALE 与 UNKNOWN 混成一个错误码）都是静默的。
//
// 分层：tools/builtin 是 layer 3，dispatch/ 是 layer 2，依赖方向 3 → 2 正确。
// 这个头刻意不被 register_builtin_tools.h 引用，也不许被其它命名空间的工具 include。

#include "dispatch/tool_registry.h"

#include "core/string/ustring.h"
#include "core/variant/variant.h"

// Godot 的 Node 在全局命名空间。只能前向声明全局的 Node：
// 写进 namespace agenthost 会声明出 agenthost::Node 这个别的类型。
class Node;

namespace agenthost {

namespace scene_detail {

// 句柄解析的三种结果。STALE 与 UNKNOWN 必须分开：前者是"句柄本来有效，但对象被
// 用户删了或场景被重载"，重试同一句柄永远不会成功；后者是"这个号码我没发过"，
// 多半是客户端把 handle 当成路径/下标用了。两者回不同错误码，agent 处置方式不同
// （换句柄重试 vs 重新 find 一次）。
enum class ResolveResult {
	OK,
	STALE,
	UNKNOWN,
};

ResolveResult _resolve_node(HandleTable &r_handles, int p_handle, Node *&r_node, String &r_reason);

// 把任意 Variant 收敛成"能被 JSON::stringify 安全处理"的值。
// p_expand_resources=true 时 Resource 展开成 {__resource, class} 而不是一条路径。
Variant _jsonable(const Variant &p_value, bool p_expand_resources, int p_depth);

// ---------------------------------------------------------------------------
// 逻辑场景路径（契约：docs/06-tool-surface.md §3.3.1）
//
// 为什么不能直接回 String(node->get_path())：编辑器把当前编辑场景挂在一个
// SubViewport 底下，真实路径长这样
//     /root/@EditorNode@20502/@Panel@14/.../@SubViewport@9892/Main/Box
// 其中 @EditorNode@20502 是实例号，**每次启动都不同**。这种路径回给 agent 之后：
//   ① 它没法写进笔记或跨轮次复用（下一轮启动就失效）；
//   ② 日志、截图、dry-run 计划三者对不上；
//   ③ 任何按路径写死的测试都不稳定。
//
// 所以对外一律用"从当前编辑场景根算起"的逻辑路径（/root/Main/Box）。
// 判定不出来的节点（自动加载单例、编辑器自己的控件、游离节点）退回真实路径，
// 同时把 r_is_logical 置 false —— 调用方据此在记录上多输出 path_is_logical:false，
// 让 agent 知道"这串路径别拿去复用，这个节点只能用 handle 操作"。
//
// r_is_logical 可以为 nullptr（不关心时省一次判断）。
String scene_path(const Node *p_node, bool *r_is_logical = nullptr);

// ---------------------------------------------------------------------------
// JSON → 引擎类型的属性值转换（契约：docs/06-tool-surface.md §3.3.2）
//
// 为什么必须有这一层：JSON 里没有 Vector3。如果要求调用方直接给出引擎类型，
// 等于 agent 无法设置 position —— 而 position 是最常改的属性。
//
// 返回 false 表示"这张表不管这个类型"，调用方**原样保留**收到的值，交给
// _value_compatible() 去判（表外类型刻意不做隐式转换：Transform3D / Quaternion /
// Basis / PackedByteArray 的 JSON 表示要么不唯一要么极易写错，让 agent 手算矩阵
// 比报错危险得多）。
//
// 返回 true 时 r_out 是转换后的值，可以安全地交给 node->set()。
bool coerce_to_type(const Variant &p_value, Variant::Type p_expected, Variant &r_out);

// 该类型接受的**全部** JSON 形状（与 coerce_to_type() 的表一一对应）。
//
// 用途：类型转换失败时填进 error.data.accepts。只有"需要什么类型"不够——
// 实测真模型看到"需要 Vector3，收到 Array"之后仍然重复同一个错误写法，
// 因为这句话没说对的是什么形状。
Array accepts_for(Variant::Type p_type);

// 一个可以直接粘贴的示例值（JSON 形状，不是引擎值）。
Variant example_value_for(Variant::Type p_type);

// {"<属性名>": <示例值>}，能直接作为 properties 的一部分发回来。
// 属性名或类型构造不出示例时返回空字典（宁可没有例子，也不要给错例子）。
Dictionary example_for(const String &p_prop, Variant::Type p_type);

// 工具表按"读 / 写"分两处定义，注册时合并。
//
// 分开的理由不只是文件行数：两张表的能力位不同（scene.read / scene.write），
// 撤销门槛（Dispatcher::is_undo_available()）也只对写表里的工具生效。让每张表
// 紧挨着自己的实现，改读工具就不会碰到写工具的行号。
extern const ToolDef kSceneReadTools[];
extern const int kSceneReadToolCount;

extern const ToolDef kSceneWriteTools[];
extern const int kSceneWriteToolCount;

} // namespace scene_detail

} // namespace agenthost