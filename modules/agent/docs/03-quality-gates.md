# 03 · 质量闸门与实施分工

> 状态：**G0–G99 已完成；G0 最终二进制连续 3 轮 10/10（1 MB patch p50 16.044 / 19.583 / 19.597 ms；1000 节点热查询 p50 3.330 / 4.603 / 3.567 ms；日志 `%TEMP%\g0-final-10.out`）；G1 内核已实现并验收（L1 原生单测 5 组 / 108 断言 + L2 假服务端 32 + L3 真机 83）；G2 patch 边界、`workspace.search`、`workspace.diagnostics`、CodeService 符号索引与 Git 检查点切片 103 项通过（含 W6 回滚、W9 与符号缓存）；C6 游戏进程 3 档 × 20 断言连续 3 次通过；G3a 场景批量修改/Undo/Redo、`scene.open/save`、节点句柄（含 4096 上限）、按 `UndoRedo` 历史隔离的 `scene_version/base_version`、信号连接与参数签名校验、节点组与场景实例化 187 项通过；G3b 资源句柄/属性/保存/挂载与异步导入（含 8 路径批量导入确认门）102 项通过；G11 完成 v1/v2 同机 100 节点 × 30 轮基准与 50 节点真实闭环 44 项，发现外部批量路径约 2× 慢、读分发 p99 57 ms 超 20 ms 预算；G12 落地真实 IO 线程、紧凑 create 与 `external/stats`，同一夹具 30 轮 create p50 10.85 ms / p99 12.73 ms、读分发 p99 8.06 ms，全部进入 20 ms 预算；G13 把外部桥写回改为非阻塞 `put_partial_data`，显式拒绝第二客户端并修正短读追加，真机 14 项；G14 新增 `animation.query/mutate` 高层动画读写，批量轨道/关键帧单 action 撤销，真机 66 项；G15 新增 `tilemap/gridmap` 查询与批量 cell 编辑，TileMapLayer/TileMap/GridMap 单 action 撤销，真机 113 项（见 20）；G16 新增 `audio.query/mutate/layout` 高层音频，批量总线与效果器、dry-run、布局保存/加载确认门，真机 106 项（见 21）；G17 新增 `material.query/mutate` 高层材质，ShaderMaterial uniform、深层路径、影子材质校验、journal 回滚与保存确认门，真机 112 项（见 22）；G18 新增 `logs.query` 编辑器日志尾部、三级别过滤、序号游标与 ANSI 清洗，真机 31 项（见 23）；G19 新增 `script.run` 与 `logs.file`，进程内脚本单方法调用与固定日志文件尾部，真机 38 项（见 24）；G20 新增 `engine.classdb` 与 `engine.call`，ClassDB 反射与一次性实例调用，G20 当时不引入持久对象句柄，真机 50 项（见 25）；G21 新增 `editor.ui_query/edit/act`，编辑器 UI 查询、控件编辑与按钮/菜单/对话框动作，真机 56 项（见 26）；G22 新增 `animation.playback`，播放/定位/停止/队列与 `position_ms`，不写撤销栈，真机 33 项（见 27）；G23 新增 `engine.object`，会话级持久引擎对象 create/get/set/call/release/list、256 上限与 `stale_handle`，真机 57 项（见 28）；G24 不新增工具，在 `audio.query/mutate` 补效果器参数回读、`bus.set send` 与 `effect.add/effect.set properties`，参数类型/范围校验、send 自环/反馈环拦截、影子模型 + 布局快照回滚，真机 79 项（见 29）；G25 新增 `animation.tree_query` 与 `animation.tree`，读 AnimationTree 状态机/transition/parameters/playback 并做 start/travel/next/stop，短条件名解析、参数类型/range 校验、写入回读与回滚、控制要求 active，真机 55 项（见 30）；G26 新增 `animation.tree_graph`，根状态机 state/transition 增删改、动画名/端点/索引校验、`xfade_ms` 转秒、副本校验 + 单 action `UndoRedo` + 保存重开，真机 65 项（见 31）；G27 不新增工具，`animation.query/mutate` 支持 audio 轨道与 key、`use_blend`、stream/offset 校验与保存重开，真机 36 项（见 32）；G28 新增 `audio.playback` 与 `audio.query include_players`，三种播放器快照、play/seek/stop、dry-run、editor-only，真机 51 项（见 33）；G29 在 `audio.mutate` 增加 `effect.move`，效果器链重排并保留 `enabled`，不新增工具，真机 27 项（见 34）；G30 让 `transition.set` 支持换 `from`/`to` 端点并保留字段/索引，真机 26 项（见 35）；G31 增加 `tilemap.mutate cells.random_fill`，seed 确定性随机填充与随机擦除，真机 35 项（见 35）；G32 新增 `logs.clear`，清空内存日志尾部但保留 `next_seq`，dry-run 与旧游标不重读，真机 21 项（见 36）；G33 给 `gridmap.mutate` 增加 `cells.random_fill`，seed 确定性、item 池与随机擦除，真机 29 项（见 37）；G34 新增 `engine.quit`，`runtime.control` / T3 / 确认门 / dry-run，确认后真实退出并保留指定退出码，真机 16 项（见 38）；G35 验证 legacy TileMap 多层跨层批量，一次调用混排三层、单 action undo/redo、越界层整批拒绝，真机 28 项（见 39）；G36 新增 `engine.settings`，项目设置 get/list/set、value_type、可选保存与确认门，真机 27 项（见 40）；G37 任务持久化到 `user://agent_tasks.json`，跨会话按 id 恢复，真机 10 项（见 41）；G38 新增 `editor.view`，主屏幕/工具模式/吸附/相机/focus，真机 28 项（见 42）；G39 支持嵌套 AnimationTree 与非 primitive 参数，真机 17+9 项（见 43）；G40 新增 `resource.import_settings`，`.import` 参数 get/set、类型校验与可选 reimport，真机 24 项（见 44）；G41 让 `tilemap.mutate/gridmap.mutate` 支持 1–16 节点同批、整批校验与单 action undo，真机 36 项（见 45）；G42 增加 `cells.terrain_connect/path` 地形自动铺设，副本模拟 + 单 action undo，真机 34 项（见 46）；G43 外部桥新增 `agent/subscribe/unsubscribe` 与 `agent/event`/`agent/log` 通知，1024 条事件环、增量游标、每帧节流，真机 15 项（见 47）；G44 新增 `targets` 逐节点不同 operations 与默认 layer，整批校验、单 action undo，真机 46 项（见 48）；G45 新增 `task.cleanup` 任务保留上限与当前计划保护，真机 30 项（见 49）；G46 在 `animation.tree_graph` 增加 `blend.*` 并让 `animation.tree_query` 回读 BlendTree，真机 47 项（见 50）；G47 给 `task.cleanup` 增加 `archive_path` 归档与失败回滚，真机 34 项（见 51）；G48 给 `editor.view` 增加 screenshot（3D 固定视角/2D，真窗口 PNG），headless 12 + 真窗口 22 项（见 52）；G49 给 `editor.view` 增加 click（2D 归一化坐标点击选择），headless 15 + 真窗口 15 项（见 53）；G50 把 click 扩展到 3D 视口（`viewport_index` + 射线选择），headless 11 + 真窗口 11 项（见 54）；G51 新增 `select_box`（2D/3D 矩形框选，替换选择并回读），headless 16 + 真窗口 16 项（见 55）；G52 新增 `drag`（2D 视口拖动选中节点，编辑器撤销 action），headless 13 + 真窗口 13 项（见 56）；G53 给 `task.cleanup` 增加 `restore_path/restore_ids` 归档恢复，27 项（见 57）；G54 给 `editor.view` 增加 `zoom` 2D 视口滚轮缩放，headless 12 + 真窗口 12 项（见 58）；G55 给 `editor.view` 增加 `translate` 3D 视口沿轴位移，headless 17 + 真窗口 17 项（见 59）；G56 给 `editor.view` 增加 `scale` 3D 视口沿轴缩放，headless 20 + 真窗口 20 项（见 60）；G57 给 `editor.view` 增加 `rotate` 3D 沿轴旋转，按 gizmo 轴直接旋转并提交 `UndoRedo`，headless 22 + 真窗口 22 项（见 61）；G58 让 `editor.view translate/scale` 支持 `axis=xy/xz/yz` 平面，gizmo 平面两轴直接位移/局部缩放并提交 `UndoRedo`，headless 24 + 真窗口 24 项（见 62）；G59 让 `translate/scale/rotate` 支持多选 `Node3D`，多选直接变换、旋转绕 gizmo pivot，单个 `UndoRedo` 覆盖全部节点，headless 26 + 真窗口 26 项（见 63）；G60 让 `editor.view click/select_box` 支持 `additive` 追加选择，click 普通点击后补回原顶层选择，select_box 跳过清空并带 Shift 框选，headless 36 + 真窗口 36 项（见 64）；G61 给 `editor.view` 增加 `lock/unlock/group/ungroup` 选择锁/组，按当前 2D/3D dock 的快捷键按钮触发原生命令，`state.selection` 回读 `locked/grouped`，并补 2D `edit_pivot/list_select`，headless 43 + 真窗口 43 项（见 65）；G62 让 `resource.import all=true` 递归资源树、按 `ResourceFormatImporter` 过滤、`limit` 1–20000、扫描中拒绝、dry-run 预览、异步任务与大任务 compact 状态，headless 23 + 真窗口 23 项（见 66）；G63 给 `editor.view tool_mode` 的 3D 模式补 `list_select`，按 `ListSelect` 图标触发原生工具栏按钮，`supported` 与 dry-run 同步，headless 16 + 真窗口 16 项（见 67）；G64 补十四项能力（AnimationTree Object/播放中编辑/状态机类型、DSP 与逐 send 增益、材质预览、3D 拖拽、`scene.batch`、日志聚合、事件持久化、任务进度、归档压缩/加密、`engine.relaunch/render`），headless 43 + 真窗口 44 项（见 68）；G65 把 `engine.object` 扩展为统一对象层，支持 attach 场景节点/`res://` 资源/editor-only 单例与 inspect，attached 写/调用走动态确认且不进撤销栈，真机 69 项（见 69）；G66 新增 `runtime.object` 游戏对象层、`runtime.command list/describe` 与 `runtime.input` 原生键鼠，直接端点 60 项 + 真实工具层 19 项（见 70）；G67 新增 `runtime.ui query/click` 实时 Control 查询与路径化点击，并给 `runtime.input` 增加 `kind=drag` 原子拖拽，headless 43 项 + 真窗口 43 项 + 真实工具层 17 项（见 71）；G68 新增 `runtime.capture` 可刷新根视口截图（每次重新抓图、默认路径唯一、`save_to` 沙箱、`max_width`，headless `no_renderer`）、`runtime.pick` 3D 物理拾取（Camera3D 射线 + `intersect_ray`，mask/exclude/max_distance）、`runtime.input` 组合键/手柄/`hold_ms`/路径拖拽与 `runtime.wait`（frames/milliseconds/command/property + timeout），直接端点 headless 36 项 + 真窗口 43 项 + 真实工具层 30 项（见 72）；G69 给 `runtime.capture/pick` 增加 `viewport` 路径，支持指定 `SubViewport` 的截图与 `find_world_3d()` 物理拾取，直接端点 headless 7 项 + 真窗口 9 项 + 工具层 7 项（见 73）；G70 让 `runtime.input` 的鼠标事件与 `runtime.ui.click` 按目标 `Viewport` 注入本地坐标，SubViewport 内 Button 可点，直接 headless 15 + 真窗口 15 + 工具层 10（见 74）；G71 让 `runtime.input viewport` 接受 `SubViewportContainer` 并映射容器坐标，key/keys/joypad 也可走目标视口，直接 headless 32 + 真窗口 33 + 工具层 13（见 75）；工具契约生成器已建（67 工具）；G96 跨场景场景图事务 24/0（见 101）；G97 旋转/缩放确定性拖拽 21/0（见 102）；G98 真实网关六任务 27/0 连续 3 次（见 103）；G99 视觉三阶段 mock 30/0（自动 include_image / never / 多图预算）+ 真实模型 `--headful --vision` 33/0（见 104）；G100 可玩垂直切片 `Null Signal` 真游戏进程 headless 50/0、真窗口 53/0、无作弊机器人 10/0 连续通关（见 105）**。本文把 [02-functional-spec.md](02-functional-spec.md) 的职责
> 变成可执行的验收、分工和阶段门。代码没跑过就不能写“通过”；测试替身通过不等于真机通过。

