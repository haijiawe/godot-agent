# 14 · v1 / v2 能力面对比

> 对比基准：v1 `E:\GitHub\我的项目\godot-agent-main`，分支 `main`，HEAD `7420875`；v2 `E:\GitHub\我的项目\godot-agent-v2-wt`，当前 126 个产品工具（G253，`logs.file` 已并入 `logs.query source=file`；G252 已把 `agent.list` 并入 `agent.team status`）。
> 数据来源：两边 `specs/tools/*.toml`、`engine/modules/*`、`docs/22-greenfield-v2.md`、v1 `AGENTS.md`。这是只读对比，没有修改 v1。

## 1. 一句话结论

v1 是“宽而低层”的工具箱：114 个工具覆盖动画、音频、TileMap/GridMap、材质、Editor UI、脚本、日志、引擎反射；v2 是“窄而高层”的工作台：121 个工具，重点在批量场景/资源、动画数据与播放、TileMap/GridMap 单元编辑、音频总线/效果器/播放、材质与 ShaderMaterial 参数、ClassDB 反射与持久对象句柄、运行时游戏对象/键鼠/UI 点击/拖拽/3D 拾取/指定视口截图、输入与容器坐标映射/等待、任务计划、原生 Workbench、引擎内 LLM 和可审计契约，以及 G76 补的工程/导出、资源引用图与安全改名、导航/物理/环境/粒子、主题/本地化、测试/性能、Git 与 GDScript 符号重构，G78 补的输入映射、autoload、持久信号图、物理射线与导航寻路，G79 补的物理点/形状/连续碰撞、服务器单例绑定、TileSet/MeshLibrary 编辑、目录树与批量文件，G80 补的多人网络/XR 控制与真实 Windows 导出，G88 补的 Skeleton、LightmapGI/VoxelGI 烘焙、Mesh surface 与受限游戏脚本，G89 补的运行时音频总线/播放器与 AnimationPlayer 控制，G90 补的运行时 AnimationTree 参数与根状态机控制，G91 补的 MultiMesh 创建/实例批量写入/清空/保存，G92 补的 scene.mutate duplicate 子树复制，G93 补的 Curve/Curve2D/Curve3D 点编辑与 scene.signal 信号发射，G94 补的 scene.create 从零建场景与 runtime.wait 直接等待节点信号，G95 补 resource.save 压缩，G96 补 scene.batch 跨场景 node 事务，G97 补 editor.view 的 rotate/scale deterministic drag，G150 补只读父/子代理与独立子上下文。

**v2 不应照搬 v1 的 114 个工具**，否则会把“少工具 + 批量操作”的产品定位推翻。但 v1 是一张真实的缺口地图：G76 之后 v2 在工程/资源/世界/主题/本地化/Git 上已补齐，仍在细粒度 Editor UI、脚本格式化、实时渲染子域上比 v1 窄。

## 2. 工具面

| 维度 | v1 | v2（当前） |
|---|---|---|
| 规格工具数 | **114** | **126** |
| 组织方式 | 按引擎对象细分：一个动作一个工具 | 按用户意图合并：批量 `scene.mutate`、`resource.mutate`、`animation.mutate`、`tilemap.mutate`、`gridmap.mutate`、`audio.mutate`、`material.mutate`、`workspace.apply_patch`；G76 的工程/资源/世界/主题/本地化也按 query/mutate 成对 |
| 域 | `animation 11 / audio 9 / editor 5 / editor_ui 28 / engine 9 / fs 3 / gridmap 3 / logs 2 / render 1 / resource 13 / runtime 6 / scene 17 / script 4 / tilemap 3` | `agent 4 / animation 6 / asset 7 / audio 4 / debug 3 / editor 7 / engine 8 / gi 1 / git 6 / localization 2 / logs 3 / material 2 / project 8 / resource 7 / runtime 19 / scene 7 / script 3 / shader 3 / skeleton 1 / task 4 / theme 2 / tilemap 6 / workspace 6 / world 8` |
| 能力位 | 危险档 24 个能力位、102 个工具 | 12 个能力位、121 个工具；T1 40 / T2 57 / T3 29，默认只读 40 |
| 典型优势 | 动画关键帧、音频总线/布局、TileMap/GridMap 单元、材质深层路径、菜单/控件级 Editor UI、GDScript 检查、日志过滤、ClassDB 反射 | 一次调用批量改场景/资源/动画关键帧/TileMap/GridMap cell/音频总线与效果器/材质，会话级持久引擎对象，任务计划与验收、Diff/Problems/Tasks 面板、外部 NDJSON 桥、工程导出/引用图/导航/主题/本地化/Git/脚本重构、断点/步进调试与逐帧性能、契约由 specs 生成 |

