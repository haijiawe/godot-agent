# 20 · G15 高层 TileMap / GridMap 单元编辑

> 范围：`tilemap.query` / `tilemap.mutate` / `gridmap.query` / `gridmap.mutate` 四个产品工具。
> 目标不是复刻 v1 的 3 + 3 个单格工具，而是“一次查一片、一次改一批、整批一个撤销”。

## 1. 为什么是四个工具

v1 的 `tilemap` 与 `gridmap` 各是 3 个工具：单格 set、单格 erase、单格读取。  
v2 的现有 `scene.mutate` 只能改节点/属性，不能按 cell 铺关卡；如果照搬 6 个单格工具，模型铺一片 16×16 地面需要 256 次调用，往返成本远高于场景修改本身。

所以 G15 按意图拆成两条读写：

| 工具 | 能力位 / 分级 | 作用 |
|---|---|---|
| `tilemap.query` | `scene.read` / T1 / editor-only | 读 TileMapLayer 或 legacy TileMap 的 used cells、层信息、TileSet 摘要 |
| `tilemap.mutate` | `scene.write` / T2 / undo / dry_run / editor-only | 批量 `cell.set` / `cell.erase` / `cells.fill` / `layer.clear`，整批一个 Undo action |
| `gridmap.query` | `scene.read` / T1 / editor-only | 读 GridMap 的 used cells、item/orientation、MeshLibrary 摘要 |
| `gridmap.mutate` | `scene.write` / T2 / undo / dry_run / editor-only | 批量 `cell.set` / `cell.erase` / `cells.fill` / `cells.clear`，整批一个 Undo action |

四个工具都是 `editor_only`：游戏进程里没有编辑器 `UndoRedo` 与编辑场景根，强行暴露只会制造不可撤销写入。因此 G15 当时 C6 游戏模式的三档工具数保持 10 / 13 / 20；G16 增加音频后当前为 11 / 15 / 22。

## 2. 契约

### 2.1 `tilemap.query`

参数：

- `node`：逻辑节点路径，如 `/root/Main/Ground`；
- `layer`：默认 0；`TileMapLayer` 只接受 0，legacy `TileMap` 校验 `0..layers_count-1`；
- `rect: [x, y, width, height]`：可选，正宽高；只统计矩形内 used cells；
- `limit`：默认 512，范围 1..4096；
- `include_tileset`：默认 true。

返回：

- `node`、`class`（`TileMapLayer` / `TileMap`）、`layer`、`layers_count`、`layer_name`；
- `used_cells[]`：`x`、`y`、`source_id`、`atlas`、`alternative_tile`；
- `used_cell_count` / `total_used_cells` / `truncated`；
- `tile_set`：`path`、`tile_size`、`tile_shape`、`tile_layout`、`source_count`、`sources[]`（`id/type/name/tile_count/tiles[]/tiles_truncated`）；
- `tile_set_truncated`；截断时 `warnings` 非空。

上限：最多 64 个 TileSet source、每 source 最多 128 个 tile 坐标；超过置 `sources_truncated` / `tiles_truncated`。

### 2.2 `tilemap.mutate`

参数：

- `node`；
- `operations`：最多 256 个；
- `layer`：默认 0，可被单条 operation 的 `layer` 覆盖（legacy TileMap 用）；
- `base_version`：可选，必须等于当前 `scene_version`。

operation：

| op | 字段 | 说明 |
|---|---|---|
| `cell.set` | `x`, `y`, `source_id`, `atlas`, 可选 `alternative_tile`, 可选 `layer` | `source_id=-1` 清空；`>=0` 时 `atlas` 必须是非负 `[x,y]` |
| `cell.erase` | `x`, `y`, 可选 `layer` | 清空单格 |
| `cells.fill` | `rect: [x,y,w,h]`, `source_id`, 可选 `atlas/alternative_tile/layer` | 矩形面积 ≤4096；`source_id=-1` 即批量清空 |
| `layer.clear` | 可选 `layer` | 清空该层全部 used cells；used cell 数 ≤4096 |

约束：

- 单次变更格总数 ≤4096；
- `source_id>=0` 时校验 TileSet 存在、source 存在、atlas tile 存在；
- 同一批内的 operation 都基于调用前状态读取旧值，不模拟前序 operation 的中间状态；
- 整批一个 `EditorUndoRedoManager` action，do 用新值、undo 用旧值；
- `dry_run` 做完全部校验、返回计数，但不创建 action。

### 2.3 `gridmap.query`

参数：`node`、`min: [x,y,z]` 与 `max: [x,y,z]`（同时给才生效）、`item`（-1 表示不过滤）、`limit`（1..4096）、`include_library`。

返回：`node/class/cell_size/octant_size/used_cells[]/used_cell_count/total_used_cells/truncated/scene_version`，以及 `mesh_library`（`path`、`item_count`、`items[]` 的 `item/name/mesh`、`items_truncated`）。最多 64 个 MeshLibrary item。

### 2.4 `gridmap.mutate`

operation：

| op | 字段 | 说明 |
|---|---|---|
| `cell.set` | `x`, `y`, `z`, `item`, 可选 `orientation` | `item=-1` 清空；`orientation` 限 0..23 |
| `cell.erase` | `x`, `y`, `z` | 清空单格 |
| `cells.fill` | `min: [x,y,z]`, `max: [x,y,z]`, `item`, 可选 `orientation` | 闭区间体积 ≤4096 |
| `cells.clear` | 无 | 清空全部 used cells；used cell 数 ≤4096 |

约束与 tilemap 相同：单次最多 256 operation、4096 变更格；`item>=0` 校验 MeshLibrary 存在且 item 存在；整批一个 Undo action；`dry_run` 不建 action。

