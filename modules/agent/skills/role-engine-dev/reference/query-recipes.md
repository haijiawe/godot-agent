# 查询配方（引擎 / 渲染）

四个工具的边界差别很大，选错了不会报错，只会给你一个看起来对的错答案。

## 1. `engine.classdb`：**声明**层面的真相

| action | 回答 | 典型用法 |
| --- | --- | --- |
| `list` | 有哪些类 | `query="CharacterBody"` 找候选 |
| `class` | 某个类的完整签名：方法、属性、信号、默认值 | 确认方法名与参数 |
| `method` | 单个方法的签名与参数名 | 改调用前核对 |

- `include_inherited=true` 是默认：查 `Node2D` 会带 `CanvasItem` 与 `Node` 的成员，这是对的；
- `instantiable_only=true` 只留能 `new()` 的类，找“该用哪个节点”时有用；
- 查不到就是查不到——不要用“我记得 SDK 里有”去补。

## 2. `engine.object`：**运行时对象**的现状

`action` 决定做什么（`get` / `set` / `call` / `inspect` / `list` / `create` / `attach` / `release`），`kind` 决定寻址方式：

- `kind=auto`：`res://` 路径按资源解析，其他路径按节点解析；
- `kind=singleton`（`editor`/`singleton` 一类）用来问引擎单例的状态（`Engine`、`OS`、`Performance`）；
- 有 `handle` 时可以直接用句柄，省掉重复寻址。

原则：**只读先看 `inspect`**，确认类型与属性名，再 `get`/`set`。直接 `set` 猜属性名，错的名字会被静静忽略。

## 3. `engine.call`：静态调用（不经过实例）

需要 `class` + `method` + `args`，可选 `properties` 作用于实例。适合：

- 调静态工具方法（`ResourceLoader.exists`、`ClassDB.class_exists`）；
- 调不需要场景树的类方法。

不适合：依赖运行中状态的调用——那属于 `playtest.run` 的领域，用 `engine.call` 拿到的是**编辑器侧**的世界，不是玩家那一帧。

## 4. `engine.expression`：一次性表达式

要算一个复合表达式（`get_viewport().get_visible_rect().size.x`）时用，比串三次 `get` 省事。表达式里不要有副作用（不要靠它改状态），否则失败无法回滚。

## 5. 判定顺序（遇到“这个方法存在吗”）

1. `engine.classdb action=method` —— 签名在不在，参数叫什么；
2. `engine.classdb action=class` —— 继承链上有没有同名成员；
3. `workspace.search` —— 本仓库里有没有人用过，用的什么参数；
4. `engine.object action=inspect` —— 这个实例上到底有没有这个属性/方法；
5. 最后才 `engine.call`。

跳步的代价是“调用没报错但什么都没发生”。

## 6. 性能侧的两个查询

- `engine.monitor`：`Performance` 全部监视器与当前值，判断“引擎自己报什么”；
- `engine.info`：一次取 Engine/OS/显示/音频/渲染/时间六组快照；比在多个工具之间跳来跳去省 step。

两者都不做采样聚合：要曲线就到 `runtime.stats`（`frames=1..240` 给逐帧聚合），那才是“玩家那一帧”的数字。

## 7. 常见误判

- **拿 `engine.classdb` 当文档**：它只有签名，没有“该不该这么用”。语义去 `skill.load name=godot-docs`。
- **拿 `engine.object` 的 `get` 当游戏状态**：编辑器侧对象与运行中的游戏是两个世界。
- **拿 `engine.call` 证明玩法生效**：同上，这条在 QA 那边是红线。
- **在 `engine.expression` 里写循环**：它是表达式，不是脚本，卡住的是编辑器主线程。