### 2.1 v1 有、v2 没有或只覆盖一部分的域

| 域 | v1 工具数 | 对游戏开发的影响 | 备注 |
|---|---:|---|---|
| `animation` | 11 | 高：角色/UI 动画、关键帧、AnimationTree | **G14 已覆盖数据编辑，G22 补播放，G25 补 AnimationTree 查询与控制，G26 补图编辑，G27 补 audio 轨道 key，G30 补 transition 换端点，G39 补嵌套状态机，G46 补 BlendTree 内部图**：`animation.query/mutate` 读写动画/轨道/关键帧并单 action 撤销；`animation.playback` 支持 play/seek/stop/queue；`animation.tree_query/tree` 读状态机/transition/playback 并做 start/travel/next/stop；`animation.tree_graph` 对根/嵌套状态机 state/transition 增删改、`transition.set from/to` 换端点，G46 增加 BlendTree 状态内部节点/位置/连接与 `tree_query state` 回读；G64 补 AnimationTree `Object` 参数、播放中编辑与状态机类型切换（`root/nested/grouped/group`），G84 探针确认 grouped 分组内部过渡已可编辑（G64 增加 state/transition 回归） |
| `audio` | 9 | 中高：音频总线、播放器、布局 | **G16 已覆盖总线/效果器/布局，G24 补效果器参数与 send，G28 补播放控制，G29 补效果器链重排**：`audio.query/mutate/layout` 批量建删总线、设音量/静音/独奏/旁路、加删开关效果器、保存/加载 `AudioBusLayout`；G24 的 `include_parameters` 回读效果器 bool/int/float/string 参数，`bus.set send` 做存在性/自环/Master/反馈环校验，`effect.add/effect.set properties` 批量写参数；G28 的 `audio.query include_players` 读三种播放器快照，`audio.playback` 做 play/seek/stop；G29 的 `effect.move` 重排效果器链并保留 `enabled`；G64 补 `AudioEffectAgentDSP` 实时 DSP 与 `AudioEffectAgentSendGain` 逐 send 增益 |
| `tilemap` / `gridmap` | 3 + 3 | 高：2D/3D 关卡搭建 | **G15 已覆盖单元编辑，G31/G33 补随机填充**：`tilemap.query/mutate` 与 `gridmap.query/mutate` 批量铺/擦、读 TileSet/MeshLibrary、单 action 撤销；G31 的 TileMap `cells.random_fill` 支持 tile 池、probability、seed 确定性、随机擦除；G33 的 GridMap `cells.random_fill` 支持 item 池、orientation、probability、seed 与 `item=-1` 随机擦除；G35 已补 legacy TileMap 多层跨层批量；G41/G44 已补跨节点同一操作与逐节点操作；G42 已补地形自动铺设；G64 的 `scene.mutate scenes[]` 补跨场景（1..32 场景）TileMap/GridMap 批量保存，`atomic=false` 且无跨场景 Undo；G96 再补 `kind=node` 的跨场景 `set/add/remove/rename/move`，仍支持 `atomic=true` 失败回滚 |
| `editor_ui` | 28 | 中：菜单、控件、面板级操作 | **G21 已覆盖控件级操作**：`editor.ui_query` 查 UI 树/菜单/对话框，`editor.ui_edit` 改文本/选项/焦点，`editor.ui_act` 按按钮/菜单/对话框；G48 补 `editor.view` 的 3D 当前/固定视角与 2D 截图、PNG 落盘与相机恢复；G49 补 2D 视口归一化坐标点击选择；G50 补 3D 视口点击选择；G51 补 2D/3D 视口矩形框选；G52 补 2D 视口拖拽；G54 补 2D 缩放；G55–G58 补 3D 单轴位移/缩放/旋转与平面位移/缩放，G59 补多选 `Node3D` 的位移/缩放/旋转，G60 给 `click/select_box` 补 `additive` 追加选择，G61 补 2D/3D 选择锁/组与 2D `edit_pivot/list_select`，G63 补 3D `list_select`，G64 补 3D 拖拽手势（`drag space=3d`，只注入指针，不保证 gizmo 命中后的变换）；G84 给 `drag` 增加 `deterministic=true`，命中平移箭头后走既有 `translate` 变换并回读 |
| `engine` | 9 | 中：ClassDB 反射、实例化、属性包 | **G20 覆盖反射与一次性调用，G23/G65 补持久与统一对象层**：`engine.classdb` 列/描述类，`engine.call` 实例化、设属性、调一个方法；`engine.object` 提供会话级 `create/attach/inspect/get/set/call/release/list`，可借入场景节点、`res://` 资源与 editor-only 单例，256 上限与 `stale_handle`；G34 补 `engine.quit`（确认门、dry-run、退出码）；G64 补 `engine.relaunch`（新进程应用启动参数，固定 `--editor`、只能启动编辑器进程；`quit_current=true` 未自动化）与 `engine.render`（实时 Viewport，不持久化） |
| `resource` | 13 | 高：资源读取、创建、保存、导入 | **G3b 覆盖句柄/属性/保存与显式路径导入，G40 补导入选项，G62 补全工程扫描**：`resource.query/mutate/save/release` 管会话句柄与属性；`resource.import_settings action=import` 支持 `paths` 显式导入与 `all=true` 递归扫描重导入；`resource.import_settings` 读写 `.import`；G64 的压缩/加密与目录锁只作用于 task 归档/TaskStore；G95 已补 `resource.save compress=true` 的 `.res` 压缩，resource 自身加密/跨进程写锁仍无 |
| `script` | 4 | 中：GDScript 检查/执行 | **G19 已覆盖执行**：`script.run` 实例化 `res://` 脚本并调用一个方法；脚本创建/修改仍走 `workspace.*`，静态检查走 `workspace.diagnostics` |
| `logs` | 2 | 中：运行时日志过滤 | **G18/G19/G32 已覆盖进程日志、落盘尾部与清空**：`logs.query source=memory` 按 `info/warning/error` 过滤、`since_seq` 增量、2000 行环与 ANSI 清洗；`source=file` 读固定 `user://logs/godot.log` 末尾 8 MiB，并支持 `paths`/`scan` 多文件聚合（单层、≤32 文件，G64）；G32 的 `logs.clear` 清空内存环但保留 `next_seq`，旧游标不重读；G43 补实时订阅。G253 把原 `logs.file` 合并进 `logs.query source=file` |
| `fs` / `render` / `material` | 3 / 1 / 部分 resource | 中：文件、渲染、材质 | **G17 已覆盖材质属性与 ShaderMaterial 参数**：`material.query/mutate` 读写材质、点号深层路径、texture/shader 槽与保存；文件仍由 `workspace.*`；G48 补编辑器视口截图；G64 补 `engine.render` 实时渲染设置与 `material.query preview` 离屏材质预览（真窗口 PNG/base64） |