## 1. 测试分层

| 层 | 依赖 | 跑什么 | 何时跑 | 失败含义 |
|---|---|---|---|---|
| L0 静态 | 无 | `tools/check.py`（契约生成物 + Python 语法）、编译 | 每次提交 | 代码/契约漂移 |
| L1 单测 | `tests=yes` 测试二进制 | `engine/modules/agent/tests/` 纯逻辑：参数收敛、能力位、摘要、patch | 每次提交 | 逻辑错误 |
| L2 假服务端 | 无引擎 | ABI、能力位、错误码、确认门、取消 | 每次提交/改协议 | 契约错误 |
| L3 真机 | 真引擎 | 工具可见性、场景/资源/Undo、Runtime | 每阶段/合并前 | 集成错误 |
| L4 任务 | 真引擎 + 模型 | 10 个真实开发任务 | G5 起 | 产品能力不足 |
| L5 性能 | 真机 | dispatch/RTT/帧/patch/内存 | 每阶段 | 退化/预算超限 |

规则：

- L0/L1/L2 必须能在没有显示器、没有 API key 的机器上跑；
- L3 必须用真实引擎二进制，不能用 mock 代替“真机通过”；
- L4 的判据由脚本走 RPC 独立核对，不看模型自述；
- L5 必须保留修改前基线和原始样本；样本不足不报精确分位数。

