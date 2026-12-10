# G85：引擎覆盖复核与 `runtime.scene`

> 问题：v2 是不是已经能操控 Godot 引擎的“所有东西”？
> 结论：**按“每个 ClassDB 方法都有专用工具”的字面口径，不能，也不应该**；
> 按“主要工作流有语义工具、长尾对象有通用导轨、危险操作有边界”的工程口径，
> v2 已经覆盖绝大多数可实例化对象，但仍有 6 类硬缺口。
> 本轮补上其中最明显的游戏侧缺口：`runtime.scene`（SceneTree 状态、暂停/恢复、
> 切场景、重载当前场景），工具面 **105 → 106 个 / 12 个能力位**。
> **G86 后续**：已关闭第 1/2/3/5 类缺口（运行中节点、二进制资产、`EditorSettings`、
> 系统信息），见 [91-g86-engine-gap-closure.md](91-g86-engine-gap-closure.md)。

## 1. 先给结论

v2 现在有 **106 个产品工具、12 个能力位、20 个 spec 域**。它不是“一个 ClassDB 方法
一个工具”的反射壳，而是三层：

| 层 | 入口 | 覆盖 |
|---|---|---|
| 语义工具 | `scene.*`、`resource.*`、`animation.*`、`audio.*`、`tilemap.*`、`world.*`、`editor.*`、`runtime.*` 等 | 高频工作流，带类型校验、dry-run、确认门或 UndoRedo |
| 通用导轨 | `scene.mutate`、`resource.mutate`、`engine.object`、`engine.call`、`script.run` | 任意可实例化 Node/Resource/普通对象，以及长尾方法 |
| 窄口/阻断 | `engine.object` 的进程级单例黑名单、`runtime.object` 的生命周期方法黑名单 | 防止 agent 把编辑器/游戏进程变成第二套 SceneTree |

真机 `engine.classdb` 探针返回 **945 个可实例化类**（`truncated=false`）。按能解析父链的
944 个统计：约 **255 个 Node 子类、397 个 Resource 子类、292 个普通 Object/RefCounted
子类**，另有 1 个父类未出现在 ClassDB 列表。也就是说约七成可实例化类可以直接走
`scene.mutate` / `resource.mutate`，其余走 `engine.object` / `engine.call`。

所以“能碰到”与“能安全、可发现、可回读地操控”是两件事。后者仍有缺口。

## 2. 覆盖矩阵（按用户工作流）

记号：**S** = 有专用语义工具；**G** = 通用导轨可做但不顺手；**X** = 当前没有安全入口。

| 区域 | 状态 | 入口 / 边界 |
|---|---|---|
| 场景图、节点、信号、场景文件 | **S** | `scene.query/mutate/open/save/batch`；运行中 `runtime.scene` 管 SceneTree |
| 资源、导入、引用、保存 | **S** | `resource.query/mutate/save/release/import/import_settings/import_status/references/relocate/delete` |
| 代码、脚本、测试、日志 | **S** | `workspace.read/symbols/search/apply_patch/diagnostics`、`script.run/format/rename_symbol`、`test.run`、`logs.*` |
| 动画与 AnimationTree | **S** | `animation.query/mutate/tree_query/tree/tree_graph/playback`，含 grouped 内部过渡 |
| 音频 | **S / G** | 编辑器侧 `audio.query/mutate/layout/playback`；运行中总线/效果器只能借 `runtime.object` 或游戏命令 |
| 2D、TileMap、GridMap | **S** | `tilemap.*`、`gridmap.*`、`physics.query`（2D）、`navigation.query`（2D） |
| 3D、物理、导航、环境、粒子 | **S / G** | `world.*`、`physics.*`、`navigation.*`、`particles.*`；网格/骨骼/烘焙仍偏 G |
| UI、主题、本地化 | **S** | 编辑器 `editor.ui_*`、`theme.*`、`localization.*`；运行中 `runtime.ui` |
| 工程、导出、插件、设置 | **S / G** | `project.*`、`export.preset/run`、`engine.settings`（ProjectSettings）、`engine.render`；编辑器偏好仍是 X/G |
| 编辑器与文件系统 | **S / G** | `editor.*`、`workspace.read mode=tree`、`workspace.batch`、`resource.import*`；EditorFileSystem 深度内部仍是 G |
| 运行中游戏 | **S / G / X** | `runtime.run/input/capture/time/step/scene/command/object/ui/pick/wait/stats/profile/multiplayer/xr`；结构增删节点是 X |
| 反射与通用对象 | **S / G** | `engine.classdb/call/object`；进程级单例、原始 RenderingDevice 是 X |
| 网络与 XR | **S / X** | ENet host/join/RPC 与 XR 会话有工具；WebSocket/WebRTC/UPNP、NAT 穿透是 X |
| 版本、任务、进程 | **S** | `git.*`、`task.*`、`engine.quit/relaunch` |