### 2.2 v2 有、v1 没有的能力

- **任务计划域**：`task.plan/status/verify` + `TaskStore`，步骤可带 `match` 参数子集，工具结果按实际参数回填，验收必须引用成功调用 `call_id`。
- **原生 Workbench**：Chat / Tasks / Activity / Problems / Diff 五 Tab；v1 的 `AgentDock` 是只读调用快照 + 事件流 + LLM 输入框，没有 Diff/Problems/Tasks 工作台。
- **高层批量工具**：`scene.mutate` 一次完成多节点 create/delete/set/reparent/connect/group/instance，并合成一个 Undo action；v1 是 17 个细粒度场景工具。
- **多视口输入目标**：`runtime.input` 可直接指向 `SubViewportContainer`，按容器尺寸归一化后自动映射到唯一子视口；key/keys/joypad 也能定向注入，`capture/pick` 复用同一解析。
- **契约单一来源**：`specs/tools/*.toml` 生成 `register_tools.cpp`，`tools/check.py` 无引擎校验；v1 的工具注册与文档更容易漂移。
- **更窄的默认权限**：12 个能力位、默认只读、写工具分级 + 确认门；v1 的危险档能力面更大。

## 3. 当前 v2 agent（G252）与 v1 的形态差异

| 维度 | v1（`v1-final`，114 工具） | v2（当前，126 工具） |
|---|---|---|
| 架构 | `engine/modules/agenthost` + 可选 Rust `control-plane`（MCP/SSE/多模型编排） | `engine/modules/agent` 单模块，无 Rust 侧车；引擎内 LLM 循环 + 原生 Workbench |
| 工具粒度 | 一个动作一个工具：`scene.node.create/delete/set/...`、`animation.play/seek/stop/...` | 按意图合并：`scene.mutate`、`resource.mutate`、`animation.mutate`、`runtime.input` 的 `kind` 分支；G76 的 project/asset/world/theme/localization 仍是 query/mutate 高层入口 |
| 工具面 | 114 个，域：animation 11 / audio 9 / editor 5 / editor_ui 28 / engine 9 / fs 3 / gridmap 3 / logs 2 / render 1 / resource 13 / runtime 6 / scene 17 / script 4 / tilemap 3 | 126 个，域：agent 4 / animation 6 / asset 7 / audio 4 / debug 3 / editor 7 / engine 8 / gi 1 / git 6 / localization 2 / logs 2 / material 2 / project 8 / resource 7 / runtime 19 / scene 7 / script 3 / shader 3 / skeleton 1 / task 4 / theme 2 / tilemap 6 / workspace 6 / world 8 |
| 能力位 | 危险档 24 个能力位、102 个工具 | 12 个能力位、121 个工具；T1 40 / T2 57 / T3 29，默认只读 40 |
| 编辑器 UI | 28 个细粒度 `editor_ui.*`：菜单、控件、对话框、dock、视口、gizmo | 7 个 `editor.*`：`ui_query/edit/act`、`view`、`open/selection/undo`，视口动作合并在 `editor.view` |
| 游戏运行时 | 6 个：action/state/step/time | 16 个：游戏对象层、命令发现、UI 点击、3D 拾取、截图、等待、多视口输入、步进/时间、SceneTree 状态/暂停/切场景/重载、逐帧性能、多人网络、XR、受限 `runtime.script` |
| 任务/工作区 | 无任务计划；搜索/补丁/诊断分散 | `task.plan/status/verify/cleanup`、`workspace.*`、`git.checkpoint/restore`，按任务验收闭环 |
| 外部入口 | Rust 控制面 + MCP/SSE/WebSocket + 9 条事件 | 引擎内本机 NDJSON JSON-RPC，无 MCP transport；事件订阅与持久回放 |
| 测试规模 | 15 组真机，约 1,742 条断言 | G0–G97 逐阶段真机；G82 回归 G1 83、G2 103、G3 187、C6 3/3、G64 53、G65 75、G76 167、G80 network 21、G80 export 11、G81 export-agent 14、G82 fast-read 39、G87 34、G88 44+13、G89 29、G90 32、G91 35、G92 27、G93 54、G94 43、G95 15、G96 24、G97 21 |