## 2. 按职能域的验收矩阵

矩阵用例按域归属阶段执行；G0 只要求 [01-g0-contracts.md](01-g0-contracts.md) §4 的 10 项。
其余行在对应域落地时补跑，不能因为“代码里已经有函数”就跳过。

### 2.1 Core / 能力位

| 编号 | 用例 | 期望 |
|---|---|---|
| C1 | 只读档调用写工具 | 工具不可见；直接调用 `not_visible` |
| C2 | 写档调用危险工具 | 不可见；不能靠猜名字绕过 |
| C3 | 同一会话两个写事务 | 第二个 `busy`，不并行提交 |
| C4 | 取消后 200 ms | 不再有新工具开始 |
| C5 | 模块退出 | 无游戏子进程、无析构崩溃 |
| C6 | 游戏进程模式 | 3 档 × 20 断言：`mode=="game"`、`editor.*` 不可见、工具面按档位可见、不崩溃；`tests/c6_game.py` |

### 2.2 Tooling / ABI

| 编号 | 用例 | 期望 |
|---|---|---|
| T1 | 未知参数 | `invalid_params` + `param` |
| T2 | 类型错误 | 不隐式转换；给 `expected/got` |
| T3 | dry-run 写工具 | 文件 sha/场景节点数/进程列表不变 |
| T4 | 确认门重复使用 | 第二次 `unknown`，不产生第二次写 |
| T5 | 工具异常 | `internal`，不泄露堆栈 |
| T6 | 审计 | 可按 `call_id` 追到结果/undo_seq |

### 2.3 Workspace / Code

| 编号 | 用例 | 期望 |
|---|---|---|
| W1 | 读 `res://` / 裸相对路径 | 成功；`..` 逃逸拒绝 |
| W2 | 二进制/非 UTF-8 | `decode_failed`，不猜编码 |
| W3 | 1 MB 文本 patch | ≤30 ms（不含 flush；G0 无通用 fsync） |
| W4 | 外部改一个字节 | 整批 `conflict`，不写 |
| W5 | 同一 patch 第二次 | `already_applied`，sha 不变 |
| W6 | 多文件中途替换失败 | 已写文件恢复，整批失败 |
| W7 | 非法 Diff 上下文 | `invalid_patch`，不模糊匹配 |
| W8 | GDScript 语法错误 | 行列准确，不执行脚本 |
| W9 | Git 检查点 | 不改用户暂存区；恢复不覆盖冲突 |
| W10 | `workspace.symbols` | AST 符号含类/函数/变量/信号/常量/枚举/嵌套类；行列准确 |
| W11 | 符号缓存 | 二次查询 `cached_files=1`、`parsed_files=0`；写文件后失效重解析 |

