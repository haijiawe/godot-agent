---
name: runtime-verification
title: 用 playtest 证明游戏真的能玩
summary: 断言的写法、等待的正确姿势，以及为什么 engine.call 不能当验收证据
when: 要验证一个玩法是否生效、复现一个只在运行时出现的问题、或者准备收尾交付时
roles: [qa, godot, orchestrator]
tools: [playtest.run, runtime.run, runtime.wait, runtime.command, runtime.object, runtime.input, runtime.capture, runtime.stats, runtime.scene, runtime.script, logs.query, project.acceptance]
see: [game-skeleton, gdscript-authoring, ship-and-export]
---

## 验收的定义

"没报错"不是验收，"调用返回 ok"也不是。验收是**一句可以被证明为假的话**：按住右键 30 帧后玩家 x 坐标变大；吃掉金币后 `score` 从 0 变 1；血量归零后场景切到 `game_over`。写不出这句断言，说明这个功能还不算做完。

## playtest.run 的形状

一个 run 只做一件事：启动游戏 → 按顺序执行 `steps` → 收集每条 `command` 的返回值与断言结果 → 关掉进程。

```
playtest.run scene="res://main.tscn" ready_marker="BOOT_OK" timeout_ms=15000 steps=[
  {"type":"wait","mode":"frames","frames":10,"label":"settle"},
  {"type":"command","command":"player_state","expect":{"alive":true},"label":"spawned"},
  {"type":"input","kind":"action","action":"move_right","pressed":true},
  {"type":"wait","mode":"milliseconds","milliseconds":600},
  {"type":"input","kind":"action","action":"move_right","pressed":false},
  {"type":"command","command":"player_state","expect":{"moved_right":true},"label":"moved"},
  {"type":"capture","save_to":"user://shots/after_move.png"}
]
```

步骤类型只有五种：`wait`、`input`、`capture`、`command`、`step`。`command` 后面可以跟 `expect`（一个字典，逐 key 比对命令返回值）。

## 断言要断在状态上

`expect` 比较的是**命令返回的业务字段**，不是传输包装。所以要让游戏注册一个只回答问题的命令（比如返回 `{"alive":true,"score":0,"x":120.0}`），而不是让测试去解析日志。

- 能断言数字就断言数字，别断言 `"ok"`。
- 时间相关的东西（移动距离、下落位置）不要断言精确值，用 `moved_right` 这类由游戏自己算出的布尔，或者给一个范围字段。
- 一条 run 里放 3–8 条 command 断言比较合适；128 步是上限，塞满会让失败定位变难。

## 等待的四种姿势

| 想等什么 | 用什么 | 注意 |
| --- | --- | --- |
| 固定若干帧 | `{"type":"wait","mode":"frames","frames":N}` | 物理相关用帧，别用毫秒 |
| 固定时长 | `{"type":"wait","mode":"milliseconds","milliseconds":N}` | 动画、冷却用毫秒 |
| 某个命令变成某值 | `runtime.wait mode=command command=... expected={...}` | 有 `timeout_ms` 上限，别设成 0 |
| 某个节点属性变化 | `runtime.wait mode=property path=... property=... expected=...` | 属性名要真实存在于该节点 |

`ready_marker` 优先于 sleep：让游戏在 `_ready` 末尾打印一个标记，等标记比等 3 秒可靠，而且机器慢的时候不会假失败。

## 在已启动的游戏上继续操作

`playtest.run` 一次跑完就结束。要交互式调试，用 `runtime.run action=start` 拿 `run_id`，然后：

```
runtime.command run_id=... action=call command=player_state
runtime.object run_id=... action=get path="/root/Main/Player" names=["position","velocity"]
runtime.input run_id=... kind=action action=jump pressed=true
runtime.stats run_id=... action=snapshot
runtime.capture run_id=... save_to="user://shots/x.png"
runtime.run action=stop run_id=...
```

`runtime.object` 能读写活着的节点属性，是排查"变量到底变成了什么"的最短路径。`runtime.stats frames=N` 能给最近 N 帧的聚合（帧时间、draw call、物理），怀疑卡顿时先看它而不是猜。

## engine.call 为什么不行

`engine.call` / `engine.static` / `engine.expression` 在**编辑器进程**里调一个类，能证明"这个方法存在、这么调不报错"，但：

- 它不在游戏进程里，碰不到真实的场景树和物理帧
- 它不会触发 `_process`、信号、场景切换
- 它最容易给出"看起来很成功"的结果，从而掩盖真正的 bug

所以它们是调试逃生口：只用来确认 API 签名、读一个只读常量。验收证据只认 `playtest.run` 与 `runtime.*`。

## 失败怎么读

`playtest.run` 失败时返回里会有失败步骤的 index、label、实际值与期望值。三种典型：

- **`not_running` / 等不到 ready_marker**：脚本 `_ready` 就报错了。去 `logs.query level=error` 看第一现场。
- **`playtest command expectation failed at <key>`**：功能真的没生效。先 `runtime.object` 读相关节点属性，确认是"没被驱动"还是"驱动了但算错"。
- **命令不存在**：命令没注册，或者注册在另一个 autoload 上。`project.acceptance_scaffold` 能生成注册全部契约命令的样板。

## 收尾门

有 `res://.agent/acceptance.json` 时，收尾前必须 `project.acceptance action=check`，未过项会把清单发回来继续修；这一轮不会带着红的验收结束。团队任务里，收尾门还会检查这次会话有没有一次成功的 `playtest`，只交文件不算完成。