结论：**v1 是“宽而低层”的工具箱，v2 是“窄而闭环”的游戏开发工作台。** v2 用更少的工具覆盖批量场景/资源、任务验收、编辑器视口和游戏运行时；v1 仍在细粒度 Editor UI、脚本创建/检查、fs/render、单动作动画与低层 scene/resource 操作上更宽。v2 的运行时闭环（对象层、UI、截图、3D 拾取、多视口输入）已经明显超过 v1，但这不是“v2 全面更强”：它是用产品取舍换上下文预算和可审计性。

## 4. 任务与事件不是同一个东西

v1 的 `event/task_queue.h/.cpp` 是**异步切片任务队列**：

- `submit()` / `submit_frames()`；
- 最多 8 个活动任务，每帧预算 2000 µs；
- 服务 `task.progress` / `task.finished` 事件；
- 用于资源导入、`runtime.step` 等引擎内长任务。

v2 的 `TaskStore` 是**模型任务计划**：

- 计划、步骤、验收、失败重试；
- `planning → executing → verifying / repairing → failed`，G10 补 `verifying → done`；
- 工具结果按工具名 + `match` 自动回填；
- 验收必须引用成功工具调用的 `call_id`。

两者名字都叫 task，但解决的不是同一个问题。v1 没有 v2 这套计划/验收，所以 G8/G9/G10 没有可直接移植的实现。