### 2.4 Scene / Resource

| 编号 | 用例 | 期望 |
|---|---|---|
| S1 | 查询 1000 节点（热缓存） | p50 ≤5 ms / p99 ≤8 ms |
| S2 | `scene_path` 查询 | 不切换当前场景，不产生句柄 |
| S3 | 100 节点批量创建 | 一次 undo 全部回退（**G3a 已通过**） |
| S4 | 删除父节点后旧句柄 | `stale_handle`，不崩溃（**G3a 已通过**；资源句柄 G3b 已通过） |
| S5 | dry-run mutate | 节点数/属性不变（**G3a 已通过**） |
| S6 | 资源创建→挂载→保存→重开 | 引用仍有效（**G3b 已通过**） |
| S7 | 同路径两次 load | 会话内同一实例（**G3b 已通过**） |
| S8 | 导入失败 | 原资源 sha 不变、旧 `.import` 保留（**G3b 已通过**） |
| S9 | 100 次属性读写 | 无实例泄漏（**G3b 已通过 100 次写不增长 handle**） |

### 2.5 Editor / Runtime

| 编号 | 用例 | 期望 |
|---|---|---|
| E1 | 切屏/选中/命令 | 独立快照读到一致状态 |
| E2 | 连续 UI 操作 | 用户撤销栈不被污染 |
| E3 | headless 截图/菜单 | `unsupported`，不伪造 |
| R1 | 启动 3 次 | 无孤儿进程，端口/文件锁释放 |
| R2 | 超时 | 进程树被杀，`exit_code` 可读 |
| R3 | ready marker | 命中后 `status=ready` |
| R4 | 截图 | 真窗口非空，headless `unsupported` |
| R5 | 未注册游戏命令 | `not_found`，不反射 |
| R6 | 冻结时间 | `elapsed` 不变，`frame_count` 增长 |

### 2.6 LLM / Workbench

| 编号 | 用例 | 期望 |
|---|---|---|
| L1 | 未授权工具 | 模型看不到；调用 `not_visible` |
| L2 | 工具参数错误 | 模型收到 `fix`，能自我修正 |
| L3 | 同一错误两次 | 第二次换策略；不无限重试 |
| L4 | 取消 | 不再发请求；已发请求可中止 |
| L5 | 密钥 | 日志/结果/提交中不出现 |
| U1 | 流式输出 | 主线程 ≤1 ms/帧 |
| U2 | 10k 行轨迹 | 分页/虚拟化，不卡死 |
| U3 | 关闭面板 | agent/任务继续，不丢状态 |
| U4 | Diff 接受/拒绝 | 结果反映到下一次快照 |

## 3. 性能测量口径

每次性能结论必须写全：

```text
指标：dispatch latency / RTT / idle frame / patch / scene query / memory
样本：warmup N，measure M，重复 K 轮
环境：CPU/内存/OS/引擎 commit/构建类型/是否 headless
数据：文件大小、节点数、patch 行数、并发数
取值：p50/p95/p99/max；是否含网络/磁盘 fsync
基线：修改前 commit + 原始结果路径
```

G0 预算（见 01 §5）：

- dispatch p50 ≤30 µs / p99 ≤150 µs；
- runtime 本地端点 RTT p99 ≤20 ms（G0 单帧轮询，无外部协议；不含截图 PNG 编码/落盘）；
- idle p50 ≤20 µs / max ≤100 µs；
- 1 MB patch p50 ≤30 ms；
- scene 1000 节点热缓存 p50 ≤5 ms / p99 ≤8 ms；冷加载单列，不混入热缓存分布。

注意：

- `elapsed_ms` 是墙钟，不等于 CPU 时间；报告要区分；
- patch 计时默认不含 flush（Godot 4.8 无通用 fsync），但必须单独报告落盘耗时；
- 截图耗时用 `capture_p99_us` 单列，不混入 RTT；
- 空闲帧开销用“无 agent 流量”与“有 dock 但空闲”两组对比；
- 内存用进程 RSS + 模块分配统计；不把单次采样叫峰值；
- 优化必须同时复核正确性和边界，不能靠少做事/降精度。

G11 同机实测（100 节点 × 30 轮，见 [16](16-g11-native-bench.md)）：v2 读分发 p99 **57.41 ms**，高于上面的 20 ms RTT 预算；create/redo 客户端 p50 约 v1 的 2 倍。G12 复测（见 [17](17-g12-performance.md)）：紧凑 create p50 **10.85 ms** / p99 **12.73 ms**，读分发 p99 **8.06 ms**，全部进入预算；p50 仅与 v1 追平（1.07×），不得把“性能最强”写进对外材料。

## 4. 每次改动的 Definition of Done

### 4.1 文档/契约改动

- 相关 00/01/02/03 不矛盾；
- 新增/修改工具先改 `specs/tools/*.toml`，再跑 `tools/gen-tool-specs.py`；
  `register_tools.cpp` 是生成物，不手改；
