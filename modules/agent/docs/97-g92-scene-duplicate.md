# G92 — scene.mutate duplicate

> 2026-12-03。v2 工具面保持 **114**，在 `scene.mutate` 内新增 `duplicate` 操作；能力位仍 12，T2 仍 50。
> 目标：补上 v1 有、v2 只有“从 PackedScene 实例化”而没有的“复制当前编辑场景里的任意子树”。

## 1. 为什么现在补

`scene.mutate` 原有 `create/set/delete/reparent/group/connect`。`create` 能从 `type` 或 `scene_path` 造新节点，但不能复制一个已经在编辑场景里、带运行时属性/子节点/组的子树；`engine.object` 或脚本可以绕，但都不进场景 `UndoRedo`，也不符合“语义工具 + 通用导轨”的窄口。

v1 的对照文档把 `scene.node.duplicate` 列为未一对一入口。G92 不新增工具，只在批量场景入口里补这个动作，保持工具面不膨胀。

## 2. 契约

`scene.mutate` 的 `operations` 数组新增：

```json
{
  "op": "duplicate",
  "node": "/root/Main/Root/Box",
  "parent": "/root/Main/Other",
  "name": "BoxCopy",
  "properties": {"position": [4, 5, 6]}
}
```

| 字段 | 必填 | 说明 |
|---|---|---|
| `op` | 是 | 固定 `duplicate` |
| `node` / `handle` | 二选一 | 源节点；必须是当前编辑场景里的非根节点 |
| `parent` / `parent_handle` | 否 | 新副本的父节点；默认源节点的当前父节点 |
| `name` | 否 | 新副本名字；默认 `<源名字>Copy`。冲突时自动加 `2/3/...` 并回 `name_conflict` warning |
| `properties` | 否 | 只对副本根节点生效的属性覆盖；按 `scene.mutate` 原有类型收敛与校验 |

行为：

- 复制整棵子树（`Node::duplicate()` 默认复制子节点、组、脚本与信号连接）；
- 副本与原节点同级或挂到显式 `parent`，一次 `scene.mutate` 只提交一个 `Agent: scene.mutate` 撤销事务；
- `dry_run=true` 返回计划步骤（`op/source/parent/name/requested_name/properties`），不写场景；
- 源节点不存在、是场景根、名字非法、属性未知/不可写、父节点不可解析都回 `invalid_params`，整批不写；
- 不支持在同一批里复制“本批刚 create 出来、尚未提交”的节点；源必须是调用开始时已存在的节点；
- 不提供“只复制根、不复制子节点”的开关，避免与 Godot `Node::duplicate()` 的语义分叉。

## 3. 实现

`engine/modules/agent/scene/scene_mutate.cpp`：

1. 在 `create` 分支之后加 `duplicate` 分支；
2. 用现有 `resolve_node_argument()` 解析源与父（支持 `handle`/`parent_handle`）；
3. `source->duplicate()` 得到副本，`unique_name()` 处理重名；
4. 复用 `validate_properties()` 做属性覆盖、类型收敛与失败清理；
5. 把副本塞进现有 `CreateStep` / `plan.owned` / `creates`，提交阶段继续走原来的 `add_child`、`set_owner`、`add_undo_method(remove_child)` 与 `add_do_reference`；
6. `dry_run` 由 `MutationPlan` 析构 `memdelete` 副本，不泄漏、不写场景。

因此撤销/重做、`scene_version`、`base_version`、批量上限、与 `delete/reparent` 的路径冲突检查都沿用现有导轨，没有第二套事务。

## 4. 验收

| 项 | 结果 |
|---|---|
| 编辑器构建 | `%TEMP%\g92-build-1.log` EXIT=0，21.88s |
| 模板构建 | `%TEMP%\g92-template-1.log` `template_debug` EXIT=0，17.87s |
| G92 真机（headless） | `tests/g92_scene_duplicate.py` **27/0**（`%TEMP%\g92-test-2.log`） |
| G92 真机（窗口） | `tests/g92_scene_duplicate.py --windowed` **27/0**（`%TEMP%\g92-test-windowed-1.log`） |
| G3 场景回归 | **187/0**（`%TEMP%\g92-reg-g3-3.log`） |
| G64 回归 | 53/0 |
| G65 回归 | 75/0 |
| G76 回归 | 167/0 |

G92 覆盖：dry-run 计划与不落盘、整棵子树复制、组继承、根属性覆盖、Undo/Redo、重名自动后缀与 warning、显式父节点、场景根拒绝、缺失源拒绝、非法名字拒绝、未知属性拒绝且无残留节点。

G3 夹具的 `editor_write_tool_count` / `editor_danger_tool_count` 从 81 同步到当前编辑写档实际可见的 **86**；否则这条老回归会在任何新工具加入后假失败。产品工具总数仍是 114，编辑器写档可见数不等于产品工具总数。

## 5. 边界

- 只复制当前编辑场景里的节点；不复制 PackedScene 资源本身，也不把副本另存为 `.tscn`；
- 属性覆盖只作用于副本根，不递归匹配子节点；
- 不提供 `recursive=false`；需要“空壳”请用 `create type=...`；
- 不返回副本的节点句柄；需要句柄可随后用 `scene.query include_handles=true` 取；
- 复制出的节点参与场景保存；是否保存仍由 `scene.save` 决定。