## 5. UI、外部入口与架构

| 维度 | v1 | v2 |
|---|---|---|
| 编辑器 UI | `AgentDock`：端点/档位、最近调用 Tree、事件流、LLM 输入框；只读快照，30 帧刷新 | `AgentDock` + `Workbench`：五 Tab、聊天流、任务面板、Problems、Diff 接受/拒绝 |
| 外部入口 | Rust 可选控制面 + MCP/SSE/WebSocket + 9 条事件 | 引擎内本机 NDJSON JSON-RPC：`initialize/tools/list/tools/call/agent/snapshot`；无 MCP transport，但有 `agent/subscribe` 事件订阅与持久回放 |
| 引擎内 LLM | 有（`dispatch/dispatcher_llm.cpp` + `llm_stream.cpp`） | 有（G5），非阻塞 HTTPS/SSE、工具循环、上下文裁剪 |
| 架构 | `engine/modules/agenthost` + 可选 Rust `control-plane` | `engine/modules/agent` 单模块，无 Rust 侧车 |
| 测试规模 | 15 组真机，约 **1,742** 条断言；G0 三轮 10/10 | G0–G97；G1 83、G2 103、G3 187、G3b 102、G4 37、G5 52、G6 26、G8 50、G9 43、G10 52、G11 44、G12 20、G13 14、G14 66、G15 113、G16 106、G17 112、G18 31、G19 38、G20 51、G21 56、G22 33、G23 57、G24 79、G25 55、G26 65、G27 36、G28 51、G29 27、G30 26、G31 35、G32 21、G33 29、G34 16、G35 28、G36 27、G37 10、G38 28、G39 17+13、G40 24、G41 36、G42 34、G43 15、G44 46、G45 30、G46 47、G47 34、G48 19+12、G49 15+15、G50 11+11、G51 16+16、G52 13+13、G53 27、G54 12+12、G55 17+17、G56 20+20、G57 22+22、G58 24+24、G59 26+26、G60 36+36、G61 43+43、G62 23+23、G63 16+16、G64 43+44、G65 75、G66 72+39、G67 43+43+17、G68 36+43+30、G69 7+9+7、G70 15+15+10、G71 32+33+13、G76 167、G80 network 21、export 11、G81 export-agent 14、G82 fast-read 39、G87 image/mesh 34、G88 44+13、G89 29、G90 32、G91 35、G92 27、G93 54、G94 43、G95 15、G96 24、G97 21；C6 3×20；G7 10 组 |
| 发布包 | `tools/package.py --check` 八项 | `tools/package.py --check --with-exe` 十一项，约 75 MB 单根 zip |

v1 的 `docs/22-greenfield-v2.md` 原本设想“约 20 个高层工具 + 可选 Rust 控制面/MCP”，v2 实际走到 121 个工具、没有 Rust/MCP，外部入口改为引擎内 NDJSON。这是有意的范围收窄，不是漏做。