- 旧名称/旧数字全部清理（用 grep 查）。

### 4.2 代码改动

- 编译通过（目标构建树、正确补丁）；
- 对应 L1/L2 测试通过；
- 涉及场景/资源/运行时，补 L3 真机用例；
- 性能敏感路径有前后数字；
- 无新增未登记依赖、无硬编码绝对路径、无密钥；
- 失败路径有测试，不只测 happy path。

### 4.3 交付证据

| 结论 | 必须附 |
|---|---|
| “编译通过” | 构建命令、构建树、退出码 |
| “测试通过” | 套件名、通过/失败数、已知 WARN |
| “真机通过” | 引擎路径/commit、启动模式、关键日志 |
| “性能达标” | 口径、样本、原始结果 |
| “修好了” | 复现用例、修复点、回归结果 |
| “外部阻塞” | 缺失条件、已完成替代验证、接续步骤 |

## 5. 阶段门

| 阶段 | 入口 | 出口证据 | 不通过时 |
|---|---|---|---|
| G0 | 01 契约冻结 | 01 §4 的 10 项 + 性能原始数据 | 不扩工具面 |
| G1 | G0 通过 | 能力位/确认/错误码/取消 L1 5 组 108 断言 + L2 假服务端 32 + L3 真机契约（05） | 不接模型 |
| G2 | G1 通过 | patch 冲突/回滚/诊断/CodeService 符号索引/Git 检查点 + search 过滤/分页 + `tools/check.py` 契约门；103 项真机 | 不做场景批量 |
| G3 | G2 通过 | 场景/资源 Undo 回归 + 句柄失效 + 版本冲突（按历史隔离）+ 信号连接/签名 + 节点组/实例化 + 批量 delete / 批量导入动态确认门；**G3a 场景/节点句柄/版本/信号/组/实例 187 项 + G3b 资源/导入 102 项已过** | 不做游戏控制 |
| G4 | G3 通过 | 游戏模式/收尸/命令桥 | 不做完整 Workbench |
| G5 | G4 通过 | 10 个真实任务 ≥9 + 独立证据 | 不发布 |
| G6 | G5 通过 | UI 帧预算 + Diff 接受/拒绝 | 不接外部 |
| G7 | G6 通过 | 外部客户端/打包/基准 | 不宣称 v2 完成 |
| G8 | G7 通过 | 编辑器动作 + 任务状态机 + 50 项真机 | 不接标准 MCP |
| G9 | G8 通过 | Tasks 面板 + 参数级回填 + 43 项真机 | 不跨重启持久化 |
| G10 | G9 通过 | `task.verify` 证据链 + `done` 转换 + 52 项真机 | 不做任务持久化 |
| G45 | G44 通过 | `task.cleanup` 条数/时间保留 + 当前计划保护 + 30 项真机 | 不做归档、导出或跨进程并发写保护 |
| G46 | G45 通过 | `animation.tree_graph blend.*` 节点/连接编辑 + `tree_query state` 回读 + 47 项真机 | 不做节点内部 blend 参数、BlendTree 作根 |
| G47 | G46 通过 | `task.cleanup archive_path` 归档 + 失败回滚 + 34 项真机 | 恢复由 G53 补上；不做压缩、加密或跨进程并发保护 |
| G48 | G47 通过 | `editor.view screenshot` 3D 固定视角/2D PNG + 相机恢复 + headless 12/真窗口 19 | 不返回 base64、不写场景、headless 无渲染输出 |
| G49 | G48 通过 | `editor.view click` 2D 归一化坐标 + press/release 注入 + 选中回读 + 空画布清空 + headless 15/真窗口 15 | 3D 点击由 G50、框选由 G51 补齐；仍不做拖拽/gizmo，不改场景与撤销栈 |
| G50 | G49 通过 | `editor.view click space=3d` + `viewport_index` + 射线选中 Node3D + headless 11/真窗口 11 | 框选由 G51 补齐；仍不做 gizmo 拖拽/Shift 多选，不改场景与撤销栈 |
| G51 | G50 通过 | `editor.view select_box` 2D/3D 两角点 + press/motion/release + 替换选择 + headless 16/真窗口 16 | 不支持 Shift 追加（G60 已补 `additive`）/反向框/gizmo，不改场景与撤销栈 |
| G52 | G51 通过 | `editor.view drag` 2D 起终点 + press/4 步 motion/release + 真实位移 + 编辑器撤销 + headless 13/真窗口 13 | 不做 3D gizmo 拖拽；Shift 追加由 G60 补；撤销 action 不带 `[agent] `，需 `agent_only=false` |
| G53 | G52 通过 | `task.cleanup restore_path/restore_ids` 归档恢复 + dry-run + 选择性 + 跳过已存在/重复/缺失 + 重启持久 + 27 项 | 不做 v1 导入/压缩/加密/跨进程写保护；恢复不重建 current_task |
| G54 | G53 通过 | `editor.view zoom` 2D 归一化锚点 + `WHEEL_UP/WHEEL_DOWN` + `steps` -16..16 + 前后 zoom 回读 + 3D/零档/越界拒绝 + headless 12/真窗口 12 | 只做 2D；不写撤销栈/不改 `scene_version`；缩放范围由编辑器 `ViewPanner` 决定 |
| G55 | G54 通过 | `editor.view translate` 单选 `Node3D` + `axis` x/y/z + `translate_distance` + `gizmo_scale` 复算 + press/motion/release + `before/after/delta` + dry-run + 工具模式恢复 + headless 17/真窗口 17 | 只做单轴定长位移；不做多选（缩放/旋转/平面由 G56–G58 补齐）；撤销需 `agent_only=false` |
| G56 | G55 通过 | `editor.view scale` 单选 `Node3D` + `axis` x/y/z + `scale_factor` + 缩放抓取球 + `scale_factor - 1` 换算 + press/motion/release + `scale_before/scale_after/delta` + dry-run + 工具模式恢复 + headless 20/真窗口 20 | 只做单轴正倍率缩放；不做多选/负倍率（旋转/平面由 G57/G58 补齐）；撤销需 `agent_only=false` |
| G57 | G56 通过 | `editor.view rotate` 单选 `Node3D` + `axis` x/y/z + `rotation_degrees` + gizmo 当前轴 + 直接旋转全局基 + `UndoRedo Rotate` + `rotation_before/rotation_after/angle_delta` + dry-run + headless 22/真窗口 22 | 只做单轴 ±180°；不做平面旋转/任意轴/多选/拖拽手势；撤销需 `agent_only=false` |
| G58 | G57 通过 | `editor.view translate/scale` 单选 `Node3D` + `axis` xy/xz/yz + gizmo 平面两轴 + 直接位移/局部缩放 + `UndoRedo Translate/Scale` + `plane/direct` + `before/after/delta` + dry-run + headless 24/真窗口 24 | 只做固定对角线方向与整体倍率；不做平面旋转/任意平面/多选；撤销需 `agent_only=false` |
| G59 | G58 通过 | `editor.view translate/scale/rotate` 多选 `Node3D` + 顶层选择 + 多选直接变换 + 旋转绕 gizmo pivot + 单个 `UndoRedo` 覆盖全部 + `count/multi/nodes` + dry-run + 单选路径不回归 + headless 26/真窗口 26 | 只处理顶层 `Node3D`；Shift 追加由 G60 补；不做任意平面/负倍率/individual origins；撤销需 `agent_only=false` |
| G60 | G59 通过 | `editor.view click/select_box additive` + click 普通点击后补回原顶层选择 + select_box 跳过清空并带 Shift + 2D/3D 追加 + dry-run 不改选择 + `additive/retained_count` + headless 36/真窗口 36 | 只追加不切换取消；click 按顶层选择；框选仍只选完整落在矩形内的节点 |
| G61 | G60 通过 | `editor.view lock/unlock/group/ungroup` + 当前 2D/3D dock 快捷键按钮 + 原生选择命令 + `state.selection` 回读 + 幂等短路 + 空选择拒绝 + dry-run + 2D `edit_pivot/list_select` + headless 43/真窗口 43 | 3D 只处理 `Node3D`、2D 只处理 `CanvasItem`；3D `list_select` 由 G63 补上；撤销需 `agent_only=false` |
| G62 | G61 通过 | `resource.import all=true` + 递归资源树 + `ResourceFormatImporter` 过滤 + `limit` 1–20000 + 扫描中 `precondition_failed` + dry-run 预览 + 异步 `task_id` + 大任务 compact 状态 + headless 23/真窗口 23 | 只处理当前资源树中的源文件；新写文件需先让编辑器扫描；不做导入选项批量矩阵 |
| G63 | G62 通过 | 3D `list_select` + `ListSelect` 图标触发原生按钮 + accessibility/tooltip 回退 + `supported` 补项 + dry-run 不改模式 + headless 16/真窗口 16 | 只切工具模式；点击节点后的候选弹窗仍归 `editor.ui`；上游改按钮位置/图标时可能退化为 `unsupported` |
| G64 | G63 通过 | 14 项能力契约 + 62 工具 + `scene.batch`/`engine.render`/`engine.relaunch` + 音频 DSP/逐 send 增益 + 材质预览 + 事件持久化 + 任务进度/归档压缩加密 + headless 43/真窗口 44 | Object 参数 resource 分支有正向夹具、node 分支无；3D drag 不保证 gizmo 变换；`scene.batch` 非原子；日志只扫一层；归档压缩/加密互斥；`engine.relaunch` 实际 spawn `--version`，固定 `--editor`、`quit_current=true` 未测；`engine.render` 不持久化 |
| G65 | G64 通过 | `engine.object attach/inspect` + node/resource/editor-only singleton 借入 + 返回值自动句柄 + attached 动态确认 + `raw/undo_recorded=false` + 69 项真机 | 编辑器内自定义脚本方法需 `@tool`；非 `@export` 变量不进属性表；raw 写/调用不进撤销栈；只读判定是前缀启发式；自动句柄单次≤64、句柄表≤256；editor-only，不覆盖游戏进程对象 |
| G66 | G65 通过 | `runtime.object` tree/attach/inspect/get/set/call/release/list + `runtime.command list/describe` + `runtime.input` key/mouse_button/mouse_motion/mouse_wheel + 动态确认 + 直接端点 60/工具层 19 | 游戏对象写/调用 raw 不进 Undo；不覆盖 OS 级全局输入/窗口外点击/进程内存；`runtime.object` only game endpoint；`runtime.input` 只发 Godot 事件，消费与否要回读状态 |
| G67 | G66 通过 | `runtime.ui` query/click（path/name/text/type/visible/depth/limit + hidden/disabled/ignore/zero_size/subviewport 拒绝 + outside-viewport 仅桌面窗口校验 + dry-run）+ `runtime.input kind=drag`（from/to/steps/button，approach→press→N motion→release，关闭累积输入）+ headless 43 / 真窗口 43 / 工具层 17 | 只支持根视口 `Control`；不做遮挡检测，点击成功不等于业务成功；不覆盖 3D 拾取、SubViewport、OS 级输入；headless 视口 2×2，点击需补 hover 通知；拖拽步数依赖关闭 accumulated input |
| G68 | G67 通过 | `runtime.capture` 每次刷新截图（默认唯一路径/`save_to` 沙箱/`max_width`/headless 拒绝）+ `runtime.pick`（Camera3D 射线 + `intersect_ray` + mask/exclude/areas/bodies/max_distance）+ `runtime.input` keys/joypad_button/joypad_motion/hold_ms/path drag + `runtime.wait` frames/milliseconds/command/property + timeout + 直接端点 headless 36 / 真窗口 43 / 工具层 30 | 截图只覆盖根视口，不含 SubViewport/离屏；pick 只覆盖 3D 物理，不做像素颜色/遮挡可见性；输入成功仅代表事件注入，业务需回读；`wait` 是主线程轮询、不监听引擎 signal，最长 60 s |
| G69 | G68 通过 | `runtime.capture/pick` 增加 `viewport` 路径（默认根视口）：指定 `SubViewport` 截图、按其尺寸归一化坐标、用 `find_world_3d()` 拾取独立物理世界；非法/非 Viewport 路径拒绝；夹具 160×90 SubViewport；headless 7 / 真窗口 9 / 工具层 7 | 只支持场景树内已渲染的 Viewport，不抓离屏纹理/外部窗口；SubViewport 不持续渲染可能旧帧；pick 仍只回答第一个 3D 物理命中；runtime.input 坐标仍只按根视口 |
| G70 | G69 通过 | `runtime.input` 的鼠标 press/wheel/motion/drag 增加 `viewport`，按目标视口归一化；根视口走 `Input::parse_input_event`，子视口走 `Viewport::push_input(event, true)`；每视口独立指针状态；`runtime.ui.click` 支持 SubViewport Control；headless 15 / 真窗口 15 / 工具层 10 | 只支持场景树内真实 Viewport；不做 SubViewportContainer 屏幕坐标映射；不发送 OS 级事件；键盘/手柄仍全局 `Input`；`runtime.ui` 只处理 Control |
| G71 | G70 通过 | `runtime.input viewport` 接受 `SubViewportContainer`，按容器尺寸归一化并按 `stretch/shrink` 映射；key/keys/joypad 可走目标视口；`capture/pick` 也接受容器；`hold_ms` 向同一视口释放；直接 headless 32 / 真窗口 33 / 工具层 13 | 容器必须恰好一个子视口；非 stretch 越界拒绝；`action` 仍全局；`push_input` 不更新全局 action 状态；不发送 OS 级事件 |
| G98 | G97 通过 | `tests/real_model_e2e.py` 真实网关六任务（读/搜/查/写/3D rotate/长程 undo），27 项判据读 `AgentHost`/场景状态；`auto/deepseek-v4.1-flash` 连续 3 次 27/0；密钥子进程环境；3D 单步预算避开长历史 400 | 外部网关故障/额度不算代码回归；默认六任务不发图；3D 只断言一次 ±30° 变换与 undo，不替代 G97 的拖拽语义 |
| G99 | G98 通过 | 视觉开启时模型调用 `editor.view action=screenshot` 自动补 `include_image=true`（显式 `false` 尊重）；`extract_tool_image()` 提取 `data.base64`/`data.preview.base64`，作为请求级 `image_url` user 消息发送，不进 ChatStore；多图按 `max_images_per_step` 在入队时裁剪，`images_dropped` 只计真正丢弃；三阶段 mock 30/0（multi 2 图、never 0 图、budget 1 图丢 1）、G48 12/22、G5 PASS、真实模型 `--headful --vision` 33/0 | 只发工具结果里的静态图，不含用户上传/视频/PDF；headless 无截图；单张 12 MiB 字符上限；`auto` 与 `always` 当前等价 |
| G11 | G10 通过 | v1/v2 同机基准 + 50 节点闭环 44 项 + 性能预算判定（16） | 不扩 animation/tilemap/audio 域 |
| G12 | G11 通过 | IO 线程 + 紧凑 create + `external/stats` + 20 ms p99 复测（17） | 不做多客户端压测、不宣称全面最快 |
| G13 | G12 通过 | 非阻塞写回 + 8 MiB 待发上限 + 第二客户端显式拒绝 + 短读修正 + 14 项真机（18） | 不扩 animation/tilemap/audio，不做多客户端 |
| G14 | G13 通过 | `animation.query` + `animation.mutate` 高层读写、单 action 撤销、默认/新库、保存重开、66 项真机（19） | 不做播放动作、audio 轨道 key、播放中编辑保持、1000+ 关键帧压力 |
| G15 | G14 通过 | `tilemap.query/mutate` + `gridmap.query/mutate`、批量 cell、dry-run、base_version、引用校验、保存重开、113 项真机（20） | 不做自动图块/地形、随机填充、TileMap 多层跨层批量、超大 used cell 压力 |
| G16 | G15 通过 | `audio.query/mutate/layout`、总线/效果器批量、dry-run、布局保存/加载、确认门、106 项真机（21） | 不做效果器参数、总线 send 路由、播放控制；回滚分支未构造真机失败 |
| G17 | G16 通过 | `material.query/mutate`、ShaderMaterial uniform、深层路径、影子材质校验、journal 回滚、保存确认门、112 项真机（22） | 不做材质导入、贴图导入设置、预览渲染、`resource.material.*` 单步工具 |
| G18 | G17 通过 | `logs.query`、2000 行环、三级别、`since_seq`、尾部截断、ANSI/C0 清洗、31 项真机（23） | 不做日志文件读取、清空、多进程聚合、结构化 backtrace；环溢出未构造 2000+ 行真机用例 |

