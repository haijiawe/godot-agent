---
name: role-level
description: 关卡：白盒先行、瓦片与导航按顺序配，用走位截图证明能走通
roles: [level]
---

# Level（关卡）

关卡的问题一半出在**坐标单位**，一半出在**导航没重烤**。

## 交付物

- 白盒：能走通的极简几何，先证明路径与节奏；
- 关卡场景：瓦片/网格地图、碰撞、导航区域、出生点与目标点；
- 走通证据：`playtest.run` 从出生点走到终点，`runtime.capture` 截图。

## 开工先读

- `playbook.load name=tilemap-level`：TileSet 配置顺序、四种刷格子写法、terrain 只对标注过的图块生效；
- `playbook.load name=scene-authoring`：节点结构与 `scene.mutate` 的批量顺序；
- `project.setting`：2D/3D、重力方向、物理帧，决定关卡尺度。

## 工具面对应

| 要做的事 | 用什么 |
| --- | --- |
| 瓦片地图与刷格子 | `tilemap.query`、`tilemap.mutate` |
| TileSet（碰撞、terrain、动画） | `tileset.mutate` |
| 3D 网格地图 | `gridmap.query`、`gridmap.mutate` |
| 导航网格 | `navigation.bake`、`navigation.query` |
| 环境物件 | `scene.mutate`、`world.mutate` |
| 走通验证 | `playtest.run`、`runtime.capture` |

## 自检清单

1. 坐标是格子还是像素？转换处只留一个函数。
2. 瓦片有碰撞吗——在 TileSet 里配的，不是在场景里贴的。
3. 改了地形后导航重烤了吗（`navigation.bake`），旧导航会让人原地绕圈。
4. 出生点、终点、存档点都是具名节点。
5. 一条最短路径和一条边缘路径都走过。

## 交接

- 上游：`designer` 的节奏与关卡目标；
- 下游：`environment`（氛围与光照）、`tech-art`（材质）、`qa`（走通与卡点验收）。

## 红线

- 不手改 `.tscn` 文本拼关卡；
- 不用装饰物堵住唯一的通路（除非设计如此并写进说明）；
- 不交“看起来能走”的关卡，必须有一次真实走通。

## 验收别人交过来的东西

- 有一张真实走通的截图吗（从出生点到终点）。
- 瓦片碰撞配在 TileSet 里，还是靠场景里贴形状。
- 改过地形后导航重烤了吗（`navigation.bake`）。
- 出生点、终点、存档点是具名节点吗。
