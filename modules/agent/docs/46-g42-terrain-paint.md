# G42 `tilemap.mutate` 地形自动铺设

> 状态：已完成。真机 `tests/g42_terrain_paint.py` 34 项 0 失败（`%TEMP%\g42-test-7.out`，构建 `%TEMP%\g42-build2.log`）。

## 1. 新增 operation

`tilemap.mutate` 新增两个 operation，工具数不变（仍 58）：

| operation | 参数 | 说明 |
|---|---|---|
| `cells.terrain_connect` | `cells: [[x,y], ...]` | 按一组格子铺设同一地形，自动选择匹配边 |
| `cells.terrain_path` | `path: [[x,y], ...]` | 按有序路径铺设，路径邻接关系参与选块 |

公共参数：

| 参数 | 类型 | 说明 |
|---|---|---|
| `terrain_set` | int | 地形集下标，必填，>= 0 |
| `terrain` | int | 地形下标，必填，>= 0 |
| `ignore_empty_terrains` | bool | 默认 true |
| `layer` | int | legacy `TileMap` 的层号；`TileMapLayer` 只接受 0 |

## 2. 原子性与 undo

- 目标上的全部 used cells 先做快照；
- 在**节点副本**上调用 `set_cells_terrain_connect` / `set_cells_terrain_path`，得到自动选块结果后与快照逐格 diff；
- 只把 diff 写入 `TileChange`，真正提交时仍走 `set_cell`/`erase_cell` 的 `UndoRedo` action；
- 因此 dry-run 不碰真实节点，失败（地形集越界、节点类型不对、超过 4096 格）也不会留下半成品；
- 一次 `editor.undo` 撤销包括自动更新的邻格在内的全部变化。

## 3. 支持范围

- `TileMapLayer`；
- legacy `TileMap`，通过 `layer` 选层；
- 多目标 `nodes`（G41）：对每个目标分别模拟，仍是一个 undo action；
- 地形集/地形下标按目标的 `TileSet` 校验。

## 4. 边界

- `cells.terrain_*` 必须是本次调用里**唯一**的 operation；不支持与 `cell.set`、`cells.fill` 等混排
  （自动选块会依赖前序操作的结果，混排语义不清晰）；
- 只做地形铺设，不创建/修改 `TileSet` 地形定义，不做地形删除或地形笔刷预览；
- 单次最多 4096 个请求格与 4096 个实际变化格；
- 自动选块使用引擎的随机 tile 选择，同一输入不保证跨调用选到同一个 tile（可用 `tilemap.query` 回读实际结果）。