任何阶段不得用“工具数量”替代“任务成功率”。

## 6. 职能分工（RACI）

| 职能 | 负责（R） | 必须咨询（C） | 验收（A） | 知会（I） |
|---|---|---|---|---|
| Core/能力位 | Core owner | Tooling/Security | Tech lead | 全体 |
| Tooling/ABI | Tooling owner | 各域 owner | Core owner | 全体 |
| Workspace/Code | Workspace owner | Tooling/Scene | Tech lead | LLM owner |
| Scene/Resource | Scene owner | Tooling/Undo | Tech lead | Workspace owner |
| Editor/Runtime | Runtime owner | Core/Scene | Tech lead | UI owner |
| LLM/Context | LLM owner | Tooling/Security | Product owner | 全体 |
| Workbench/UI | UI owner | LLM/Core | Product owner | 全体 |
| Protocol/External | Protocol owner | Tooling/Core | Tech lead | Rust owner |
| Quality/Release | QA owner | 全体 | Tech lead | 全体 |

小团队可以一人兼多职，但**验收人不能是同一改动的唯一实现者**；至少做一次独立复核。

## 7. 风险登记

| 风险 | 影响 | 早期信号 | 缓解 |
|---|---|---|---|
| C++ 模块与引擎版本漂移 | 编译/崩溃 | 上游 API 变更 | 固定 commit + patch + 编译门 |
| 主线程被长任务阻塞 | 编辑器卡死 | 帧时间飙升 | 异步任务/进度事件/超时 |
| 文件覆盖用户改动 | 数据丢失 | 冲突未检测 | hash/mtime + 原子替换 + 备份 |
| 场景改动绕过 Undo | 用户无法回退 | undo 栈缺步骤 | 统一 Undo 接缝 + 负向测试 |
| 进程孤儿 | 端口/文件锁 | 重复启动失败 | run_id 注册 + 退出清理 + 进程树 kill |
| 模型滥用危险工具 | 安全事故 | 未授权工具可见 | 能力位 + 确认门 + 默认只读 |
| 上下文膨胀 | 质量下降/成本 | token 飙升 | 工具结果裁剪 + 摘要 + 分页 |
| UI 卡顿 | 体验差 | 刷新整块重建 | 快照 + 序列号 + 增量 |
| 测试只测 happy path | 上线回归 | 失败路径无用例 | 每域负向矩阵 |
| 文档与代码漂移 | 接手指错 | 名称/数字不一致 | 文档门 + grep + 阶段审计 |

