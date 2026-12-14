---
name: scene-authoring
title: 场景结构与 scene.mutate
summary: 建什么节点、按什么顺序建、一次批量怎么排，以及为什么不要手改 .tscn
when: 要在已打开的场景里增删节点、实例化子场景、改属性、连信号、加组时
roles: [designer, level, godot, tech-art]
tools: [scene.list, scene.query, scene.create, scene.open, scene.mutate, scene.save, scene.signal, editor.undo, resource.references]
see: [game-skeleton, ui-layout-and-theme, gdscript-authoring]
---

## 场景是给用户看的接口

`.tscn` 不是打包格式，是用户在编辑器里唯一能看见、能改、能调的结构。判断标准很简单：**如果用户打开工程后想调这个物体的位置、大小、颜色、层级，它就必须是场景里的具名节点**。塞进 `_ready()` 里 `add_child` 的东西用户看不见，也就改不了手感。

反过来，数量由玩法决定的（子弹、粒子、掉落物、刷出来的敌人）应该在运行时实例化，否则场景里会有一万个节点。

## 动手之前先看

```
scene.list limit=50
scene.query scene_path="res://main.tscn" depth=3 include_properties=true include_connections=true
```

`scene.query` 不给 `scene_path` 时读的是**当前打开的场景**；给了就读磁盘上的场景文件。先看清现有节点名和层级再动手：`scene.mutate` 的 `parent` 是节点路径，写错了会直接报 `node not found`，不会猜你想指哪个。

## 六个操作，够用了

`scene.mutate` 的 `operations` 数组按顺序执行，整批作为一个撤销单元。规范操作名是这六个：

| op | 关键字段 | 用途 |
| --- | --- | --- |
| `create` | `parent` `type` 或 `scene_path`、`name`、`properties`、`groups` | 新建节点或实例化子场景 |
| `set` | `node`、`properties` | 改已有节点的属性（可多个） |
| `delete` | `node` | 删节点及其子树 |
| `duplicate` | `node`、可选 `parent` `name` | 复制子树 |
| `reparent` | `node`、`parent`、可选 `keep_global_transform` | 换父节点 |
| `connect` | `node`、`target`、`signal`、`method` | 连信号 |
| `group` | `node`、`groups` | 加/减组 |

别名（`operation`/`action`、`parent_path`、`node_path`、`props`/`values`、`property`+`value`）会被规范化，但**写规范名**能减少一次误解的机会。

## 批量怎么排

一个典型的建场景批次：

```
scene.mutate scene_path="res://main.tscn" operations=[
  {"op":"create","parent":".","type":"Node2D","name":"World"},
  {"op":"create","parent":"World","type":"TileMapLayer","name":"Ground"},
  {"op":"create","parent":".","type":"CanvasLayer","name":"HUD"},
  {"op":"create","parent":"HUD","type":"Label","name":"Score","properties":{"text":"0"}},
  {"op":"create","parent":".","type":"CharacterBody2D","name":"Player","properties":{"position":"Vector2(200, 400)"},"groups":["player"]},
  {"op":"create","parent":"Player","type":"CollisionShape2D","name":"Shape"},
  {"op":"create","parent":"Player","type":"Sprite2D","name":"Art","properties":{"texture":"res://art/player.png"}},
  {"op":"connect","node":"Player","signal":"died","target":".","method":"_on_player_died"}
]
```

三条硬规则：

- **父节点必须先存在**：同一批里先建 `Player` 再建它的子节点是合法的；反过来不行。
- **不要在同一批里既改父节点又改它的子树**：会报 `operations overlap`，拆成两次。
- **信号必须真的存在**：`connect` 会校验源节点有该信号、目标节点有该方法、签名能对上。方法要先写进脚本并挂上，否则报 `method is not declared`。

## 属性的写法

值按属性类型强制转换，所以数字可以写字符串，向量写成 `"Vector2(640, 360)"`，颜色写 `"#ff8800"` 或 `"Color(1, 0.5, 0)"`，资源写 `res://` 路径。写错的属性名会报 `property not found`，不会静默丢弃——这是好事，说明你拼错了。

一个真实的坑：`CollisionShape2D` 建出来 `shape` 是空的，物理完全不工作且不报错。建完立刻 `set` 一个 `CircleShape2D`/`RectangleShape2D` 资源，或者用 `resource.mutate action=create type="RectangleShape2D"` 建好再挂。

## 不要手改 .tscn

文本场景里有 `[node name=... parent=...]`、`owner`、`instance=ExtResource(...)`、`uid://` 引用和节点顺序。手改很容易踩：

- 新节点忘了 `owner`，保存后不在场景里（`scene.mutate` 会自动 `set_owner`）。
- 实例化场景内部的节点被改了，但它是只读的实例覆盖，重开就还原。
- `uid://` 与路径不同步，资源被当成丢了。

`scene.mutate` 走的是编辑器同一条路（UndoRedo + owner + 实例状态），所以它表达得了的就不要手写文本。确实表达不了（比如要给整个子场景批量换脚本），先看 `resource.*` 有没有更合适的工具，再考虑文本。

## 保存与撤销

- `scene.save` 保存当前编辑场景；`.tscn` 保存会先进审阅覆盖层，用户确认后才落盘。想直接落盘用 `path` + `overwrite=true`。
- 一批操作整体失败时不会留下半个场景——失败的批次是原子的。
- 改错了用 `editor.undo mode=undo steps=1 agent_only=true` 只撤销 agent 自己的操作，不要连带撤掉用户刚做的东西。

## 验收

改完场景必须回读，不能只看工具返回 `ok`：

```
scene.query scene_path="res://main.tscn" depth=4 include_properties=true
```

要确认三件事：节点在、父节点对、关键属性是你要的值。视觉结果再补一次 `playtest.run` + `runtime.capture`，节点存在不等于画面对。