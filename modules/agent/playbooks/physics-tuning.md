---
name: physics-tuning
title: 物理调参与碰撞排查
summary: 层与掩码的位运算、四种物理体的分工，以及"人穿墙/卡住/掉下去"的固定排查顺序
when: 做角色移动、平台跳跃、子弹与拾取判定，或者修穿墙、抖动、卡边、站不住、掉出地面时
roles: [combat, godot, engine-dev, level, program-lead]
tools: [physics.query, physics.mutate, scene.query, scene.mutate, resource.query, project.setting, project.query, playtest.run, runtime.object, runtime.stats, logs.query]
see: [scene-authoring, gdscript-authoring, runtime-verification]
---

## 先选对物理体

| 谁 | 用什么 | 为什么 |
| --- | --- | --- |
| 玩家、敌人（要自己控制速度） | `CharacterBody2D/3D` + `move_and_slide()` | 你写速度，引擎给你滑动与斜坡处理 |
| 箱子、碎石（要引擎推） | `RigidBody2D/3D` | 力和质量交给物理引擎 |
| 墙、地面 | `StaticBody2D/3D`（或 TileMap 的物理层） | 不动，最便宜 |
| 触发器（拾取、伤害区） | `Area2D/3D` | 只报重叠，不阻挡 |

拿 `RigidBody` 当玩家是新手最常见的错：它会和墙较劲、被台阶顶飞，而且 `position` 直接赋值会被物理引擎覆盖。

## 层与掩码是两件事

- `collision_layer`：**我属于哪一层**（别人能检测到我）。
- `collision_mask`：**我要检测哪几层**。

位是 1/2/4/8…：第 1 层 = `1`，第 2 层 = `2`，第 3 层 = `4`。想"玩家碰墙、墙不碰玩家"，两边的 mask 都得包含对方的 layer。

```
physics.mutate operations=[
  {"node":"/root/Main/Player","layer":2,"mask":4},
  {"node":"/root/Main/Wall","layer":4,"mask":2},
  {"node":"/root/Main/Player/CollisionShape2D","disabled":false}
]
```

`physics.mutate` 只做三件事：`layer`、`mask`、`disabled`。整批一个 undo；给了 `layer` 却写 `3` 表示同时在第 1、2 层（位或），不是"第 3 层"。

## 在编辑器里就能验证空间关系

`physics.query` 的动作集：

| action | 回答什么问题 |
| --- | --- |
| `bodies`（默认） | 场景里有哪些碰撞体、在哪、什么形状 |
| `ray` | 从 A 到 B 这条线上有没有东西（`from`/`to`） |
| `point` | 这个点上压着什么 |
| `shape` | 把一个形状放到某处，撞到谁（`node` 复用现有形状） |
| `cast_motion` | 形状沿 `motion` 移动，**先撞到哪、能走多远**（`position` + `motion`） |

调平台跳跃时最有用的是 `cast_motion`：它能在不改场景的情况下回答"这一步会不会撞墙""头顶留的空够不够跳"。

```
physics.query action="cast_motion" node="/root/Main/Player/CollisionShape2D" position=[100,200] motion=[0,-64]
```

注意 `collision_mask` 默认是全开，`exclude` 用来排掉玩家自己；`hit_areas=false` 时 `Area2D` 不参与，别拿它去测触发器。

## CharacterBody 的四个必查项

1. **每帧都要给 `velocity`**，再 `move_and_slide()`。只在按下按键时设速度、松手不归零，角色会一直滑。
2. **`is_on_floor()` 依赖 `up_direction`**（默认 `Vector2.UP`）。俯视角或重力方向改了却没改它，`is_on_floor` 永远是 false，跳跃就永远可用。
3. **`floor_snap_length` 太小会"下坡时腾空"**，太大会"贴地贴到跳不起来"。平台游戏一般 8–16 像素。
4. **不要用 `position` 混着 `move_and_slide` 移动**：那会绕过碰撞检测，表现就是穿墙。

坡道与台阶：`floor_max_angle` 决定多陡算墙；`floor_stop_on_slope` 让角色在斜坡上停住而不是慢慢下滑。

## 全局物理参数

```
project.setting key="physics/2d/default_gravity" value=980
project.setting key="physics/common/physics_ticks_per_second" value=60
```

- 重力改小了角色会"飘"，同时跳跃高度全变，改完必须重新量跳跃曲线。
- `physics_ticks_per_second` 降下来省 CPU，但碰撞精度也降；高速子弹要靠 `continuous_cd` 或射线，不要靠提高 tick 硬顶。
- 改完要让游戏重启才生效，编辑器里的预览不会自动跟着变。

## 三分钟定位"人穿墙"

按这个顺序，别跳步：

1. `physics.query action="ray"` 对着墙打一条，**如果射线也打不到**：墙没有碰撞体（`CollisionShape` 没挂 `shape`，或者 TileSet 没设 `set_tile_physics`）。
2. 射线打得到但人物穿过去：查两边 `layer`/`mask` 是否有交集（`physics.query action="bodies"` 会把层信息列出来）。
3. 层对了还穿：人物速度太大、`CharacterBody` 又没开 `motion_mode` 与 `safe_margin` 的合理值。先降速度试，能过就是隧穿。
4. 都不对：看 `CollisionShape` 的 `disabled` 与 `scale`。**形状节点不要用 `scale` 缩放**，缩放后碰撞形状与视觉不一致——改 `shape` 资源的尺寸，或用 `shape` 的子资源副本。

## 站不住 / 一直抖

- 两个碰撞体重叠（出生点在地面里），`move_and_slide` 每帧在解穿透 → 表现为抖。把出生点抬高 1–2 像素。
- 在地面与斜坡交界处抖：`floor_snap_length` 与 `floor_max_angle` 冲突，先关 snap 试。
- `RigidBody` 抖：`physics_material` 的摩擦为 0、或者质量悬殊，用 `physics/godot_physics` 默认即可，别乱调 damping。

## 验收怎么写

物理只有"在真实帧里跑过"才算数：

```
playtest.run scene="res://scenes/level_01.tscn" ready_marker="BOOT_OK" steps=[
  {"type":"wait","mode":"frames","frames":20},
  {"type":"command","command":"player_state","expect":{"on_floor":true}},
  {"type":"input","kind":"action","action":"move_right","pressed":true},
  {"type":"wait","mode":"frames","frames":60},
  {"type":"command","command":"player_state","expect":{"blocked_right":true}},
  {"type":"input","kind":"action","action":"move_right","pressed":false}
]
```

`blocked_right` 由游戏自己算（比如比较期望位移与实际 `position.x`），不要让测试去比对浮点坐标。`runtime.stats action="snapshot"` 的 physics 计数能看出每帧有多少活跃刚体，掉帧时先看这个再猜。