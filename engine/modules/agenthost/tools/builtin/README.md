<!--
dir
purpose: T1 工具实现，一个命名空间一个文件（scene_node/resource/fs/…）
owner: engine
layer: 3
depends: [protocol, handle, undo, event, metrics, dispatch]
forbidden: [io, editor]
-->
# engine/modules/agenthost/tools/builtin/ — 内建工具

一个文件一个命名空间。改 `scene.*` 的代码不会碰到 `engine.*` 的行号，
review 时也不需要在一万行的"工具总表"里找。

## 文件

| 文件 | 工具 |
|---|---|
| `register_builtin_tools.h/.cpp` | 注册入口：`register_builtin_tools(ToolRegistry&)` |
| `scene_tools.cpp` | `scene.tree.get`、`scene.node.get`、`scene.node.find` |
| `engine_tools.cpp` | `engine.classdb.describe` |

`scene.node.find`（M2 补）是 agent 拿句柄的标准入口：`scene.tree.get` 只给结构，
想按名字/类型定位具体节点、又不想逐层展开时用它。`resource.*`、`fs.*` 仍按
`specs/tools/*.toml` 逐个补。

## `scene.node.find` 的遍历上限

三道上限同时生效，任何一道触发都置 `truncated = true`（见硬规则 3）：

| 上限 | 值 | 为什么 |
|---|---|---|
| 访问节点数 | `kMaxVisitedNodes = 5000` | 与 `scene.tree.get` 共用；20 万节点的场景不能一次走穿 |
| 递归深度 | `kMaxFindDepth = 64` | 一万层的父子链在 5000 次访问内就能打穿主线程栈 |
| 返回条数 | 参数 `limit`，默认 20，上限 1000 | 超出按 specs/protocol.toml 的例外**夹取**而非报错 |

`count` 恒等于 `matches.size()`（spec 没有 `total_matched` 字段），"还有更多"
只由 `truncated` 表达——所以不要在结果里另造一个总数。

## 写一个工具的四步

```cpp
// 1. 参数表：与 specs/tools/scene.toml 的 [[tool.params]] 逐字段一致
const ParamSpec kMyParams[] = {
    { "handle", "handle", true, dv_none(), INT64_MIN, INT64_MAX, false, nullptr, "说明" },
    //                                    ↑min      ↑max      ↑clamp_high
};

// 2. 实现：只读 ctx.args（校验过的、默认值已填好的副本），不重复校验
ToolOutcome _tool_my_thing(ToolContext &ctx) {
    const int handle = (*ctx.args)["handle"];
    // ... 干活 ...
    return ToolOutcome::success(result);   // 或 ToolOutcome::failure(rpc::ErrorCode::NotFound, "人话", data)
}

// 3. 声明：name/namespace/capability/tier 必须与 spec 一致
//    第 5 个字段 tier 是 specs/tools/*.toml 的 tier，漏了 tools.list 就报空字符串。
const ToolDef kMyTools[] = {
    { "scene.my.thing", "scene", "scene.read", "一句话说明", "T1", false, false, false, kMyParams, 1, &_tool_my_thing },
};

// 4. 注册
void register_scene_tools(ToolRegistry &r) { for (const ToolDef &d : kMyTools) { r.add(d); } }
```

## 三条硬规则

1. **错误码只从 `rpc::ErrorCode` 拿**，不许写 `-32007` 这样的字面量
   （`tools/check-layout.py` 会拒绝）。错误码的数值只许存在于
   `protocol/errors.gen.h`。
2. **必须给句柄而不是返回裸指针/ObjectID**。返回给 agent 的节点一律走
   `ctx.handles->acquire(node, ctx.peer_id)`，拿到的整数才是跨帧可用的引用。
   `acquire` 返回 0 表示租约满 → 回 `quota_exceeded`，不要硬塞。
3. **截断必须说出来**。结果被 `limit` 截断、被遍历上限截断、或
   `ctx.args_clamped` 为真，都要让 `truncated = true`。agent 判断"场景里到底有什么"
   完全依赖这个标志；少置一次，它就会拿不完整的数据做完整判断。

## 只读工具的"默认值"陷阱

`scene.node.get` 默认只返回**非默认值**（Node3D 有 100+ 属性，全给会烧掉几千 token）。
判断方式是 `ClassDB::class_get_default_property_value`，它查询的是**类**的默认值，
不是实例的。对挂了脚本的节点，这会把"脚本把值改成和类默认值一样"误判成默认值——
这是可接受的近似：代价是一次多余的属性（如果值不同）或漏报（如果值相同且确实改了）。

`include_defaults = true` 时不做过滤，直接全给。

## 为什么没有写工具

M1 不注册任何 `undo = true` 的工具。写工具的前置条件是 `undo/` 落地
（`EditorUndoRedoManager` 包装 + 逆操作表），否则 agent 写坏的东西撤不回来。
这条不是"以后再说"，是 docs/07 的准入条件。