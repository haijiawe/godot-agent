# G33 GridMap 确定性随机填充

> 目标：把 G31 的 TileMap 随机填充对称补到 GridMap，不新增工具。
> 结论：`gridmap.mutate` 新增 `cells.random_fill`，真机 29/0；同构建 G15 113/0、G32 21/0。

## 1. 契约

`gridmap.mutate` 的 operation：

```json
{
  "op": "cells.random_fill",
  "min": [0, 0, 0],
  "max": [3, 0, 3],
  "items": [
    {"item": 0, "orientation": 0},
    {"item": 1, "orientation": 4}
  ],
  "probability": 1.0,
  "seed": 7
}
```

| 字段 | 类型 | 说明 |
|---|---|---|
| `min` / `max` | `[x,y,z]` | 必填，闭区间；每轴 `min <= max` |
| `items` | array | 必填，1..64 个对象；`item >= -1`，`orientation` 0..23，默认 0 |
| `probability` | number | 可选，0..1，默认 1.0；每个格子独立判定 |
| `seed` | int | 可选，非负，默认 0；同 seed + 同 bounds + 同 item 池产生同一布局 |

规则：

- `item=-1` 表示随机擦除；擦除时 `orientation` 归一为 0；
- 每个非擦除 item 先走 `validate_grid_item`（MeshLibrary 存在且 item 在范围内），未知 item 整批拒绝；
- 体积必须先算，`<=4096`，否则 `too_large`；坐标绝对值上限 1,000,000；
- 随机流用 `RandomNumberGenerator::set_seed` + `randf` / `randi_range`；
- 所有变更合成一个 `UndoRedo` action；`dry_run` 只计算并返回计数，不改 GridMap、不写撤销栈；
- 返回在原有 `cells_changed` / `cells_set` / `cells_erased` 基础上新增 `cells_skipped`（概率未命中的格子数）。

## 2. 实现

| 文件 | 改动 |
|---|---|
| `engine/modules/agent/tilemap/tilemap_tools.cpp` | `tool_gridmap_mutate` 的 `cells.random_fill` 分支；新增 `cells_skipped` 计数与返回 |
| `specs/tools/tilemap.toml` | `gridmap.mutate` 摘要补充“随机填充”；操作仍是动态 `operations`，不新增参数表 |

实现复用 G31 的随机流与批量校验方式，但仍分别处理 2D 与 3D 坐标：TileMap 用 `rect`，GridMap 用 `min`/`max` 闭区间。

## 3. 验收

`tests/g33_gridmap_random_fill.py` 使用 G15 夹具的 GridMap（两个 MeshLibrary item）：

1. 初始 2 个 cell，清空后 random_fill 4×1×4、probability 1.0、seed 7，得到 16 个 cell；
2. item 池只出现 0/1，item 0 orientation 0，item 1 orientation 4；
3. 清空后用同 seed 重跑，布局逐 cell 完全一致；
4. dry-run 返回 4 个将设置，live 不变；
5. probability 0 返回 `changed=false`、`cells_skipped=16`；
6. 先铺 8×1×8，再用 `item=-1` 随机擦除，`cells_erased=64`；undo 恢复、redo 再清空；
7. 未知 item、orientation 24、反向 bounds、超体积、probability 1.5、seed -1 均拒绝，拒绝后 GridMap 不变。

结果：

| 项 | 结果 |
|---|---|
| `tests/g33_gridmap_random_fill.py` | **29 passed, 0 failed**（`%TEMP%\g33-test-3.out`） |
| `tests/g15_tilemap.py` | 113/0（`%TEMP%\g33-g15.out`） |
| `tests/g32_log_clear.py` | 21/0（`%TEMP%\g33-g32.out`） |
| `tools/check.py` | 54 tools / 12 capabilities / 40 Python files |

构建：`%TEMP%\g33-build-2.log`，增量 15.19 s（重新生成 `register_tools.cpp` 后）。

## 4. 边界

- 仍是单 GridMap、单批 operation；不做跨 GridMap 批量；
- 不做自动图块/地形或邻接规则，随机填充只按显式 item 池；
- 同 seed 的确定性只保证在同一引擎版本、同一 item 池与同一 bounds 下成立；不承诺跨版本字节级一致；
- 随机擦除只擦被抽中的格子，不会自动清理空 octant。
