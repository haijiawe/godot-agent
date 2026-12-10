# 290 — 127 工具面复核：哪些已经完整，哪些仍是边界
> 注：本审计是 G289 时刻的快照（127 工具 / T2 59）。G292 新增 changes.keep、changes.revert 后为 **129 工具 / T2 61**，见 [292](292-staged-writes-and-changes-tools.md)。


日期：2026-12-10

用户问：“之前的工具也看看完整吗”。这不是再堆一遍工具清单，而是按“真实项目会不会卡住”复核。结论先给：

- **127 个契约工具全部有实现、全部在 `tools/list` 可达**；`check.py` 的 tool contracts / team scopes / python syntax 全 OK。
- 但“有实现 + 可达”不等于“每条都有独立真机断言”。本轮真正新增逐条判据的是 `canvas.*`（44 条）；旧工具主要靠各里程碑的集成测试与真实模型任务覆盖，不能把可达当成完整。
- 上一轮 `docs/260` 列的 8 个硬缺口，除 WebRTC 和 MCP 热加载外都已收口；MCP 已用独立 stdio 侧车接上，不再算引擎内缺口。
- 本轮不再新增其它工具。画布之外的长尾继续走 `scene.mutate` / `resource.mutate` / `engine.call` / `engine.object` 通用导轨。

## 1. 计数与可达性

| 项 | 当前值 |
|---|---:|
| 契约工具 | 127 |
| 能力位 | 12 |
| 工具层级 | T1 39 / T2 59 / T3 29 |
| 岗位 | 23 |
| 工具包 | 58（52 共享 / 6 专属） |
| 可达工具 | 127 |
| Python 文件 | 203 |

按领域：agent 4、animation 7、asset 7、audio 3、canvas 4、debug 3、editor 7、engine 8、gi 1、git 6、localization 2、logs 2、material 2、project 7、resource 6、runtime 18、scene 6、script 3、shader 3、skeleton 1、task 4、theme 2、tilemap 6、workspace 7、world 8。

`python tools/check.py` 输出：

```text
layout: OK
tool-contracts: OK (127 tools, 12 capabilities)
team scopes: 23 roles, 127 tools, 127 reachable, 58 bundles
python syntax: OK (203 files)
checks: OK
```

## 2. `docs/260` 旧缺口的现状

| 旧缺口 | 现状 | 证据 |
|---|---|---|
| TileSet 深度编辑 | 已收口：地形/物理/导航/遮挡层、custom data、alternative、单 tile 绑定 | `docs/262`，`tileset.mutate` |
| SpriteFrames 作者化 | 已收口：动画/帧/FPS/循环/AnimatedSprite2D 绑定 | `docs/262`，`sprite_frames.mutate` |
| GDScript LSP | 已收口到声明级语义：hover/definition/references/completion | `docs/262`，`workspace.symbols` |
| 逐帧性能剖析 | 已收口：`runtime.stats frames=N` + GDScript 函数剖析 | `docs/262` |
| MovieWriter 录制 | 已收口：`runtime.run record_path`（AVI/PNG，headless 拒答） | `docs/262` |
| WebSocket/UPNP | 已收口：`runtime.multiplayer transport=websocket` + `upnp` status/map/unmap | `docs/262` |
| C#/GDExtension 构建 | 已收口：`engine.build action=detect` + `pipeline=dotnet\|gdextension` | `docs/263` |
| MCP | 已用 `tools/mcp_server.py` 作为独立 stdio 侧车接上，不替换原生 C++ 工具层 | `docs/264` |

## 3. 工作面判断

| 工作面 | 状态 | 说明 |
|---|---|---|
| 场景/节点/信号/场景文件 | 完整 | `scene.*`，批量、UndoRedo、跨场景 |
| 资源/导入/引用/保存 | 完整 | `resource.*`、`workspace.batch`、正向/反向依赖 |
| 脚本/诊断/符号 | 完整到声明级 | 读写、AST 诊断、rename、format、hover/definition/references/completion |
| 动画/AnimationTree/SpriteFrames | 完整 | 轨道、状态机、BlendTree、SpriteFrames |
| 音频 | 完整 | 编辑器/运行时总线、效果器、播放、布局 |
| 2D/TileMap/GridMap/TileSet | 完整 | 单元、地形、碰撞/导航/遮挡、alternative |
| 3D/物理/导航/环境/粒子 | 完整到语义层 | 查询、烘焙、批量属性；CSG/关节/Path 等走通用导轨 |
| UI/主题/本地化 | 完整 | 编辑器 UI、运行时 UI、Theme、Translation |
| 工程/导出/插件/设置 | 完整 | `project.*`、`export.*`、`engine.settings` |
| 编辑器/文件系统/视口 | 完整 | UI、截图、目录树、拖拽/点击/变换 |
| 运行中游戏 | 完整到可验收 | 输入、截图、对象、场景、多人、XR、逐帧统计、录制 |
| 资产依赖图 | 完整 | 正向/反向、递归、循环截断 |
| 反射/通用对象 | 完整但有意克制 | `engine.classdb/call/object` 只做白名单与受控调用 |
| 2D 绘制 | 本轮补齐到可用 | `canvas.*` 分层、中文文字、连通填充、变换、导出 |
| WebRTC | 未做 | 需要信令/STUN/TURN/SDP，不能用一个枚举草率收口 |
| VisualShader 图 | 未做专用入口 | 可用 `resource.mutate` + `engine.call` 建资源/改属性，但没有节点图编辑体验 |
| 第三方工具热加载 | 未做 | 原生进程内工具层，刻意不允许运行期注入任意代码 |
| 多项目并行 | 未做 | 单项目编辑器进程，是产品边界，不是工具缺口 |
| 3D 贴图绘制 | 未做 | 2D `canvas.*` 不处理 3D 模型 UV 绘制 |

## 4. 为什么不再加一堆工具

三个理由：

1. **语义边界比数量重要**。`scene.mutate` 已经能表达 CSG、关节、Path、Parallax 等长尾；再为每个类开一个专用工具，会让 23 个岗位的 schema 继续膨胀，模型选错工具的概率反而更高。
2. **热路径和权限门不能被绕过**。任何新写工具都必须走 `UndoRedo`、能力位、dry-run 和确认门；没有这些的“方便入口”是负债。
3. **工具必须可验收**。本轮 `canvas.*` 有 43 条真机断言和一条真实模型闭环；没有独立判据的工具不进入工具面。

## 5. 本轮实际改动

- 新增 `canvas.create/edit/inspect/export` 四个工具，工具面 123 → 127。
- `canvas.edit` 支持 21 个动作，含 `flood` 连通填充、中文文字、图层、变换、导出。
- `team_policy` 新增 `canvas` bundle，加入 art/concept/model-3d/environment/ui/vfx/tech-art 七个岗位。
- 系统提示加入 canvas 工作流，并要求预览/像素回读。
- 新增 `tests/g289_canvas.py`（44/0）和 `tests/g289_real_canvas.py`（真实模型 PASS）。
- 更新 `specs/tools/canvas.toml`、`docs/02-functional-spec.md`、`docs/00-plan.md`、`docs/INDEX.md` 与团队快照。

## 6. 边界声明

“完整”是指**当前游戏开发主路径没有已知的硬卡点**，不是“Godot 编辑器所有能力都有专用工具”。WebRTC、VisualShader 图、3D 贴图绘制、第三方热加载仍是明确边界；如果下一步要做，应各自单独立项、单独验收，不塞进 `canvas.*`。
