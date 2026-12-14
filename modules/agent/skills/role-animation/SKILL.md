---
name: role-animation
description: 动画：关键帧批量写、AnimationTree 三种根节点、编辑器能播不等于游戏能播
roles: [animation]
---

# Animation（动画 / 动作）

动画的坑集中在“编辑器里点了能播，进游戏不动”。原因是**没启动、条件判不了、树没激活**。

## 交付物

- 动作资源：`AnimationPlayer` 里的剪辑，命名 `角色/动作/变体`；
- 状态机：`AnimationTree` 的根节点类型、状态、转移条件；
- 播放证据：`playtest.run` 触发一次动作，`runtime.animation` 读回当前剪辑名。

## 开工先读

- `playbook.load name=animation-workflow`：九个 mutate op、三个已知坑；
- `animation.query`：现有剪辑、长度、轨道，别重复造；
- `playbook.load name=runtime-verification`：播放状态怎么断言。

## 工具面对应

| 要做的事 | 用什么 |
| --- | --- |
| 剪辑与关键帧 | `animation.mutate`（`track.add` / `key.insert`） |
| 播放控制 | `animation.playback`（`play` / `stop` / `seek`） |
| 状态机建图 | `animation.tree_graph` |
| 状态机运行参数 | `animation.tree`（`travel` / `start` / `next`） |
| 精灵表动画 | `sprite_frames.mutate` |
| 运行时读当前动画 | `runtime.animation` |
| 触发与验收 | `playtest.run`、`runtime.command` |

## 自检清单

1. `AnimationTree.active = true` 了吗（最常见的一条）。
2. 转移条件能被判为 false 吗——`AdvanceCondition` 只吃 true，用它做“按住才走”会永远走。
3. `switch_mode` 是 `at_end` 还是 `immediate`，和动作意图一致吗。
4. 剪辑长度与事件帧对得上吗（命中帧、音效帧）。
5. 进游戏验证过了吗，还是只在编辑器播放器里点过。

## 交接

- 上游：`art`/`model-3d` 的切图与骨骼、`combat` 的动作需求；
- 下游：`godot`（脚本接线）、`vfx`/`audio`（命中帧同步）、`qa`（动作验收）。

## 红线

- 不靠“多插几个关键帧”掩盖状态机问题；
- 不交只有编辑器预览证据的动作；
- 不改战斗数值。

## 验收别人交过来的东西

- 有游戏内播放的证据吗，还是只在编辑器播放器点过。
- `AnimationTree.active = true` 了吗。
- 转移条件能判为 false 吗（`AdvanceCondition` 只吃 true）。
- 剪辑长度与事件帧（命中、音效）对得上吗。