G11 之后，性能也不再只是推断：同机 100 节点 × 30 轮，v1 `scene.node.create count=100` vs v2 `scene.mutate` 100 个 create。引擎自报 p50 是 create 3 vs 4 ms、undo 1 vs 2 ms、redo 1 vs 0 ms，属于同量级；但当时客户端往返 create 10.07 vs 20.46 ms、redo 8.04 vs 17.96 ms，v2 读分发 p99 57.41 ms 超过 20 ms 预算。G12 把外部桥改成真实 IO 线程、给 `scene.mutate` 加紧凑 `count/name_prefix`，同一夹具复测：v2 紧凑 create p50 10.85 ms / p99 12.73 ms，undo p50 6.45 ms，redo p50 7.52 ms，读分发 p99 8.06 ms；p50 与 v1 同量级（create 1.07×），p99 全部进入 20 ms 预算。G13 进一步把写回改成非阻塞 `put_partial_data`，慢读不再卡 IO 线程，第二客户端显式拒绝，真机 14 项。G80 又把 `tools/list` 做成 IO 线程不可变快照快路径：官方基准 p50 从 6.99 ms 降到 **1.44–1.89 ms**（约 4–5×），`agent/snapshot` / `workspace.read` 仍在约 7 ms 的帧调度下限；20 条流水线吞吐约 3.0k req/s。结论是 **v2 的外部批量路径已经追平 v1 的中位数，尾部更好，且单客户端边界已明确，但仍不能据此宣称“全面最快”**；完整数据见 [16-g11-native-bench.md](16-g11-native-bench.md)、[17-g12-performance.md](17-g12-performance.md)、[18-g13-external-robustness.md](18-g13-external-robustness.md) 与 [86-g80-network-xr-export.md](86-g80-network-xr-export.md)。

## 6. 应该怎么用这份对比

1. **不移植 114 个低层工具**。v2 的单个 `scene.mutate` / `resource.mutate` 已经替代了 v1 大量“一个属性一个工具”的条目；逐个补回会破坏工具面和上下文预算。
2. **把 v1 当缺口地图，而不是任务清单**。优先看“游戏开发闭环里 v2 真的做不了”的域，而不是“v1 有所以 v2 也要有”。
3. **G10 先补的是正确性，不是宽度**。v1 没有任务计划，但 v2 自己的状态机缺 `done`，所以先补 `task.verify`；这比再堆一个动画工具更能让现有闭环可信。
4. **下一批域按影响排序（建议，未拍板）**：
   - ✅ `animation`：G14 已完成数据编辑，G22 已补 play/seek/stop/queue，G25 已补 AnimationTree 查询/控制，G26 已补根状态机图编辑，G30 已补 transition 端点，G39 已补嵌套状态机与非 primitive 参数，G46 已补 BlendTree 内部节点/连接，G64 已补 Object 参数、播放中编辑与状态机类型切换；G84 探针确认 grouped 分组内部过渡已可编辑；
   - ✅ `tilemap` / `gridmap`：G15 已完成单元编辑，G31/G33 已补 TileMap 与 GridMap 随机填充，G35 补 legacy TileMap 多层，G41 补 1–16 个 TileMapLayer/GridMap 同参数批量，G42 补地形自动铺设，G44 补逐节点不同 operations 与默认 layer，G64 的 `scene.mutate scenes[]` 补跨场景批量（`atomic=false`、无跨场景 Undo）；
   - ✅ `audio`：G16 已完成总线/效果器/布局，G24 已补效果器参数与 send 路由，G28 已补播放控制，G29 已补效果器链重排；G64 补实时 DSP 与逐 send 增益；
   - ✅ `material`：G17 已完成材质属性与 ShaderMaterial 参数读写，G40 补 `resource.import_settings` 的贴图/音频/字体导入选项，G64 补离屏材质预览；
   - ✅ `logs`：G18 已完成编辑器进程日志尾部、三级别过滤与增量游标；G19 补日志文件尾部；G32 补内存环清空并保留序号；G43 补实时订阅，G64 补多文件聚合（单层、≤32 文件）；
   - ✅ `engine`：G20 已完成 ClassDB 列表/描述与一次性实例调用，G23 已补会话级持久 create/get/set/call/release/list，G34 已补 `engine.quit`，G36 已补 `engine.settings`；G64 补 `engine.relaunch`（新进程应用启动参数，`quit_current=true` 未自动化）与 `engine.render`（实时 Viewport，不持久化）；
   - ✅ `editor_ui`：G21 已完成 UI 查询、控件赋值/选择、按钮/菜单/对话框，G38 补主屏幕/工具模式/吸附/相机/focus；视口点击/框选/2D 拖拽已由 G49–G52 补齐，2D 缩放由 G54 补齐，3D 单轴位移/缩放/旋转由 G55–G57 补齐，3D 平面位移/缩放由 G58 补齐，多选 3D 位移/缩放/旋转由 G59 补齐，`click/select_box` 的 `additive` 追加选择由 G60 补齐，2D/3D 选择锁/组与 2D `edit_pivot/list_select` 由 G61 补齐，3D `list_select` 由 G63 补齐，3D 拖拽手势由 G64 补齐（只注入指针），G84 再补 `deterministic=true`：命中平移箭头后按轴执行既有 `translate` 变换；3D 平面旋转（rotate 的 `xy/xz/yz`）已随 G59 覆盖；
   - `script`：偏编辑器调试，优先级低于内容生产；执行侧已由 G19 `script.run` 补上，创建/patch/check 仍走 workspace；G76 补 `script.rename_symbol`（仅 GDScript、跳过注释/字符串、失败回滚），G77 补 `script.format`（仅行尾空白/连续空行/末尾换行的保守格式化，不做语法重排）。
   - ✅ `project/export`、`asset`、`world`、`theme/localization`、`debug/git`：G76 已补 `project.query/plugin/create`、`export.preset/run`、`resource.references/relocate/delete`、`navigation.query/bake`、`physics.query/mutate`、`world.query/mutate`、`particles.query/mutate`、`theme.query/mutate`、`localization.query/mutate`、`test.run`、`runtime.stats`、`git.status/diff/log/commit` 与 `script.rename_symbol`；G77 补 `debug.state/control`（断点/步进）、`runtime.stats frames>0`（逐帧聚合）与 `script.format`；G78 补 `project.input`（输入映射）、`project.autoload`、`scene.query include_connections`（持久信号图）、`physics.query action=ray` 与 `navigation.query action=path`。真实导出平台包仍受导出模板限制；Profiler 只是游戏端点帧历史聚合，不是引擎 Profiler 的完整采样器。