## 3. 仍绕不过去的硬缺口

| # | 缺口 | 现状证据 | 影响 | 建议 |
|---|---|---|---|---|
| 1 | 运行中增删/重挂场景节点 | `runtime.object` 的 `_method_is_blocked()` 拒绝 `add_child`、`remove_child`、`reparent`、`queue_free`、`free`、`change_scene_to_file` | agent 能改属性、调方法、切场景，但不能在游戏里生成/移除敌人、掉落物、UI | 新增 `runtime.node`，只允许白名单节点 + `add_child`/`remove_child` + 确认门；不做任意方法透传 |
| 2 | 二进制资产原样读写 | `workspace.read` 只走 `read_text_file()`，上限 4 MiB，返回 `encoding=utf-8` | 不能直接读 PNG/WAV/GLB 字节，也不能生成二进制资源 | 新增 `workspace.read_bytes` / `workspace.write_bytes`，base64 + SHA-256 + 大小上限 + 确认门 |
| 3 | 编辑器偏好 `EditorSettings` | `engine.settings` 是 `ProjectSettings`，不是 `EditorSettings` | 不能改编辑器主题、字体、外部编辑器、网络代理等偏好 | 新增 `editor.settings`，只读写 `EditorSettings` 白名单键并 `save()` |
| 4 | Image/Texture 像素、ArrayMesh 表面、Skeleton、Lightmap/VoxelGI 烘焙 | 没有专用工具；`resource.mutate` + `engine.call` 只能做一部分 | 程序化贴图、网格生成、骨骼绑定、GI 烘焙都要写脚本 | 先补 `image.mutate`（像素/尺寸/格式/保存）与 `mesh.mutate`（表面/材质），烘焙按需 |
| 5 | 进程级单例的安全子集 | `engine.object create` 阻断 `OS`、`Engine`、`DisplayServer`、`RenderingServer`、`AudioServer`、`PhysicsServer`、`NavigationServer`、`SceneTree` 等 | 不能读显示器/窗口/音频驱动信息，不能做窗口级操作 | 新增只读 `runtime.stats`（system/display/audio/rendering）；窗口写通过 `runtime.object attach path="/root"` 后对根 `Window` 做 `set/call`，不开放原始单例 |
| 6 | 游戏内任意脚本 | `script.run` 只能跑编辑器沙箱里的 `.gd`；游戏端点没有脚本执行器 | 游戏内遇到未注册命令的复杂逻辑只能靠 `runtime.object call` 或改工程重跑 | 不开放任意 GDScript；优先 `runtime.command` 注册与 `runtime.node` 白名单，避免把游戏进程变成远程代码执行面 |

> **G86 状态**：第 1 类（`runtime.object` add/remove/reparent）、第 2 类（bytes/batch write）、
> 第 3 类（`engine.settings scope=editor`）、第 5 类（`runtime.stats` 系统信息）已关闭；
> 第 4 类（Image/Mesh/Skeleton/GI 专用工具）与第 6 类（游戏内任意脚本）保留，见
> [91-g86-engine-gap-closure.md](91-g86-engine-gap-closure.md)。

