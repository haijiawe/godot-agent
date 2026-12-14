---
name: save-and-persistence
title: 存档：写在哪、写成什么、怎么证明读得回来
summary: user:// 的边界、原子写与版本字段、以及"存档"必须用往返测试而不是看文件存在来验收
when: 要做存档/读档、保存进度与设置、迁移旧存档，或者修"存档丢了/读档崩了/覆盖了别人的档"时
roles: [godot, program-lead, server, qa, engine-dev]
tools: [workspace.read, workspace.write, workspace.apply_patch, workspace.search, playtest.run, runtime.command, runtime.object, logs.query, project.setting, project.acceptance]
see: [gdscript-authoring, runtime-verification, ship-and-export]
---

## 只有 user:// 能写

- `user://` 在导出后是真实的用户目录（Windows 下 `%APPDATA%\<项目名>\`），**唯一可写**。
- `res://` 导出后在 PCK 里，只读；拿它当存档目录，编辑器里能跑、导出后必崩。
- 想放在用户可见的位置（比如"我的文档"）要显式取 `OS.get_system_dir()`，并且自己处理权限失败。

`project.setting key="application/config/name"` 决定了 `user://` 的目录名。改项目名 = 所有老存档找不到，这是最常见的"更新后存档没了"。

## 三个格式，按用途选

| 格式 | 适合 | 注意 |
| --- | --- | --- |
| `ConfigFile` | 设置、键值型进度 | 人可读、能分节；不支持嵌套太深 |
| JSON | 结构化进度、可调试 | 数字全是 float，读回来要 `int()` 转；`null` 与缺字段要分开处理 |
| `ResourceSaver` + 自定义 `Resource` | 大量数据、要 Inspector 编辑 | 反序列化会执行 `_set`，**不要读不可信来源**；导出时要确认自定义类型已注册 |

存档不该存的东西：节点引用、`ObjectID`、`RID`、绝对路径。存 id/路径，读档时按名字重新解析。

## 原子写是必须的

直接 `FileAccess.open(path, WRITE)` 再写，进程中途被杀就是一个半截文件——玩家下次启动读档崩，而且原始档已经被覆盖。

```gdscript
func save_json(path: String, data: Dictionary) -> bool:
	var tmp := path + ".tmp"
	var f := FileAccess.open(tmp, FileAccess.WRITE)
	if f == null:
		push_error("save open failed: %s" % error_string(FileAccess.get_open_error()))
		return false
	f.store_string(JSON.stringify(data, "\t"))
	f.close()
	# 先删旧档再改名：Windows 上 rename 到已存在文件会失败。
	if FileAccess.file_exists(path):
		DirAccess.remove_absolute(path)
	return DirAccess.rename_absolute(tmp, path) == OK
```

读档要有兜底：解析失败 → 试 `.bak` → 都没有则用默认档并**告诉玩家**，不要静默重建（静默重建会让"存档丢了"变成"进度莫名清零"）。

## 版本字段与迁移

每个存档第一层就放 `{"version": 3, "...": ...}`。读的时候按版本走迁移函数，而不是写一堆 `if data.has(...)` 散在各处：

```gdscript
const SAVE_VERSION := 3

func migrate(data: Dictionary) -> Dictionary:
	var v := int(data.get("version", 1))
	if v < 2:
		data["coins"] = int(data.get("gold", 0))
	if v < 3:
		data["settings"] = data.get("options", {})
	data["version"] = SAVE_VERSION
	return data
```

- 只往前迁，不写降级：老版本客户端读到新档要明确拒绝（并保留原文件），不要"尽力解析"。
- 每次加字段都升版本号，即使有默认值——否则以后没法判断这份档是"旧版没有这个字段"还是"玩家把它删了"。

## 什么时候写

- **别每帧写**。用一个脏标记 + 定时（比如 5 秒）+ 关键节点（过关、买道具、退出）落盘。
- `NOTIFICATION_WM_CLOSE_REQUEST` 里写最后一次，并 `get_tree().set_auto_accept_quit(false)` 保证来得及。
- 多个存档槽就分文件（`user://saves/slot_%d.json`），不要把多个槽塞进一个文件——一个槽写坏会带走全部。
- 同一份档被两个进程同时写（编辑器跑测试 + 游戏在跑）会互相覆盖；写之前拿一个 `user://saves/.lock`，写完删掉。

## 加密不是防作弊

`FileAccess.open_encrypted_with_pass(path, mode, password)` 能让玩家不能直接改档，但：

- 密码写在 `res://` 的脚本里，导出后能被扒出来。它挡的是"随手改文本"，不是"有心破解"。
- 真要防作弊，判定放服务器，本地档只存不可信缓存。
- 加密后文件不再是 JSON 文本，调试成本上升；上线前再开，开发期用明文。

## 怎么验收

"文件存在"不是验收。往返才是：

```
playtest.run scene="res://scenes/main.tscn" ready_marker="BOOT_OK" steps=[
  {"type":"command","command":"save_probe","args":{"slot":0},"expect":{"saved":true}},
  {"type":"command","command":"reset_state","expect":{"coins":0}},
  {"type":"command","command":"load_probe","args":{"slot":0},"expect":{"coins":7,"level":2}}
]
```

游戏里注册的命令要真的走一次"写盘 → 清内存 → 读盘"，而不是读同一个字典。再加一条坏档用例：写一个 `{` 开头的半截文件，`load_probe` 应返回 `{"ok":false,"recovered":true}`。

清场：测试前后删掉 `user://saves/`，否则上一次的档会让断言假通过。`user://` 路径在 headless 测试进程与游戏进程之间是共享的，别假设它们是隔离环境。

## 与设置分开

设置（音量、键位、语言）与进度用两份文件。玩家"重置进度"不该把键位一起清掉，"恢复默认设置"也不该死档。设置里的键位映射用 `InputMap` 的 action 名，不要存 scancode 数字——键盘布局一变就全错。