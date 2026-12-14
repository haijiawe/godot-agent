---
name: engine-introspection
title: 反射调用引擎 API 的边界
summary: classdb / object / call / expression 各能做什么、什么时候必须停下来换更强的工具
when: 不确定某个类有没有这个方法、要读一个没人包装的系统状态、或者现有工具表达不了某个引擎能力时
roles: [engine-dev, performance, godot]
tools: [engine.classdb, engine.object, engine.call, engine.static, engine.expression, engine.info, engine.monitor, engine.settings, resource.query, engine.render]
see: [runtime-verification, gdscript-authoring]
---

## 这是逃生口，不是主路

`engine.*` 能碰到引擎里几乎所有东西，正因为如此它也是最容易给出"假成功"的地方：一个调用返回 ok，只能说明"这个方法存在、参数类型对、执行没抛错"，不能说明游戏里那件事发生了。

所以定位是**探测与取证**：确认签名、读一个只读状态、验证一个假设。凡是本仓库有专用工具的（场景、资源、脚本、UI、动画、瓦片、导出、运行时），都用专用工具，因为它带着校验、撤销和回读。

## classdb：先问有没有

```
engine.classdb action=describe class="CharacterBody2D" include_inherited=true
engine.classdb action=list query="Shape" instantiable_only=true limit=40
```

返回方法、属性、信号、常量、枚举。三件事必须查：

- 方法名与参数个数（Godot 4 把很多 `xxx()` 改成了属性，比如 `get_position` → `position`）
- 属性是否 `PROPERTY_USAGE_READ_ONLY`：只读属性用 `set` 会被拒
- `instantiable_only`：抽象类不能 `create`

## object：句柄、四种来源、六个动作

```
engine.object action=create class="RectangleShape2D" properties={"size":"Vector2(32, 16)"}
engine.object action=attach kind=node path="/root/Main/Player/Body" handle=3
engine.object action=set handle=3 names=["disabled"] properties={"disabled":true}
engine.object action=get handle=3 names=["shape","one_way_collision"]
engine.object action=call handle=3 method="get_rid" args=[]
engine.object action=inspect handle=3
engine.object action=list
engine.object action=release handle=3
```

- `kind`：`node`（场景节点）、`resource`（资源）、`editor`（编辑器对象）、`singleton`（引擎单例，如 `RenderingServer`）、`auto`（先按节点再按资源找）。
- `path` 与 `name` 能替代 `handle`：给了 path 会先解析再调用，适合一次性读。
- 句柄要 `release`。长期不释放=对象泄漏，`action=list` 能看到当前持有的数量。
- `properties` 与 `names` 别混：写用 `properties`（字典），读用 `names`（数组）。

## call / static / expression 三者的分工

| 工具 | 什么时候用 | 限制 |
| --- | --- | --- |
| `engine.call` | 实例方法，且不需要先建持久对象 | 一次调用，实例用完即弃 |
| `engine.static` | 类级静态方法（`Geometry2D`、`ResourceUID`、`ClassDB`） | 不实例化，传参按签名 |
| `engine.expression` | 一行 GDScript 表达式能表达的组合（`Variant` 内建、全局函数、多步运算） | 单表达式，不能写语句块；不要拿它当脚本执行器 |

遇到"要写循环、要 if、要创建多个对象"的需求，说明该写一个 `.gd` 用 `script.run` / `runtime.script`，而不是把 `engine.expression` 硬凑成脚本。

## 三个高频真实场景

**确认一个信号的名字与参数**：`engine.classdb action=describe class="Area2D" include_methods=false include_signals=true`。写错信号名在运行时才报，先查便宜得多。

**读系统状态**：`engine.info section=render` 拿渲染后端、`engine.monitor names=["time/fps","raster/total_draw_calls"]` 拿性能计数器。这些都是只读、便宜、可反复调。

**改一个没被工具覆盖的设置**：`engine.settings action=get scope=project key="physics/2d/default_gravity"` 先读，再 `action=set`。`scope=project` 改的是 `project.godot`，`scope=editor` 改的是编辑器偏好——**改编辑器偏好会影响用户的编辑器**，不是任务需要就不要动。

## 什么时候必须停

- 想在游戏进程里验证行为 → 换 `playtest.run` / `runtime.*`。`engine.*` 活在编辑器进程，碰不到真实的游戏帧。
- 想改场景结构 → 换 `scene.mutate`。用 `engine.object` 直接 `set` 节点属性绕过了 UndoRedo，用户按 Ctrl+Z 会得到半截状态。
- 想改资源文件 → 换 `resource.mutate` + `resource.save`，它处理导入与依赖。
- 想跑一段逻辑 → 写脚本。`engine.expression` 只适合单表达式。

## 取证纪律

用 `engine.*` 得到的结论必须在回复里标明来源（"通过 engine.classdb 读到 CharacterBody2D 没有 move_and_slide 以外的位移方法"），并且不能把它当作功能完成的证据。一个只由 `engine.*` 证明的交付，等于没有验收。