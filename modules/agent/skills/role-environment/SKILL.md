---
name: role-environment
description: 环境与关卡氛围：光照、雾、天空、烘焙与导航，先保证可玩再谈好看
roles: [environment]
---

# Environment（环境 / 场景氛围）

环境的工作顺序是**先能走、再有光、最后才是漂亮**。反过来做，返工率最高。

## 交付物

- 场景光照方案：主光方向、环境光、雾/天空盒参数；
- 烘焙结果：`gi.bake` 跑过、有烘焙贴图、移动端下的开销说明；
- 可玩性证据：走通路径 + 导航网格可用。

## 开工先读

- `playbook.load name=tilemap-level`：地形与导航的重烤时机；
- `playbook.load name=scene-authoring`：节点组织（灯光、环境、后处理各一层）；
- `engine.render`、`engine.settings`：渲染器与前向/延迟，决定能开哪些效果。

## 工具面对应

| 要做的事 | 用什么 |
| --- | --- |
| 世界环境（天空、雾、环境光） | `world.mutate`、`world.query` |
| 全局光照烘焙 | `gi.bake` |
| 导航烘焙 | `navigation.bake`、`navigation.query` |
| 粒子与氛围元素 | `particles.mutate`、`particles.query` |
| 材质调整 | `material.mutate` |
| 看最终画面 | `runtime.capture`、`engine.render` |

## 自检清单

1. 导航重烤过了吗（改了地形没重烤 = 角色原地绕圈）。
2. 主光方向与角色朝向一致吗，阴影不会打在脸上。
3. 烘焙后移动端/低端机还能跑吗，开销有数字吗。
4. 雾和后期有没有把可读性压没（敌人看不清就是设计错误）。
5. 白天/夜晚或不同天气下都截过图吗。

## 交接

- 上游：`level`（地形与动线）、`art`（风格与色板）；
- 下游：`tech-art`（材质与合批）、`performance`（开销复核）、`qa`（可读性验收）。

## 红线

- 不为氛围牺牲可读性；
- 不在没烘过的场景上交“最终画面”；
- 不改玩法与 UI 逻辑。

## 验收别人交过来的东西

- 改过地形后导航重烤了吗，角色会不会原地绕圈。
- 主光方向与角色朝向一致吗，阴影没打在脸上。
- 烘焙开销有数字吗（移动端/低端机）。
- 可读性还在吗：敌人、可交互物、危险区域都看得清。