5. **如果补域，保持“高层工具”原则**：例如 `animation.mutate` 一次改关键帧轨道，而不是 11 个关键帧小工具；`tilemap.mutate` 一次铺 cell 区域，而不是 3 个 cell 小工具。

## 7. 差距账本：已覆盖 / 明确不做 / 待补

> 这一节不是愿望清单，而是产品边界。判定顺序是：agent 的真实工作流能否闭环 -> 现有高层工具能否组合 -> 是否必须动引擎或平台。文档只记录决策和验收，不能替代运行时能力；agent 调的是工具 schema 和真实行为，不是这段文字。

### 7.1 已覆盖（有入口、有真机测试）

| 能力 | 入口 | 最近证据 |
|---|---|---|
| 场景批量与跨场景场景图事务 | `scene.mutate`、`scene.batch kind=tilemap\|gridmap\|node`、`scene.create`；`node` 的 OBJECT 属性接受 `res://` 路径/资源句柄 | G96 24/0；G236 11/0；G3 188/0 |
| 编辑器视口与 gizmo | `editor.view` 的 click/select_box/drag/translate/rotate/scale，G97 起 deterministic 支持 translate/rotate/scale | G55 22/0、G56 20/0、G57 22/0、G97 21/0 |
| 动画数据、播放与 AnimationTree | `animation.query/mutate/playback/tree_query/tree/tree_graph` | G14 66、G22 33、G25–G30、G39、G46、G64 |
| TileMap/GridMap | `tilemap.query/mutate`、`gridmap.query/mutate`、`scene.mutate scenes[]` | G15 113、G31 35、G33 29、G41/G42/G44 |
| 音频、材质、Image/Mesh、Skeleton/GI、MultiMesh、Curve/信号 | `audio.*`、`material.*`、`image.mutate`、`mesh.mutate`、`skeleton.mutate`、`gi.bake`、`multimesh.mutate`、`curve.mutate`、`scene.signal` | G16/G24/G28/G29、G17/G64、G87/G88、G91、G93 |
| 资源与工程 | `resource.*`、`resource.import all=true`、`project.*`、`export.*`、`resource.references` | G62/G76/G78/G95 |
| 游戏运行时 | `runtime.object/ui/input/capture/pick/wait/scene/stats/profile/multiplayer/xr/script/audio/animation`；`capture` 支持归一化像素采样与 `stats`（非空比例、颜色数、亮度、`likely_blank`） | G66–G71、G77、G80、G89–G90、G94；G236 11/0 |
| 任务、Workbench、外部桥 | `task.*`、Workbench 五 Tab、`agent/subscribe`、`tools/batch` | G9/G10/G37/G45/G47/G53/G72–G75/G81 |

