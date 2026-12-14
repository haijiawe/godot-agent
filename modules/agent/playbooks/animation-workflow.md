---
name: animation-workflow
title: 动画从剪辑到状态机
summary: AnimationPlayer 的关键帧批量编辑、AnimationTree 的三种根节点，以及"在编辑器里能播"不等于"在游戏里能播"
when: 要给角色/道具做动画、接状态机、修"动画不切换/切错/抽搐"、或者要把动画接进战斗与移动逻辑时
roles: [animation, godot, tech-art, combat, engine-dev]
tools: [animation.query, animation.mutate, animation.playback, animation.tree_query, animation.tree, animation.tree_graph, sprite_frames.mutate, scene.query, playtest.run, runtime.animation, runtime.command, logs.query]
see: [runtime-verification, scene-authoring, gdscript-authoring]
---

## 先分清楚是哪一层

| 层 | 谁负责 | 本工具面的入口 |
| --- | --- | --- |
| 一个剪辑的关键帧 | `AnimationPlayer` 里的 `Animation` 资源 | `animation.query` / `animation.mutate` |
| 剪辑之间的切换 | `AnimationTree` 的根节点（状态机/混合树） | `animation.tree_query` / `animation.tree_graph` |
| 运行时实际在播什么 | 游戏进程里的 `AnimationPlayer`/`AnimationTree` | `runtime.animation`、`playtest.run` |

90% 的"动画不动"是层搞错了：改的是剪辑，问题在状态机；或者状态机接好了，`active` 从来没打开。

## 读一次再动手

```
animation.query node="/root/Main/Player/AnimationPlayer" animation="walk" include_keys=true
animation.tree_query node="/root/Main/Player/AnimationTree" include_parameters=true
```

`animation.query` 不带 `animation` 时列出该播放器里所有剪辑；`include_keys=true` 才会把关键帧读回来——量大，先确认再开。

## animation.mutate 的操作集

九个 op，一条调用里可以混排（一个 `UndoRedo` action）：

| op | 用途 | 必填 |
| --- | --- | --- |
| `create` | 新建剪辑（必须是第一条） | `animation` 里的 `length` |
| `set` | 改 `length` / `loop_mode` / `step` | 至少一个 |
| `track.add` | 加轨道 | `type`（`value/position/rotation/scale/blend_shape/method/bezier/audio/animation`）+ `path` |
| `track.update` | 改轨道属性（`path`、`interpolation`、`loop_wrap`、`enabled`） | `track` |
| `track.remove` | 删轨道 | `track` |
| `key.insert` | 插关键帧，可一次插 `keys` 数组 | `track` + 每帧 `time`、`value` |
| `key.update` | 改某一帧 | `track` + `key`（下标） |
| `key.remove` | 删某一帧 | `track` + `key` |
| `delete` | 删整个剪辑（必须单独一条） | — |

一个能跑的批量写入：

```
animation.mutate node="/root/Main/Player/AnimationPlayer" animation="idle" operations=[
  {"op":"set","loop_mode":"linear","length":1.2},
  {"op":"track.add","type":"position","path":"Sprite2D:position","interpolation":"linear"},
  {"op":"key.insert","track":0,"keys":[
    {"time":0.0,"value":[0,200]},
    {"time":0.6,"value":[0,196]},
    {"time":1.2,"value":[0,200]}
  ]}
]
```

- 带 `:` 的 `path` 是"节点:属性"（`Sprite2D:position`）；`type` 与路径的属性类型必须对得上，写 `position` 轨道却给 `value` 一个 float 会被整批拒绝。
- `method` 轨道的帧用 `{"time":...,"value":"方法名","args":[...]}`；`bezier` 轨道要给 `in_handle`/`out_handle`（长度为 2 的数组）。
- `audio` 轨道没有 `path`，帧值是 `{stream,start_offset,end_offset}`；`use_blend` 只对 audio 轨道有效。
- 先 `dry_run=true` 跑一遍：它会把整批校验走完但不落盘，报错带 op 下标。

## 状态机不是"接上线就会走"

`animation.tree_graph` 负责图，`animation.tree` 负责跑：

```
animation.tree_graph node="/root/Main/Player/AnimationTree" action="state.add" state="run" animation="run"
animation.tree_graph node="/root/Main/Player/AnimationTree" action="transition.add" from="idle" to="run" xfade_ms=120 switch_mode="immediate"
animation.tree node="/root/Main/Player/AnimationTree" action="travel" state="run"
```

三条最常踩的：

- **`active` 没开**：`AnimationTree.active=false` 时 `travel/start` 全部无效且不报错。`animation.tree action="set" active=true` 之后再看。
- **`SwitchMode` 是 `at_end`**：切换要等当前剪辑播完，短剪辑上看起来像"没反应"。要立刻切就 `switch_mode="immediate"`。
- **`AdvanceCondition` 只认 true**：它不能判断 false，写 `!is_walking` 永远不会触发。要么用两个互斥变量，要么改用 `advance_expression`（表达式区分大小写，引用引擎属性用 `snake_case`）。

`machine_path` 用来进嵌套状态机；`kind` 区分叶子动画、状态机、混合树。改图之前先 `animation.tree_query state="..." machine_path="..."` 把现状读出来，别凭记忆加节点。

## 编辑器里播 ≠ 游戏里播

`animation.playback` 是编辑器预览：它不写 `UndoRedo`、不改 `scene_version`，也**不能**当验收证据。游戏里验证要用：

```
playtest.run scene="res://scenes/player.tscn" ready_marker="BOOT_OK" steps=[
  {"type":"wait","mode":"frames","frames":5},
  {"type":"command","command":"anim_state","expect":{"current":"idle"}},
  {"type":"input","kind":"action","action":"move_right","pressed":true},
  {"type":"wait","mode":"frames","frames":30},
  {"type":"command","command":"anim_state","expect":{"current":"run"}}
]
```

`anim_state` 由游戏自己注册（返回 `{"current":..., "position":...}`），断言断在它上面；`runtime.animation action="tree_state"` 是交互式调试时读活状态的捷径。

## 收尾三件事

1. `scene.save` 保存场景——`animation.mutate` 改的是内存里的资源，不保存就白做。
2. 保存后重开一次（`scene.open`）再 `animation.query`，确认关键帧真的落盘：资源内联在 `.tscn` 里和存成 `.tres` 的行为不同。
3. 如果动画带 `.import`（导入的 3D 动画），改的是导入结果，重新导入会覆盖你的编辑——这种情况下应该改导入设置或改源文件，而不是改结果。