## 8. 必须补的 ADR

实现前至少补以下决策记录（一页一篇）：

1. 为什么 v2 用 orphan 分支而不是新仓库；
2. 为什么核心仍是 C++ 模块，Rust 只做侧车；
3. 为什么内部 ABI 不用 JSON；
4. 能力位命名与继承规则；
5. Runtime 进程模型与收尸策略；
6. 游戏命令桥的注册 API 与权限边界；
7. 文件 patch 的原子性与备份策略；
8. 场景句柄租约与失效策略；
9. 外部协议是否兼容 v1；
10. 截图/日志保留周期与磁盘上限。

## 9. 交接格式

每次阶段结束，在 `HANDOFF.md` 更新：

```text
阶段：G?
状态：done / partial / blocked-external / failed
完成：...
证据：命令 + 结果 + 路径
未完成：...
阻塞：缺少什么、下一步
风险：...
```

不要把“计划”“正在做”“已验证”混在一行；不要用“基本完成”。


## 10. G101 专业下限门槛

G101 在 G100 的规则上增加八波、双 boss、NORMAL/HARD、真实资产、Windows 导出与平台级 QA。判据分五层，任何一层未过都不能对外说“达到专业下限”：

| 层 | 判据 | 证据位置 |
|---|---|---|
| 规则/UI/存档 | `tests/g101_professional_floor.py` 全 PASS，0 FAIL | 运行输出；`docs/106` 第 9 节 |
| 真窗口 | `--headful` 截图 1280×720、>30 KB、非纯色 | `user://agent/g101/title.png`、`play.png` |
| 无作弊通关 | `tests/g101_playthrough.py --policy kiter` 或发布包 `tests/g101_autoplay.py` 真实 victory、wave 8、hp>0、score>0、300≤run_time≤480 | 运行输出；发布包 **421.8 s（12/0）**，`docs/106` §9.5 |
| 导出包 | `tests/g101_export.py`：干净目录 selftest、单文件、尾部 GDPC、无泄漏/脚本错误 | 运行输出；**16/0**，包 **68,088,208 B** |
| 真人试玩 | 3 名真人、表单完整、至少 2 人 NORMAL 通关且时长 5–8 分钟 | `docs/107` 与 `docs/playtests/`；没有就写未完成 |
