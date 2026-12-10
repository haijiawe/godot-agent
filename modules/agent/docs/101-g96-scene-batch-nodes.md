# 101 · G96：`scene.batch kind=node` 跨场景场景图事务

> 状态：已实现并真机验收。工具面仍 **117**，能力位仍 **12**；`scene.batch` 新增 `kind=node`，T2 / `scene.write` / `dry_run=true` / `requires_confirmation=true` / `editor_only=true` 不变。
> 测试：`tests/g96_scene_batch_nodes.py` headless **24/0**（`%TEMP%\g96-test-3.log`）。

## 1. 为什么补

G84 的 `scene.batch atomic=true` 已经能跨 1..32 个 `.tscn` 做 TileMap/GridMap cell 批量并回滚字节，但它不是通用场景图事务：改不了节点增删、改名、重挂和普通属性。真实工作流里“把 20 个关卡里的出生点统一挪一下、加一个 Enemy 容器、改个节点名”只能逐场景 `scene.open → scene.mutate → scene.save`，既慢又没有跨场景回滚。

G96 把 `scene.batch` 的 `kind` 扩到 `node`，复用原有两阶段准备/提交和失败回滚路径。

## 2. 契约

`specs/tools/scene.toml`：

- `kind` enum：`tilemap | gridmap | node`；
- `node`：每个场景里的基准节点路径；
- `operations`：node 模式支持
  - `{op:"set", path?, property, value}`：设置普通属性；
  - `{op:"add", parent?, name, type}`：实例化 `Node` 派生类并挂到 `parent`，`owner` 设为场景根；
  - `{op:"remove", path}`：删除非根节点；
  - `{op:"rename", path, name}`：改名，拒绝同级重名；
  - `{op:"move", path, parent}`：重挂，拒绝挂到自身/后代。
- `path` 省略时默认基准节点 `node`；`parent` 省略时 `add` 默认基准节点，`move` 默认场景根；
- `atomic=true` 仍是“全部场景准备成功才写文件，任一保存失败按原始字节回滚”。

## 3. 实现

`engine/modules/agent/scene/scene_batch_tools.cpp`：

- 新增 `_batch_relative_path`：接受 `Marker`、`/root/Root/Marker`、`root/Root/Marker`，统一成相对场景根；
- 新增 `_apply_node_batch`：在 `PackedScene::instantiate(GEN_EDIT_STATE_INSTANCE)` 的根上执行 node 操作；
- `set` 用 `get_property_list()` 查属性，按 `PropertyInfo.type` 收 JSON 值：bool/int/float/string/StringName/NodePath/Vector2/Vector2i/Vector3/Vector3i/Color/Array/Dictionary；
- `add` 先用 `ClassDB::can_instantiate` + `ClassDB::is_parent_class(type,"Node")` 拒绝非 Node 类型，再 `instantiate`、`add_child`、`set_owner(root)`；
- `remove` 拒绝根节点，`move` 拒绝自身/后代，`rename` 拒绝同级重名；
- 原子与流式两个分支都调用同一 helper，避免 G64 那种“两条分支语义漂移”。

## 4. 验收

`tests/g96_scene_batch_nodes.py` 复制 `g61-project`，写三个 `Node3D` 场景，覆盖 24 项：

- dry-run 只准备不落盘；
- 两个场景原子 `set position/visible + add child + set child + rename + move`，6 个操作/场景、共 12 次 apply；保存后 `scene.query` 回读 Marker 的 `visible=false` 与 `transform` 原点；
- 原子 `remove` 删除已重挂节点；
- 第二场景缺基准节点时原子失败：`committed=false`、`saved_count=0`、第一场景字节不变；
- 流式模式第一场景保存、第二场景失败，`saved_count=1`；
- `add type=Environment` 被拒绝，`op=explode` 回 `invalid_params`。

## 5. 边界

- 只覆盖场景图结构操作，不是任意 Godot API 调用；脚本实例、编辑器插件状态、跨场景 Undo 仍不在范围内。
- `set` 只收 JSON 可表达的标量/向量/颜色/路径/容器；Object/Resource 引用不通过这条路径赋值。
- `add` 的 `owner` 固定为场景根，新增节点会进入保存结果；不会自动给新节点挂脚本。
- `atomic=false` 仍是逐场景保存，失败会留下已写的前几个场景；需要全有或全无必须显式 `atomic=true`。
- `scene.batch` 仍不会打开场景到编辑器；保存后要读回用 `scene.query scene_path=...` 或 `scene.open`。
