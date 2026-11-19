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

#include "scene_util/scene_path.h"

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

// p_peer_id >= 0 时同时校验"这个句柄发过给该会话没有"（见 HandleTable::resolve）。
// 默认 -1 = 不做会话校验：只有不接触多会话语义的内部调用才该省略它。
ResolveResult _resolve_node(HandleTable &r_handles, int p_handle, Node *&r_node, String &r_reason,
		int p_peer_id = -1);

// 把任意 Variant 收敛成"能被 JSON::stringify 安全处理"的值。
// p_expand_resources=true 时 Resource 展开成 {__resource, class} 而不是一条路径。
Variant _jsonable(const Variant &p_value, bool p_expand_resources, int p_depth);

// ---------------------------------------------------------------------------
// 逻辑场景路径（契约：docs/06-tool-surface.md §3.3.1）
//
// 实现已经下移到 scene_util/（layer 1），因为 undo/（layer 2）也要用它算
// dry-run 计划的 target —— 实现若留在本目录（layer 3），undo 就得反向依赖
// layer 3，check-layout.py 会报依赖方向违规。
//
// 这里保留 scene_detail::scene_path 这个名字，只是转发：
// tools/builtin 下的 20 多个调用点因此一行都不用改。判据、边界与"为什么取
// 最高的 SubViewport 子节点"的完整说明见 scene_util/scene_path.h。
// ---------------------------------------------------------------------------
using ::agenthost::scene_path;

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