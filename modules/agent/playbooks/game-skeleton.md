---
name: game-skeleton
title: 从空工程到能跑的最小闭环
summary: 正确的推进顺序：先定主场景与输入，再写能跑的骨架，然后一次只加一个机制
when: 用户说“做个游戏”“从零开始”，或者打开的工程还没有主场景时
roles: [orchestrator, godot, program-lead]
tools: [project.setting, project.input, project.acceptance, project.acceptance_scaffold, scene.create, scene.mutate, scene.query, workspace.write, playtest.run, logs.query]
see: [scene-authoring, gdscript-authoring, runtime-verification]
---

## 顺序本身就是验收

从零做游戏最容易犯的错是"先把所有文件写完再跑"。那样交付的是一个没人验证过能不能启动的工程。正确的顺序是每一步都留下一次**成功的运行证据**：

1. 能启动：主场景存在、不报错、打印了启动标记
2. 能动：输入接上了，位置真的在变
3. 能判：有输赢或计分，而且判得出来
4. 能交付：关掉重开、F5 就能玩

每一档都要一次 `playtest.run` 通过才进下一档。第一档没过就写第三档的代码，等于把两个 bug 叠在一起调试。

## 第一步：工程地基

```
project.setting action=create path="res://" name="demo" renderer="gl_compatibility"
project.setting setting="application/run/main_scene" value="res://main.tscn"
project.setting setting="display/window/size/viewport_width" value="1280"
project.setting setting="display/window/size/viewport_height" value="720"
project.setting setting="display/window/stretch/mode" value="canvas_items"
```

- 2D 小游戏用 `gl_compatibility`：老显卡和虚拟机都能跑，验收机通常没有 Vulkan。
- 主场景路径必须和后面真正建出来的文件**逐字一致**。写完用 `project.query include_settings=true setting_prefix="application/run"` 回读确认，不要凭记忆。
- `canvas_items` + `aspect=keep` 是 2D 最稳的组合：窗口变化不会让游戏坐标跟着变。

输入一次建全，不要边写脚本边加：

```
project.input action=set name="move_left" events=[{"type":"key","keycode":"A"},{"type":"key","keycode":"LEFT"}]
```

动作名一旦写进脚本就是契约：改名要同步改脚本，所以先定名再写代码。

## 第二步：骨架必须能启动

骨架只要三样：主场景、根节点上的脚本、`_ready()` 里一句能证明自己活着的话。

```
scene.create path="res://main.tscn" root_type="Node2D" root_name="Main" open=true
workspace.write path="res://main.gd" content="extends Node2D\n\nfunc _ready() -> void:\n\tprint(\"BOOT_OK\")\n"
scene.mutate scene_path="res://main.tscn" operations=[{"op":"set","node":".","properties":{"script":"res://main.gd"}}]
```

脚本走 `properties.script` 是受支持的写法，路径不存在会被明确拒绝（不会静默挂空）。挂完用 `scene.query include_properties=true` 确认根节点的 `script` 指向它。

然后立刻跑一次：

```
playtest.run scene="res://main.tscn" ready_marker="BOOT_OK" timeout_ms=8000 steps=[{"type":"wait","mode":"frames","frames":5}]
```

`ready_marker` 是这步的关键：它等的是"游戏真的打印了这行"，而不是"进程起来了"。没等到 marker 就是脚本没挂上或 `_ready` 报错，去 `logs.query level=error` 看，不要靠猜。

## 第三步：看得见的东西必须是具名节点

玩家、挡板、球、砖块、HUD、按钮这类**数量固定**的对象，全部用 `scene.mutate` 建成场景里的节点，设好位置和属性；脚本只驱动行为。

```
scene.mutate scene_path="res://main.tscn" operations=[
  {"op":"create","parent":".","type":"CharacterBody2D","name":"Player","properties":{"position":"Vector2(640, 600)"}},
  {"op":"create","parent":"Player","type":"CollisionShape2D","name":"Body"},
  {"op":"create","parent":".","type":"Label","name":"Score","properties":{"position":"Vector2(24, 16)","text":"0"}}
]
```

- 一次调用里的操作按顺序生效，子节点可以直接建在刚建的父节点下。
- 同一批里不要同时对同一个节点和它的子树动手，会报 `operations overlap`；拆成两次调用。
- 已有场景要复用就用 `{"op":"create","parent":".","scene_path":"res://enemy.tscn","name":"Enemy1"}`，那是实例化，不是复制文件。

只有**数量真正动态**的东西（子弹、粒子、掉落物、敌人波次）才在运行时 `instantiate()`。

## 第四步：一次只加一个机制

固定循环，四步不许跳：

1. 这个机制需要的节点与属性（`scene.mutate`）
2. 驱动它的代码（`workspace.write` / `workspace.apply_patch`）
3. `playtest.run` 跑起来，用 `command` + `expect` 断言它**真的生效**
4. 断言不过就修，不要开始下一个机制

移动的断言不是"没报错"，而是"按住右键若干帧后 x 变大了"。计分的断言不是"代码里有 add_score"，而是"触发一次得分后 `score` 命令返回 1"。

## 第五步：接受验收契约

工程里有 `res://.agent/acceptance.json` 时，它是唯一标准：开工 `project.acceptance action=read` 把它抄下来，收尾 `action=check`。契约里的命令名必须逐字照抄，自己起名会被 `playtest.run` 的预检直接拒掉。命令注册的样板代码可以用 `project.acceptance_scaffold write=true autoload=true` 生成，比手写可靠。

## 常见返工点

- 主场景写成 `res://Main.tscn`、文件是 `main.tscn`：Linux 验收机大小写敏感，而且不报错，只是开不了。
- `CollisionShape2D` 建了没给 `shape`：物理永远不碰撞，也不报错。建完 `scene.query include_properties=true` 看一眼。
- 输入动作建在 `project.godot` 里，脚本用了别的名字：`Input.is_action_pressed()` 静默返回 false。
- 先写上千行再跑：报错行号在文件末尾，改动成本高十倍。
- 拿 `engine.call` / `runtime.script` 当验收证据：它们证明"调用成功"，不证明"游戏能玩"。验收只认 `playtest.run` 与 `runtime.*`。

## 什么时候算完成

- `playtest.run` 带 `ready_marker` 成功，且至少一条 `expect` 断言通过
- 主场景在 `project.query` 里读得出来，文件真实存在
- 关掉编辑器重开项目，直接 F5 就能玩：节点都在场景里，不依赖某次运行留下的状态