另外还有三类“宽但不深”的能力，不算硬缺口但会限制复杂项目：C#/GDExtension 构建链、
WebSocket/WebRTC/UPNP 等 ENet 之外的传输、MovieWriter/RenderingDevice 等底层渲染接口。
它们更适合按真实项目需求逐个开窄工具，而不是现在做通用反射。

## 4. 本轮补的 `runtime.scene`

`runtime.object` 明确拒绝 `change_scene_to_file`，`SceneTree` 又不是 Node，不能 attach；
`runtime.time` 只管时间缩放。结果是 agent 能启动游戏、按键、点 UI、截图，却不能暂停、
换关或重载。这是游戏侧最明显的“手不够长”。

新增 T3 工具：

```text
runtime.scene(run_id, action=state|pause|resume|change|reload, scene_path?)
```

行为：

- `state`：返回 `available`、`has_scene`、`scene_path`、`scene_name`、`paused`、
  `root_children`、`frame`；
- `pause` / `resume`：设置 `SceneTree::set_pause()`，回读 `paused`；
- `change`：只接受 `res://` 且扩展名 `.tscn`/`.scn`，先 `ResourceLoader::exists()`，
  再 `SceneTree::change_scene_to_file()`；返回 `accepted`、`pending`、`previous_scene_path`、
  `requested_scene_path`、`change_error`。场景切换是帧末生效，调用方用 `state` 轮询；
- `reload`：要求当前有场景，调用 `reload_current_scene()`；返回 `accepted`、`pending`、
  `reload_error`；
- G85 本身没有新增 `add_child` / `remove_child` / `reparent`；G86 已通过 `runtime.object`
  的显式 `add`/`remove`/`reparent` 动作补上，仍然禁止任意方法透传，见 91 文档。

实现位置：`engine/modules/agent/runtime/runtime_server.cpp` 的 `_handle_scene()` /
`_scene_state()`，`runtime_manager.cpp` 的 `scene()`，`runtime_tool.cpp` 的
`tool_runtime_scene()`，契约 `specs/tools/runtime.toml`。

## 5. 验收

构建：editor `%TEMP%\g85-build-3.log` EXIT=0（28.04 s）。

| 测试 | 结果 | 说明 |
|---|---|---|
| `tests/g4_smoke.py` | **37 / 0** | 直接游戏端点：初始状态、暂停/恢复、非 `res://` 拒绝、缺失场景拒绝、切到 `g4_other.tscn`、重载 |
| `tests/g66_tool_layer.py` | **26 / 0** | 真实编辑器外部桥：工具可见、state/pause/resume、change 到 `g4_other.tscn`、reload |
| `tests/g64_fourteen_capabilities.py` | **53 / 0** | 106 工具计数与既有能力回归 |
| `tests/g65_unified_object.py` | **75 / 0** | 对象层回归 |
| `tests/g76_tools.py` | **167 / 0** | 广域工具回归 |
| `tools/check.py` | OK | **106 tools / 12 capabilities / 95 Python files** |

未重跑：G1/G2/G3/C6/G7/G55/G82/G83 等全量矩阵；本轮只改了 runtime 分支、spec 与四个
计数断言，目标测试和广域回归已覆盖主要路径。

## 6. 建议的下一刀

如果目标是“把手脚做全”，优先级应该是：

1. `runtime.node`：游戏内生成/移除节点，白名单 + 确认门；
2. `workspace.read_bytes/write_bytes`：二进制资产闭环；
3. `image.mutate` + `mesh.mutate`：程序化内容；
4. `editor.settings` 与只读 `runtime.system`：编辑器/进程信息；
5. 最后才是 C#/GDExtension、WebSocket/WebRTC、MovieWriter 这类项目相关能力。

不要做的：把 945 个可实例化类逐个包成工具，或把 `OS`/`DisplayServer`/`RenderingServer`
原始单例直接暴露给 LLM。那不是“手脚”，是把整个进程交给模型。