### 7.2 明确不做（v2 产品边界，带替代）

| 不做 | 原因 | 替代 |
|---|---|---|
| 恢复 v1 的 114 个低层工具，做 1:1 对照 | 会推翻“少工具 + 批量操作”的定位，并挤爆上下文预算 | 用 `scene.mutate`、`resource.mutate`、`animation.mutate` 等高层入口组合；v1 只当缺口地图 |
| 脚本实例保留 | 场景文件只序列化 `PackedScene` 的结构和导出属性，不保存脚本运行态；跨场景批量写脚本实例状态需要另定语义 | 跨场景结构/属性用 `scene.batch node`；运行态用 `runtime.object` / `runtime.script`（debug 游戏进程） |
| 跨场景 Undo | Godot 的 `EditorUndoRedoManager` 按场景组织，不能把多个 `.tscn` 合成一个全局撤销 action | `scene.batch atomic=true` 做失败字节回滚；成功后的跨场景修改是已提交事务，不是 Undo |
| resource 自身加密、跨进程写锁 | 加密会改变标准加载语义并引入密钥管理；写锁是平台文件锁，不是资源格式能力 | `.res` 用 `resource.save compress=true`；任务归档用 ZSTD/AES；跨进程写锁由外部工作流保证 |
| OS 级输入 | `runtime.input` 只向 Godot 窗口注入 `InputEvent`，不控制桌面或其他进程 | 用游戏窗口内的 `runtime.input/ui.click/drag`；需要 OS 级时明确换工具 |
| 完整引擎 Profiler、所有导出平台模板 | Profiler 采样器和平台模板是引擎/安装环境能力，不是单个工具能补齐的 | `runtime.stats frames>0` 看游戏端点逐帧聚合；`export.run` 只跑已安装模板 |
| 单独的 `fs` 二进制读写删工具 | v2 已有更窄的工作区入口，单独开一套会绕过路径沙箱 | `workspace.read mode=bytes`、`workspace.batch write`、`workspace.read mode=tree` |

### 7.3 待补（有真实触发条件才做）

| 待补 | 触发条件 | 验收标准 |
|---|---|---|
| `scene.batch node` 的脚本实例保留 | 需要批量改已实例化脚本节点的状态，而不是只改场景图结构 | 明确 `PackedScene` 实例化/保存语义；测试覆盖脚本节点属性、实例状态与重开回读 |
| GDScript LSP 语义引用/补全 | 需要跨文件定义、引用、hover 或补全，而不是 AST 级符号索引 | 接 LSP 后端，保留 `workspace.symbols/diagnostics` 作为离线回退 |
| `scene.diff` / `asset.dependencies` | 真实项目需要语义化场景差异或资源依赖图，而不是文本 diff / 单资源反向引用 | 只读、结构化输出；场景按节点路径/类型/属性比较，资源依赖按路径+类型返回 |

已关闭：`scene.mutate scenes[]` 的 Object/Resource 引用（G236）、`runtime.capture` 单点像素采样（G236）、平面 gizmo 旋转（G97/G59）。

### 7.4 判定规则

1. **对 agent 真有用，现有高层工具组合不出来** -> 补一个窄口，契约、C++、夹具、真机测试、文档一起走。
2. **现有工具能组合** -> 只写 recipe/示例，不新增工具。
3. **只是内部架构整洁** -> 文档 + checker 约束，不新增工具。
4. **平台或环境限制** -> 文档写清“不支持 + 替代”，不假装支持。

这条规则比“v1 有这个工具，所以 v2 也要有”更重要。v2 的目标不是工具数量追平，而是让 agent 在真实工作流里少调用、可回滚、可验收。