## 3. 实现要点

- `tilemap_tools.cpp` 先解析编辑场景根，再用逻辑路径解析节点；返回的 `node` 始终是 `/root/<edited root>/...`，不回编辑器内部 `@EditorNode@...` 路径。
- `TileMapLayer` 与 legacy `TileMap` 在读取/写入/撤销三处分叉：前者无 layer 参数，后者带 layer。
- 旧值在操作解析阶段一次性读入 `TileChange` / `GridChange`，redo 用新值、undo 用旧值；不在 undo 回调里重新读 live 状态。
- `base_version` 直接复用 `AgentHost::get_scene_version(root)`；冲突返回 `conflict` + `scene_version_mismatch`，并提示重新 query。
- 错误数据带 `param/expected/got/operation_index`；未知 operation 额外返回 `allowed` 列表。
- 查询 `rect` 与 `cells.fill` 范围限制在 ±1,000,000：面积/体积校验用 `int64_t`，循环边界不会因为 `INT_MAX` 加法回绕；超出返回 `invalid_params`。

### 3.1 编译期踩到的 API 差异

- 4.8 的 `UndoRedo::add_do_method` 只收 `Callable`；编辑器侧要用 `EditorUndoRedoManager::add_do_method(Object*, StringName, ...)` 模板，不能把 `EditorUndoRedoManager*` 当 `UndoRedo*` 传。
- helper 的参数不能同时叫 `p_undo`（对象）和 `p_undo`（bool），第一次编译就是 `C2040`；改成 `p_is_undo`。
- `GridMap::get_cell_size()` 是 `Vector3`，不能截成 `Vector3i` 返回；查询结果是浮点三元组。
- `TileSetSource::has_tile(Vector2i)` 可用于校验 atlas；`MeshLibrary::has_item(int)` 可用于校验 item。

## 4. 真机验收

命令：

```powershell
python tests/g15_tilemap.py --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe
```

结果：**113 PASS / 0 FAIL**，日志 `%TEMP%\g15-tilemap-3.out`；构建 `%TEMP%\g15-build-5.log`（`BUILD_EXIT=0`，43.24 s）。

覆盖：

- `tools/list` 34 个产品工具，四个新工具可见；
- TileMapLayer 初始 used cells / source / atlas / alternative、TileSet source 与 tile 坐标；
- rect 过滤、limit 截断、`include_tileset=false`、错误节点、非零 layer；超范围 rect 拒绝；
- `dry_run` 不改 live 场景；`cell.set` + `cell.erase` 批量；undo/redo；
- `cells.fill` 6 格、undo；`layer.clear`、undo；`source_id=-1` 清空；
- 未知 source / atlas / operation、`base_version` 冲突、257 operation、`cells.fill` 面积 4097、超范围 fill 坐标；
- 保存到 `g15_saved.tscn` 后重开，tilemap 与 gridmap 的改动都在；
- legacy `TileMap` 查询、层名、越界层、`layer:0` 写入与 undo；
- GridMap 初始 cells / item / orientation / cell_size / MeshLibrary；
- item 过滤、min/max 过滤、limit 截断、`include_library=false`、错误节点、单边 bounds；
- `dry_run`、`cell.set` + `cell.erase`、undo/redo、`cells.fill`、`cells.clear`、`item=-1`；
- orientation 24、未知 item、`base_version` 冲突、`cells.fill` 体积 4913、超范围 fill 边界。

夹具：`tests/fixtures/g15-project`。场景 `g15_scene.tscn` 包含 `Main` + `TileMapLayer "Ground"`（2 个预设 cell）+ `GridMap "Blocks"`（2 个预设 item）；`g15_legacy.tscn` 是 `TileMap "Legacy"`（1 个 cell）。TileSet 用内联 `GradientTexture2D`，不依赖外部 PNG；MeshLibrary 用内联 `BoxMesh` / `SphereMesh`，整个夹具是纯文本。

## 5. 回归

同一构建：

| 套件 | 结果 |
|---|---|
| G1 真机探针 | 83 PASS / 0 FAIL（当前工具面 36/16/28/36） |
| G1 L2 假服务端 | 32 PASS |
| G2 工作区 | 103 PASS / 0 FAIL |
| G3a 场景 | 187 PASS / 0 FAIL |
| G11 50 节点闭环 | 44 PASS / 0 FAIL |
| C6 游戏模式 | 3/3（只读 10 / 写档 13 / 危险 20） |
| G15 | 113 PASS / 0 FAIL |

`tools/check.py`：34 tools / 12 capabilities / 22 Python files，OK。  
`tools/gen-tool-specs.py --check`：34 tools / 12 capabilities，OK。

发布包：G15 提交后生成 `dist/godot-agent-v2-<commit>.zip`（约 75.0 MB）；`--check --with-exe` 11 项 PASS（34 工具）；包内 G15 113、G14 66、G13 14、G12 20、G11 44、G10/G9/G8/G7 均复跑通过。

## 6. 未覆盖

- 自动图块（autotile/terrain）与规则图块：当前只写显式 source/atlas，不推断邻接；
- 随机填充、权重、噪声、图案 stamp；
- TileMap 多层的跨层批量操作：当前每条 operation 只落一层；
- 超过 4096 used cells 的分批/游标式清空；
- 3D GridMap 的 `MeshLibrary` 编辑与导航/碰撞生成；
- 超大 TileSet（>64 source）与超大 MeshLibrary（>64 item）只截断展示，未做分页查询；
- 未做真机大场景（>4096 cells）的压力与帧预算测试。

G15 是“单元可批量编辑”，不是完整 TileMap/GridMap 生产管线。
