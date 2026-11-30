<!--
dir
purpose: L3 场景读写工具：节点查找/读取/创建/删除/重挂/设属性/连信号，动画播放，TileMap/GridMap 单格读写，含 Variant 收敛 helper
owner: engine
layer: 3
depends: [protocol, handle, undo, event, metrics, dispatch]
forbidden: [io, editor]
-->
# engine/modules/agenthost/tools/builtin/scene/ — 场景读写工具

五个源码文件 + 本 README：`scene_internal.h`（跨组的共享 helper）、`scene_tools.cpp`（读侧）、
`scene_write.cpp`（写侧）、`animation_tools.cpp`（动画运行状态）、
`tilemap_tools.cpp`（TileMap/TileMapLayer 与 GridMap 单格读写）。

| 文件 | 内容 |
|---|---|
| `scene_internal.h` | `namespace agenthost::scene_detail`：`_jsonable()`（把任意 `Variant` 收敛成 JSON 安全值，可递归展开资源）、`_is_default_value()`（用 `ClassDB::class_get_default_property_value` 判默认值）、写侧共用的根节点解析 |
| `scene_tools.cpp` | `scene.node.find` / `scene.node.get` / `scene.tree.get` |
| `scene_write.cpp` | `scene.node.create` / `scene.node.set` / `scene.node.delete` / `scene.node.reparent` / `scene.signal.connect` |
| `animation_tools.cpp` | `animation.list` / `animation.play` / `animation.seek`（直接改 `AnimationPlayer` 的运行状态，`undo=false`） |
| `tilemap_tools.cpp` | `tilemap.get_cell/set_cell`、`gridmap.get_cell/set_cell`（写侧走 `UndoRedo`，动作名带 `[agent] `） |

## 为什么单独一个目录

父目录 `tools/builtin` 的直接子项（文件 + 子目录）顶到了 `specs/layout.toml` 规则 3 的宽度上限 16，
所以按 `input/`、`resource/`、`runtime/` 同一惯例"按概念分组、下沉一层"。父子同为 layer 3——
这不是分层，只是换宽度。P5 的动画与格子工具没有单开目录，也是同一个原因：`animation/`、
`tilemap/` 各会多占一个直接子项，所以直接并进本目录（它们操作的对象本来就是场景节点）。

**注意 include 路径**：`scene_internal.h` 已随目录移动，模块内引用一律写
`#include "tools/builtin/scene/scene_internal.h"`（模块根 `#modules/agenthost` 在 `CPPPATH` 里）。
