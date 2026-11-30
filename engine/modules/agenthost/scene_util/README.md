<!--
dir
purpose: 场景树纯函数：节点→逻辑路径。undo 与 tools 共用，故放在最底层
owner: engine
layer: 1
depends: []
forbidden: [agenthost 的 io/dispatch/tools/undo/runtime, editor, control-plane, specs, docs]
-->
# engine/modules/agenthost/scene_util/ — 场景树纯函数

## 这个目录为什么存在（是分层逼出来的，不是设计洁癖）

有个函数必须被两个上层同时用到：**把 `Node*` 变成 agent 能读懂的路径**。

- `tools/builtin`（layer 3）要在每个工具的回包和 dry-run 计划里写路径；
- `undo/`（layer 2）要在 dry-run 计划的 `steps[i].target` 里写路径。

如果实现放在 `tools/builtin`，`undo` 就得反向依赖 layer 3 —— 依赖方向错了，
`check-layout.py` 会当场报"依赖方向违规"。所以唯一正确的落点是**比两者都低**：
本目录 layer 1。

之前这段逻辑确实住在 `tools/builtin/scene_tools.cpp` 里，`undo` 只能退回
`Node::get_path()`，于是 dry-run 的 target 是
`/root/@EditorNode@20502/.../Main/Box` 这种带实例号的路径（每次启动都变），
而真执行回包是 `/root/Main/Box`——**同一份计划，两种路径**，人和模型都会困惑。
把函数下移就是为了消掉这个不一致。

## 放什么、不放什么

放：只吃 `Node*`、只吐 `String`/`bool` 的**纯函数**，不读全局单例、
不碰编辑器、不分配引擎对象。

不放：任何 `#include` 了 `editor/`、`scene/main/scene_tree.h` 单例、
`Engine::get_singleton()` 的东西。一旦放了，layer 1 就不再是 layer 1 ——
它会变成"谁都能用但谁都不敢改"的垃圾场，这正是本目录要避免的。

## 当前的函数

`scene_path.h` 提供：

```cpp
// 节点 → 给 agent 看的逻辑路径（/root/Main/Box）；拿不到时退回真实路径并置 false。
String scene_path(const Node *p_node, bool *r_is_logical = nullptr);
```

判据、边界与"为什么取最高的 SubViewport 子节点"，见 `docs/06-tool-surface.md`
§3.3.1 与 `scene_util/scene_path.cpp` 里的注释。