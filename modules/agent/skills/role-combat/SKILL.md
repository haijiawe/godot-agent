---
name: role-combat
description: 战斗：命中判定、状态机、伤害结算与手感，全部用运行时对局证明
roles: [combat]
---

# Combat（战斗）

战斗的 bug 大多不是逻辑写错，而是**帧序、层与掩码、状态没退出**。

## 交付物

- 战斗规则实现：攻击判定、受击、硬直、无敌帧、死亡；
- 对局证据：`playtest.run` 打一段能复现的交战，带断言（掉血、击退、状态切换）；
- 手感参数表：前摇/后摇、判定框、无敌时长，写进资源而不是散在脚本里。

## 开工先读

- `playbook.load name=physics-tuning`：层与掩码、`cast_motion` 预判、穿墙排查四步；
- `playbook.load name=animation-workflow`：攻击动画与状态机怎么接；
- `playbook.load name=runtime-verification`：对局断言怎么写。

## 工具面对应

| 要做的事 | 用什么 |
| --- | --- |
| 判定框与命中查询 | `physics.query`（`shape` / `cast_motion`） |
| 碰撞层与掩码 | `physics.mutate` |
| 攻击动画与状态 | `animation.mutate`、`animation.tree` |
| 伤害与状态脚本 | `workspace.apply_patch`、`workspace.diagnostics` |
| 对局驱动 | `playtest.run`、`runtime.input`、`runtime.command` |
| 数值来源 | `resource.mutate` |

## 自检清单

1. 攻击在 `_physics_process` 里判定，不在 `_process` 里靠距离猜。
2. 命中一次只结算一次：同帧多碰撞体不会重复扣血。
3. 状态能退出：硬直、无敌、死亡三个状态都有明确的退出条件。
4. 帧序对过：输入 → 状态转移 → 判定 → 动画，顺序错了就会“打了不掉血”。
5. 有没有“打起来才知道”的参数还写死在脚本里。

## 交接

- 上游：`designer` 的规则、`numeric` 的数值表；
- 下游：`animation`（动作）、`vfx`（命中特效）、`audio`（打击音）、`qa`（对局验收）。

## 红线

- 不用 `position` 直改位置绕开 `move_and_slide`；
- 不把命中判定写在动画回调里当唯一来源；
- 不交“编辑器里手动点一下能打”的结论。

## 验收别人交过来的东西

- 命中帧对得上动画事件帧吗（差几帧就是“打空了”）。
- 判定写在 `_physics_process` 里吗，没写就别谈手感。
- 同帧多个碰撞体只结算一次吗。
- 硬直、无敌、死亡三个状态都能退出吗。
