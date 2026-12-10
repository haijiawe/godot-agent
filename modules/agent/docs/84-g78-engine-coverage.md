# G78：引擎能力覆盖审计与三处硬缺口

> 问题：工具面到 98 个后，还有哪些引擎能力 agent 实际上够不到？
> 结论：真正的“语义缺口”只剩三处——`InputMap`、autoload、场景持久信号图；
> 物理射线与导航寻路也只有“列对象/烘焙”，没有查询入口。G78 一次补齐这五项，
> 工具面从 98 推到 **100 个 / 12 能力位**（两处新增工具、三处扩参数），
> `tests/g76_tools.py` 从 103 项扩到 **140 项 0 失败**。

## 1. 审计口径

不是“每个 ClassDB 类都要一个专用工具”。判断标准是：

1. 用户工作流里有没有这一步；
2. 现有通用导轨能不能可靠完成；
3. 失败时 agent 能不能自己发现并纠正。

通用导轨已经覆盖很宽：

- 任意可实例化 `Node`：`scene.mutate` 的 `create`；
- 任意 `Resource` / 普通对象：`resource.mutate create` + `resource.query/save`；
- 任意对象属性：`resource.mutate set`、`scene.mutate set`、`engine.object set`；
- 任意编辑器单例：`engine.object attach singleton`（editor-only）；
- 任意 ClassDB 方法：`engine.call`（T3，实例化后调用一次）。

所以“没专用工具”不等于“够不到”。本轮只补通用导轨也绕不过去的硬缺口。

## 2. 本轮新增与扩展

| 工具 | 档位 / 能力位 | 作用 |
|---|---|---|
| `project.input` | T2 / `editor.control` / editor-only / dry-run | 列、读、写、删 InputMap 动作；支持 key / mouse / joypad 按钮与轴；`merge` 追加事件，`deadzone` 保留或覆盖；`save` 写回 `project.godot` |
| `project.autoload` | T2 / `editor.control` / editor-only / dry-run | 列、读、注册、删除 autoload；只接受已存在的 `res://` `.gd`/`.tscn`；`enabled` 控制 `*` 前缀；`save` 持久化 |
| `scene.query` | T1 / `scene.read` / 新参数 `include_connections` | 编辑场景返回持久信号连接图；PackedScene 走 `SceneState` 返回 `/root/...` 目标路径 |
| `physics.query` | T1 / `scene.read` / 新 `action=ray` | 在编辑场景的 2D/3D 物理空间投射射线；返回命中点、法线、collider 路径/类、shape；支持 mask、排除节点、区域与 inside |
| `navigation.query` | T1 / `scene.read` / 新 `action=path` | 在已烘焙的 2D/3D 导航图上查询路径；返回点列、`point_count`、`reached`；可指定 region/agent、优化与导航层 |

设计要点：

- `project.input` 同时写 `InputMap` 单例与 `ProjectSettings` 的 `input/<action>`，避免“运行时生效、
  重启丢失”；事件对象用引擎 `InputEventKey/MouseButton/JoypadButton/JoypadMotion`。
- `project.autoload` 只写 `autoload/<Name>`，不替用户创建脚本/场景；路径不存在直接拒绝，
  防止写进一个永远加载失败的单例。
- `scene.query include_connections` 对编辑场景只收 `Object::CONNECT_PERSIST`。不过滤时会把
  编辑器自身的 `script_changed/tree_exited` 等 90 多条临时连接全部倒出来。
- `physics.query action=ray` 直接走 `PhysicsDirectSpaceState2D/3D::intersect_ray`，不经过
  游戏进程；因此编辑器里选中的场景也能做命中测试。
- `navigation.query action=path` 先 `sync()`，再在必要时 `map_set_active(true)` 与
  `map_force_update()`，否则编辑器里刚烘焙的导航图会返回空路径。
- 两个新查询都是只读，但参数错误会明确返回 `invalid_params`，不会静默给空数组。

## 3. 覆盖矩阵（按用户工作流）

