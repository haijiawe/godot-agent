---
name: gdscript-authoring
title: GDScript 写对的顺序
summary: 先让静态诊断干净，再让脚本跑起来，最后才谈手感；含 Godot 4 里最常见的几处静默失败
when: 要新建或大改 .gd 文件、脚本报错、脚本挂上了却不执行、或者符号改名时
roles: [godot, program-lead, combat, server]
tools: [workspace.read, workspace.write, workspace.apply_patch, workspace.diagnostics, workspace.search, workspace.symbols, script.run, runtime.script, logs.query]
see: [game-skeleton, runtime-verification]
---

## 三步，不要合并

写完脚本直接跑游戏，出问题时会同时面对四个可能：语法错、类型推断错、节点路径错、逻辑错。所以分三步：

1. `workspace.diagnostics paths=["res://player.gd"]` —— 语法与静态诊断
2. `script.run path="res://player.gd" method="..."` —— 在编辑器进程里真实实例化并调用一个方法
3. `playtest.run` —— 在真实游戏进程里验证行为

第 1 步不过，2、3 不用做。第 2 步能过、第 3 步不过，问题在场景接线或运行时状态，不在语法。

## 写法

新建文件用 `workspace.write path=... content=...` 整文件写入；改既有文件用 `workspace.apply_patch`（统一 diff 或 `*** Begin Patch` 块，hunk 没有行号会按上下文行锚定）。同一个文件读 1–2 次就该动手，`apply_patch` 连续失败就整文件重写，不要换着 offset 反复读。

Godot 4 的语法要点，写错就是编译期错误：

- 类型注解在变量后：`var speed: float = 220.0`，返回类型 `func _ready() -> void:`
- 信号声明 `signal died(who: Node)`，发射 `died.emit(self)`，`emit_signal("died")` 仍可用但不明示参数
- `@onready var label: Label = $HUD/Score` 在 `_ready` 之前解析，节点路径写错会在运行时第一帧炸
- `@export var speed := 200.0` 拖到检查器里能改；纯运行时用的不要 `@export`
- 协程用 `await get_tree().create_timer(0.5).timeout`
- `class_name` 全局唯一，两个脚本同名会让整个项目编译失败

## 四处静默失败

这四件事的共同点是**不报错**，所以只能靠回读发现：

1. **节点路径**：`$HUD/Score` 写错不会在写代码时报，`@onready` 解析时炸在 `_ready`。用 `scene.query` 抄真实路径，不要照记忆写。
2. **输入动作名**：`Input.is_action_pressed("move_left")` 里名字不存在时返回 false，玩家就是不动。用 `project.input action=list` 对照。
3. **信号名与签名**：`connect` 时工具会校验，但脚本内 `obj.signal_name.connect(fn)` 写错只在运行时才知道。改完用 `workspace.search query="signal " mode=text` 对一遍声明。
4. **类型推断**：`var x := some_variant_call()` 拿到的是 Variant，后续调用会退化成运行时查表；该写类型的地方写类型。

## 改名字要走工具

`script.rename_symbol old=... new=... paths=[...]` 先 `dry_run`，它会在整个项目里找出所有 `.gd` 引用并给出改动清单，确认后再落盘并支持回滚。手改容易漏掉字符串形式的引用（`emit_signal("died")`、`get_node("HUD/Score")`）。

## 脚本与节点的连接

- 挂脚本：`scene.mutate` 的 `set` 或 `create` 里 `properties={"script":"res://x.gd"}`。路径不存在会被拒绝，不会静默挂空。
- 脚本里的 `$Path` 是相对**脚本所在节点**的，不是相对场景根。把脚本挂错层，所有相对路径都会失效——这算常见事故，不算奇怪 bug。
- 需要跨场景拿到稳定的东西，用组（`groups`）或 `@export` 引用，不要写跨场景的绝对路径 `$"/root/Main/..."`。

## 调试顺序

脚本在游戏里不工作时，按这个顺序查，成本从低到高：

1. `logs.query level=error` —— 有没有第一现场报错
2. `runtime.script path="res://x.gd" method="..."` —— 单独调一个方法，看它自己是否正常
3. `runtime.object action=inspect path="/root/Main/Player"` —— 节点在不在、属性对不对
4. `runtime.stats action=snapshot` —— 如果怀疑卡在物理或渲染
5. `debug.control` 设断点、读栈 —— 上面都给不出答案时

## 不要做的事

- 不要在 `_ready()` 里用 `add_child` 造本该是场景节点的固定物体。
- 不要用 `print` 当断言：`printerr` 也不会让测试失败，只有 `playtest.run` 的 `expect` 会。
- 不要在脚本里硬编码绝对路径（`res://` 全局路径），换目录就断。
- 不要为了"让它能跑"把方法体清空：那会让验收通过但游戏是空的，属于伪造证据。