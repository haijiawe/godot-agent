---
name: tilemap-level
title: 关卡瓦片：从 TileSet 到地形自动拼接
summary: TileSet 的一次性配置顺序、批量刷格子的四种写法，以及地形只对"已标注 terrain"的图块生效
when: 要搭 2D 关卡、批量铺地面/墙面、做随机地牢、或者修"瓦片没碰撞/地形不自动接边"时
roles: [level, environment, godot, tech-art, designer]
tools: [tilemap.query, tilemap.mutate, gridmap.query, gridmap.mutate, tileset.mutate, scene.mutate, scene.query, resource.query, playtest.run, runtime.object, logs.query]
see: [scene-authoring, 2d-art-audio, runtime-verification]
---

## 先读，别先画

```
tilemap.query node="/root/Main/Ground" include_tileset=true
```

返回里要看清三件事，缺一件就别急着刷格子：

1. **图层结构**：现代是 `TileMapLayer`（一个节点一层），旧版是 `TileMap`（一个节点多层，操作要带 `layer`）。
2. **`sources`**：每个 atlas 源的 `source_id`、图块尺寸、图块数量。
3. **`terrain_sets` / `physics_layers`**：有没有地形集、有没有物理层。没有的话，后面 `cells.terrain_*` 和碰撞都不会生效。

`include_tileset=false` 能拿到轻量摘要，格子多的时候先用它。

## TileSet 的配置顺序

`tileset.mutate` 一次调用可以混排多条 `action`，但**顺序有依赖**：

```
tileset.mutate path="res://assets/ground.tres" operations=[
  {"action":"create","tile_size":[16,16]},
  {"action":"add_atlas","source":"res://assets/atlas.png","texture_region_size":[16,16]},
  {"action":"add_terrain_set","mode":"match_corners"},
  {"action":"add_terrain","terrain_set":0,"name":"grass"},
  {"action":"add_terrain","terrain_set":0,"name":"dirt"},
  {"action":"set_tile_terrain","source_id":0,"atlas":[0,0],"terrain_set":0,"terrain":0},
  {"action":"set_tile_terrain","source_id":0,"atlas":[1,0],"terrain_set":0,"terrain":1},
  {"action":"add_physics_layer","collision_layer":1,"collision_mask":0},
  {"action":"set_tile_physics","source_id":0,"atlas":[0,0],"polygon":[[-8,-8],[8,-8],[8,8],[-8,8]]}
]
```

顺序理由：地形块必须先有 terrain set 才能标；物理多边形必须先把 tile 加进源里。写反了会得到 `terrain_set is out of range` 或"图块不存在"，这两个错都是在说顺序，不是在说数值。

- `add_tile` / `set_tile_*` 的图块坐标是**源内 atlas 坐标**，不是像素。
- 碰撞多边形是**图块局部坐标**，原点在图块中心，所以 16×16 的图块是 `[-8,-8]..[8,8]`。
- 一个图块可以有多个 alternative（`add_alternative`），动画帧与变体都靠它；`cell.set` 时用 `alternative_tile` 指定。

## 刷格子的四种写法

| 想干的 | 用哪个 op |
| --- | --- |
| 单格/少量格 | `cell.set`（多个就写多个 op，一条调用） |
| 矩形/一片 | `cells.fill`（带矩形范围与 tile） |
| 随机铺（地牢、草地） | `cells.random_fill`（tile 池 1..64 项 + `probability` + `seed`） |
| 按地形自动接边 | `cells.terrain_connect` / `cells.terrain_path` |

```
tilemap.mutate node="/root/Main/Ground" operations=[
  {"op":"cells.fill","rect":[0,0,40,20],"source_id":0,"atlas":[0,0]},
  {"op":"cells.random_fill","rect":[0,20,40,10],"probability":0.35,"seed":7,
   "tiles":[{"source_id":0,"atlas":[3,1]},{"source_id":0,"atlas":[4,1]}]}
]
```

- **坐标是格子坐标（Vector2i），不是像素**。传像素会得到一片空白而不是报错，这是最常见的"看不见效果"。
- `cells.random_fill` 的 `seed` 固定就能复现；不固定则每次不同，测试里必须固定。
- `cells.terrain_path` 是路径铺（走廊），`cells.terrain_connect` 是把一片格子按邻居关系重新挑图块。后者要求图块已经标了 terrain，并且 terrain set 的 `mode` 选对（`match_corners` 与 `match_sides` 拼出来的图完全不同）。
- 一次调用一个 `UndoRedo` action；几千格也能一次刷完，但 `dry_run=true` 先验证坐标范围。

## 多层与多节点

- **TileMapLayer（推荐）**：一层一个节点。多层就用 `nodes` 或 `targets` 一次对多个节点应用，仍是单个 undo。
- **旧 TileMap**：每个 op 带 `layer`，一次调用里可以混排三层；越界层整批拒绝。
- `targets` 让每个节点带自己的 `operations`，适合"地面铺满 + 装饰层只改几格"。

## GridMap（3D）别和 TileMap 混

`gridmap.*` 的 `item` 是 `MeshLibrary` 里的下标，`orientation` 是 `Basis` 的枚举值；`cells.clear` 整片清空，`cells.random_fill` 支持 `min`/`max` 闭区间与 `orientation`。3D 关卡铺地块用这一组，接口形状和 tilemap 很像但坐标系是三维格子。

## 碰撞不生效的排查顺序

1. `tilemap.query` 看 `physics_layers` 是不是空的——空的就是没加物理层。
2. 看那个图块有没有 `set_tile_physics`（图块级多边形），注意是给**每个用到的图块**都设，不是只给源设。
3. 看节点的 `collision_layer`/`collision_mask` 与玩家的是否有交集；`physics.mutate` 能批量改，但要方向对。
4. 进游戏确认：`playtest.run` 里让玩家朝墙走，`expect={"blocked":true}`。编辑器里格子有碰撞多边形不代表导出后还在——如果 TileSet 是运行时生成的而不是保存的 `.tres`，导出包里就没有它。

## 收尾

- `tileset.mutate` 可以带 `save=true` 落盘 `.tres`；不保存就只活在内存里，`scene.save` 也不会替你存 TileSet。
- 关卡尺寸变了之后，`cells.fill` 的 `rect` 不会自动扩，需要重新刷；先 `tilemap.query` 读 `used_cells` 数量对比预期。