| 区域 | 入口 |
|---|---|
| 场景/节点/信号 | `scene.query`（树、属性、句柄、连接）、`scene.mutate`（增删改、组、实例、连接）、`scene.batch`、`scene.open/save` |
| 资源/导入/引用 | `resource.query/mutate/save/release/import/import_settings/import_status/references/relocate/delete` |
| 代码/脚本/测试 | `workspace.read/symbols/search/apply_patch/diagnostics`、`script.run/rename_symbol/format`、`test.run` |
| 编辑器 UI/视口 | `editor.open/selection/undo/ui_query/ui_edit/ui_act/view`；任意编辑器单例走 `engine.object attach singleton` |
| 工程配置 | `project.query/create/plugin/input/autoload`、`engine.settings`、`export.preset/run` |
| 输入 | `project.input`（工程映射）+ `runtime.input`（运行中按键/鼠标/手柄/拖拽） |
| 2D | `tilemap.*`、`gridmap.*`、`physics.*`（含 2D 射线）、`navigation.*`（含 2D 寻路）、`particles.*`、`theme.*` |
| 3D | `world.*`（Environment/Light3D）、`physics.*`（含 3D 射线）、`navigation.*`（含 3D 寻路）、`particles.*` |
| 动画 | `animation.query/mutate/tree_query/tree/tree_graph/playback` |
| 音频 | `audio.query/mutate/layout/playback` |
| UI/主题/本地化 | `theme.*`、`localization.*` |
| 调试/性能/日志 | `debug.state/control`、`runtime.profile`、`logs.query/file/clear` |
| 运行中游戏 | `runtime.run/input/capture/time/step/scene/command/object/ui/pick/wait/stats/profile` |
| 版本/任务/进程 | `git.*`、`task.*`、`engine.quit/relaunch` |
| 反射兜底 | `engine.classdb`（只读发现）、`engine.call`（实例化调用）、`engine.object`（持久对象/单例） |

## 4. 仍然没有专用入口的部分

这些不是“漏了一个工具”，而是当前产品安全边界或成本决定的：

| 区域 | 现状 | 可用替代 |
|---|---|---|
| `PhysicsServer2D/3D` 的形状/点查询、`cast_motion` | 只有射线；没有形状扫描、点查询、运动碰撞 | 射线够做拾取/视线；复杂形状查询需要新增 `physics.query` 子动作 |
| `RenderingServer` / `NavigationServer` 的任意方法 | 不暴露原始单例调用；`engine.object attach singleton` 只限编辑器单例 | 渲染走 `engine.render`、导航走 `navigation.*`；其余需按需求做窄工具 |
| TileSet / MeshLibrary 深度编辑（建图集、源、图块） | 只能查询；没有专用写工具 | `resource.mutate` + `engine.object` 可做部分属性和方法，但“从零建图集”仍不顺手 |
| XR / 多人网络 | 没有专用域 | 通用节点/资源/属性工具可搭基础对象；没有同步、RPC、XR 会话语义 |
| 编辑器文件系统批量操作 | `resource.import/import_settings/relocate/delete` 覆盖导入、改名、删除 | 没有目录树扫描/批量移动的 EditorFileSystem 入口 |
| 导出二进制 | `export.run` 已实现 | 本机无导出模板，真实导出尚未在本机验收 |

“每一个地方”如果按字面理解成每个 ClassDB 方法都开一个工具，会把工具面变成不安全的反射壳；
当前口径是：**主要工作流有语义工具，长尾对象有通用导轨，服务器单例与深度编辑器内部 API
保持窄口**。

> G79 已把上表前五行补成可验证入口（物理 point/shape/cast_motion、服务器单例白名单、
> TileSet/MeshLibrary、目录树/批量文件、XR/多人只读统计），导出仍受本机无模板限制。
> 见 [85-g79-remaining-gaps.md](85-g79-remaining-gaps.md)。

## 5. 验收

`tests/g76_tools.py` 在真引擎上 **140 项 0 失败**（`%TEMP%\g78-g76test-9.log`）：

- `project.input`：列动作、dry-run 不改、创建、回读、键名保留、写回 `project.godot`、
  `merge` 追加、删除、删除后缺失；
- `project.autoload`：dry-run、注册、回读、持久化、非法路径拒绝、删除；
- `scene.query`：真实连接、信号名/目标、保存后 PackedScene 连接、目标路径映射；
- `navigation.query action=path`：3D 烘焙后返回至少 2 个点并到达目标；切到 2D 场景后同样返回路径并到达目标；
- `physics.query action=ray`：3D 命中 `/root/Main/Body`，命中点 z≈1；2D 命中 `/root/Main2D/Body`，命中点 y≈1；
- 2D/3D 查询共用同一入口，`dimension` 大小写归一化，非法值明确 `invalid_params`；节点路径统一为逻辑路径
  `/root/<场景根>/...`，不再回编辑器内部 `@EditorNode@...` 路径。

回归：G1 83/0（危险档 102，含夹具 2 个探针工具）、G2 103/0、G3 187/0
（写档工具数 78）；G64 43/0、G65 69/0、C6 3/3。
