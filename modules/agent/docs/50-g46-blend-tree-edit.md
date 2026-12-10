# G46 AnimationTree BlendTree 内部编辑

## 结论

`animation.tree_graph` 从“只能编辑根状态机”扩展到“状态机 + BlendTree 内部图”，仍保持 **59 个产品工具**，不新增低层入口。所有 `blend.*` 动作先复制根状态机、在副本上修改，再 `set_tree_root`，整批写成一个 `UndoRedo` action；`dry_run` 只改副本。

真机 `tests/g46_blend_tree.py` **47 项 0 失败**。

## 入口

`animation.tree_graph` 的 `action` 新增：

| 动作 | 参数 | 说明 |
|---|---|---|
| `blend.add` | `state`、`name`、`kind`、可选 `animation`、可选 `position` | 在 BlendTree 状态里加节点 |
| `blend.remove` | `state`、`name` | 删除节点，引擎同时清掉相关连接 |
| `blend.set` | `state`、`name`、至少一个 `animation` 或 `position` | 改动画节点引用的动画，或改节点位置 |
| `blend.connect` | `state`、`from`、`to`、可选 `port` | 源节点输出 → 目标节点输入端口 |
| `blend.disconnect` | `state`、`to`、可选 `port` | 按目标节点输入端口断开 |
| `blend.move` | `state`、`name`、`position` | 只改位置 |

`state` 指向父状态机中类型为 `AnimationNodeBlendTree` 的状态；`machine_path` 仍用于选择嵌套状态机。`animation.tree_query` 新增可选 `state` / `machine_path`，返回该状态的 `blend_tree` 快照，供编辑后回读和外部客户端使用。

## 节点与连接语义

- 支持 `animation`、`blend2`、`blend3`、`add2`、`add3`、`time_scale`、`time_seek`、`transition`。
- `animation` 节点必须带非空 `animation`；节点名不能为空、不能是 `output`、不能含 `/`、不能重复。
- 引擎 API 是 `connect_node(to, port, from)`；契约统一写成 `{from, to, port}`，`from` 是源节点，`to` 是目标节点。
- `output` 是隐式输出节点，可作 `to`，不可 add/remove；`blend.disconnect` 允许断开到 `output` 的最终连接。
- 快照的 `node_count` 不计 `output`，`connections` 包含到 `output` 的连接；节点/连接都有 256 条截断标记。

## 错误语义

| 情况 | 错误码 |
|---|---|
| BlendTree 状态不存在 | `not_found` |
| 状态存在但不是 BlendTree | `precondition_failed` |
| 节点重复、连接重复、自连接、端口无输入 | `conflict` + `reason` |
| 缺参数、未知 kind、animation 缺 animation、保留名/斜杠名 | `invalid_params` |
| 删除/断开不存在的节点或连接 | `not_found` |

## 真机覆盖

`tests/g46_blend_tree.py` 覆盖：

- 创建 BlendTree 状态，dry-run 不落地；
- 添加 animation 与 blend2 节点，连接 `Idle→Mix:0`、`Walk→Mix:1`、`Mix→output:0`；
- 重复连接/自连接/端口越界/缺失源节点；
- 改 animation、改位置、断开与恢复 output 连接；
- `blend.remove` 清连接、undo/redo 恢复节点与连接；
- 缺失状态、非 BlendTree 状态、重复节点、保留名、斜杠名、未知 kind、缺 animation/position/字段；
- 保存到新场景后重开，节点、连接、animation 与 position 均持久。

日志：`%TEMP%\g46-test-6.out`。编译：`%TEMP%\g46-build-4.log`（exit=0）。

## 边界

- 只编辑 BlendTree 的节点、位置和连接，不编辑节点内部属性（如 blend2 的 blend 参数），该能力仍由 `animation.tree parameters` 覆盖。
- 要求 AnimationTree 根仍是 `AnimationNodeStateMachine`；以 BlendTree 直接作根的树尚不支持。
- 节点/连接数超过 256 时快照截断，但编辑动作本身不限制；需要完整图时应缩小状态再查询。
- 运行中的播放状态不专门暂停；编辑会复制根节点并重设，播放位置以引擎当前行为为准。
