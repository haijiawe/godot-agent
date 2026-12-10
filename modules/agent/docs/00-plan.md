# v2 计划：原生 Agent 工作台

> 状态：**G0–G174 已完成；当前工具面 127 个产品工具 / 12 个能力位（T1 39 / T2 59 / T3 29）；G100–G174 的产品层、引擎研发闭环与游戏切片证据见 docs/108–180**。G122 把 LLM HTTP/SSE 移入 `LlmStream` worker 线程（`docs/128`）；G123 给外部桥加按 token 的持久化固定窗口配额（`docs/129`）；G124 给外部桥加 mTLS 与证书热轮换，并带一个 `core/crypto` 引擎补丁（`docs/130`）；G125 把配额账本改成 `.tmp` + rename 的崩溃恢复，并对损坏账本 fail-closed（`docs/131`）；G126 补计划修复轮/预算停止真机验收，并让 Workbench 显示停止原因（`docs/132`）；G127 给停止卡加“重试上一条 user”动作，截断失败轮后重新请求（`docs/133`）；G128 补 Workbench 视觉开关与 `EditorSettings` 恢复（`docs/134`）；G129 补上下文面板的选中节点、当前脚本与最近场景（`docs/135`）；G130 补结果区工具截图缩略图与详情大图（`docs/136`）；G131 补 Workbench 每步图片预算（`docs/137`）；G132 补失败工具调用重试与外部 `ui_command retry`（`docs/138`）。G133 补按会话资源面板：从 `tool_calls` 提取场景/脚本/图片路径，Workbench `Resources` 页按最新优先展示并定位文件系统（`docs/139`）。G134 让外部 `ui_command retry` 接受 `chat_id`，可替后台会话重试而不切换 active 会话（`docs/140`）。G135 给外部桥加远程绑定鉴权门：非回环必须 16+ 字符 token 与 TLS cert/key，mTLS 可选（`docs/141`）。G136 让 `capabilities.tools=false` 时 LLM 请求不携带工具 schema（`docs/142`）。G137 给 LLM 加同 endpoint 备用模型，一次失败自动降级并写入 Workbench 设置（`docs/143`）。G138 给每个会话加每分钟模型请求上限，超限不发 HTTP（`docs/144`）。G139 让资源面板同时扫描工具结果，工具返回里才出现的文件也进 `Resources` 页（`docs/145`）。G140 给结果区缩略图加 mtime/size 键缓存与 1024 像素上限，卡片和详情共享同一份纹理（`docs/146`）。G141 给一次提问加跨步骤的图片总预算，超过 `max_images_per_turn` 的截图入队即丢，并在请求前二次修剪（`docs/147`）。G142 让失败工具调用在重试前可编辑参数，详情窗 JSON 编辑器与 `ui_command args` 会同步改写 assistant `tool_calls` 历史（`docs/148`）。G143 给外部桥加 per-client token 表与 `reload_external_clients`：initialize 返回 `clientId`，运行中删除/轮换 token 会立即吊销旧连接，`external/stats` 暴露活跃客户端（`docs/149`）。G144 把持久配额 key 改为客户端身份优先，client token 模式下每个 id 独立桶，legacy token/匿名维度不变（`docs/150`）。G145 给引擎内 LLM 加显式开启的精确响应缓存：完整请求体 SHA-256、TTL/LRU、只缓存无工具调用/无图片/无工具历史的最终回答，命中不发 HTTP 但走正常完成路径，trace 记录 `cache_hit` 与节省 token（`docs/151`）。G146 给外部桥加 per-client 策略：`allow_tools` 精确/前缀白名单、`quota_limit` 覆盖连接窗口与持久桶、`expires_at` 每请求拒绝与 reload 吊销；`tools/list` 保持共享快照，`agent/ui_command` 需显式白名单；G146 40/0，G143/G144/G7/G115 PASS（`docs/152`）。G88 补 `skeleton.mutate`、`gi.bake`、`mesh.mutate` 的 surface 材质/删除与受限 `runtime.script`；`tests/g88_engine_surface.py` 44/0、`tests/g88_runtime_script.py` 13/0，见 `docs/93-g88-skeleton-gi-script.md`。G89 补运行时音频/动画：`runtime.audio`（总线与三种 AudioStreamPlayer 的 state/bus/play/stop）与 `runtime.animation`（AnimationPlayer 的 state/play/seek/stop/queue），均为 T3、dry-run、动态确认；`tests/g89_runtime_audio_animation.py` 29/0，见 `docs/94-g89-runtime-audio-animation.md`。G90 把 `runtime.animation` 扩到 AnimationTree：`tree_state/tree_set/tree_start/tree_travel/tree_next/tree_stop`，参数类型校验、dry-run、动态确认与根状态机控制；工具面仍 113、T3 26；`tests/g90_runtime_animation_tree.py` 32/0，见 `docs/95-g90-runtime-animation-tree.md`。G91 补 MultiMesh 资源语义：`multimesh.mutate` 的 create/load/get/set/instances_set/clear/save，批量实例变换/颜色/自定义数据、格式前置检查、确认门与保存；工具面 113→114、T2 50、T3 26；`tests/g91_multimesh.py` 窗口 35/0（headless 32/0，5 项渲染回读跳过），见 `docs/96-g91-multimesh.md`。G92 补 `scene.mutate` 的 `duplicate`：复制当前编辑场景任意非根子树（组/脚本/信号/子节点），支持显式父节点、根属性覆盖、重名自动后缀、dry-run 与单 action Undo/Redo；工具面仍 114、T2 50、T3 26、能力位 12；`tests/g92_scene_duplicate.py` headless/窗口各 27/0，G3 187/0、G64 53/0、G65 75/0、G76 167/0，见 `docs/97-g92-scene-duplicate.md`。G93 补 `curve.mutate`（Curve/Curve2D/Curve3D 的 create/load/get/set/points_set/point_add/point_set/point_remove/clear/sample/save）与 `scene.signal`（节点信号存在性/参数个数校验、T3、dry-run、确认门、`emit_signalp` 实发）；工具面 114→116、T2 51、T3 27、能力位 12；`tests/g93_curve_signal.py` headless/窗口各 54/0，G3 187/0、G64 53/0、G65 75/0、G76 167/0、G80 21/0、G88 44/0、G91 32/0、G92 27/0，见 `docs/98-g93-curve-signal.md`。G94 补 `scene.create`（从零建 `.tscn/.scn`、Node 派生根类型、可选打开、开放场景冲突保护、已有文件动态确认门）与 `runtime.wait mode=signal`（游戏进程内部 `runtime.signal watch/poll/unwatch`，等待节点信号一次触发并返回参数）；工具面 116→117、T2 51→52、T3 27、能力位 12；`tests/g94_scene_create_wait.py` 36→43/0（补 `.scn`、抽象根类型、非场景扩展名、dry-run 覆盖边角），见 `docs/99-g94-scene-create-wait-signal.md`。G95 给 `resource.save` 增加 `compress`：`.res` 走 `FLAG_COMPRESS` 写压缩二进制（文件头 `RSCC`），`.tres` 仍写文本；工具面仍 117、T2 52、T3 27、能力位 12；`tests/g95_resource_save_compress.py` 15/0，见 `docs/100-g95-resource-save-compress.md`。G96 把 `scene.batch` 的 `kind` 扩到 `node`：跨 1..32 个 `.tscn` 执行 `set/add/remove/rename/move`，沿用 `atomic=true` 两阶段准备、保存失败按原始字节回滚；工具面仍 117、能力位 12；`tests/g96_scene_batch_nodes.py` 24/0，见 `docs/101-g96-scene-batch-nodes.md`。G97 把 `editor.view drag deterministic` 扩到 rotate/scale：`gizmo=translate|rotate|scale`，rotate 环采样命中、scale 手柄命中，复用既有 `rotate/scale` 与单 action UndoRedo；工具面仍 117、能力位 12；`tests/g97_editor_rotate_scale_drag.py` 21/0，见 `docs/102-g97-editor-rotate-scale-drag.md`。G0 最小闭环 10/10；G1 内核（L1 5 组 / 108 断言 + L2 32 + 当前 L3 83）；G2 工作区（103 项）；G3a 场景 187 项、G3b 资源与导入 102 项；G4 游戏控制；G5 引擎内 LLM mock 52 项；G6 Workbench 26 项；G7 外部 NDJSON 与发布包；G8 编辑器域/任务域新增 `editor.open/selection/undo` 与 `task.plan/status`，真机 50 项；G9 增加 Tasks 面板与任务步骤 `match` 参数级回填，真机 43 项；G10 新增 `task.verify`，用成功工具调用 `call_id` 作为验收证据，验收全过进入 `done`，真机 52 项；G11 完成 v1/v2 同机基准与 50 节点真实闭环（44 项 PASS），结论是 v2 原生核心与 v1 同量级、外部批量路径和尾部延迟仍需优化；G12 落地真实 IO 线程、`scene.mutate` 紧凑 `count/name_prefix` create 与 `external/stats`，100 节点 × 30 轮紧凑 create p50 10.85 ms / p99 12.73 ms、读分发 p99 8.06 ms，进入 20 ms RTT 预算；G13 把外部桥写回改成非阻塞 `put_partial_data` + 8 MiB 待发上限，显式拒绝第二客户端，并修正 `get_partial_data` 短读追加，真机 14 项；G14 新增 `animation.query` / `animation.mutate` 高层动画读写，批量轨道/关键帧单 action 撤销，真机 66 项（见 19）；G15 新增 `tilemap.query/mutate` 与 `gridmap.query/mutate`，按 cell 批量铺/擦、TileMapLayer/TileMap/GridMap 单 action 撤销，真机 113 项（见 20）；G16 新增 `audio.query/mutate/layout`，批量总线与效果器、dry-run、布局保存/加载确认门，真机 106 项（见 21）；G17 新增 `material.query/mutate`，按路径/句柄读材质、ShaderMaterial 短 uniform 与点号深层路径批量写入、影子材质校验、journal 回滚与保存确认门，真机 112 项（见 22）；G18 新增 `logs.query`，进程内 2000 行环形缓冲、info/warning/error 过滤、序号游标与 ANSI/控制字符清洗，真机 31 项（见 23）；G19 新增 `script.run` 与 `logs.file`，进程内脚本实例化/单方法调用与固定日志文件尾部读取，真机 38 项（见 24）；G20 新增 `engine.classdb` 与 `engine.call`，ClassDB 列表/描述与一次性实例化调用，不引入持久对象句柄，真机 50 项（见 25）；G21 新增 `editor.ui_query/edit/act`，编辑器 UI 查询、控件赋值/选择与按钮/菜单/对话框动作，真机 56 项（见 26）；G22 新增 `animation.playback`，播放/定位/停止/队列与 `position_ms`，真机 33 项（见 27）；G23 新增 `engine.object`，会话级持久引擎对象 create/get/set/call/release/list，真机 57 项（见 28）；G24 不新增工具，在 `audio.query` 增加 `include_parameters` 效果器参数回读，在 `audio.mutate` 增加 `bus.set send` 与 `effect.add/effect.set properties`，参数类型/范围校验、send 自环/反馈环拦截、整批影子模型与布局快照回滚，真机 79 项（见 29）；G25 新增 `animation.tree_query` 与 `animation.tree`，读 AnimationTree 状态机/transition/parameters/playback 并做 start/travel/next/stop，真机 55 项（见 30）；G26 新增 `animation.tree_graph`，对根状态机的 state/transition 做增删改，副本校验 + 单 action `UndoRedo` + dry-run，真机 65 项（见 31）；G27 不新增工具，在 `animation.query/mutate` 补 audio 轨道与关键帧，支持 `use_blend`、stream 路径与 offsets、保存重开，真机 36 项（见 32）；G28 新增 `audio.playback`（play/seek/stop）与 `audio.query include_players`，三种播放器快照、dry-run、editor-only，真机 51 项（见 33）；G29 在 `audio.mutate` 增加 `effect.move`，效果器链重排并保留 `enabled`，不新增工具，真机 27 项（见 34）；G30 让 `transition.set` 支持换 `from`/`to` 端点并保留字段/索引，真机 26 项（见 35）；G31 增加 `tilemap.mutate cells.random_fill`，seed 确定性随机填充与随机擦除，真机 35 项（见 35）；G32 新增 `logs.clear`，清空进程内日志尾部但不回退 `next_seq`，dry-run 与清空后游标语义真机 21 项（见 36）；G33 给 `gridmap.mutate` 增加 `cells.random_fill`，seed 确定性、item 池、orientation 与随机擦除，真机 29 项（见 37）；G34 新增 `engine.quit`，`runtime.control` / T3 / 确认门 / dry-run，`exit_code` 0..255，真机 16 项（见 38）；G35 验证 legacy TileMap 多层跨层批量，一次调用混排三层、单 action undo/redo，真机 28 项（见 39）；G36–G40 补项目设置、任务持久化、编辑器视图、嵌套动画参数与导入设置；G41 让 `tilemap.mutate/gridmap.mutate` 支持 1–16 个节点同批操作、整批校验与单 action undo，真机 36 项（见 45）；G42 给 `tilemap.mutate` 增加 `cells.terrain_connect/path` 地形自动铺设，副本模拟选块、单 action undo，真机 34 项（见 46）；G43 外部桥新增事件订阅与实时日志推送，不新增工具，真机 15 项（见 47）；G44 让 `tilemap.mutate/gridmap.mutate` 支持 `targets` 逐节点不同 operations，整批校验、单 action undo，真机 46 项（见 48）；G45 新增 `task.cleanup` 任务保留上限并保护所有会话的当前计划，真机 30 项；G46 在 `animation.tree_graph` 增加 `blend.*`，编辑 BlendTree 内部节点/位置/连接，`animation.tree_query` 可按 `state`/`machine_path` 回读，真机 47 项；G47 给 `task.cleanup` 增加 `archive_path`，删除前归档到 `user://agent/` JSON，归档失败回滚，真机 34 项；G48 给 `editor.view` 增加 `screenshot`，3D 固定视角/2D PNG、相机恢复、`include_image` 可选 base64 与 headless 拒答，headless 12/真窗口 22 项；G49 给 `editor.view` 增加 `click`，按归一化坐标向 2D 视口注入左键并回读选择，`state` 补画布几何，headless 15/真窗口 15 项；G50 把 `click` 扩展到 3D 视口，按 `viewport_index` 注入左键并回读选择，headless 11/真窗口 11 项；G51 新增 `editor.view select_box`，用两个归一化角点向 2D/3D 视口注入 press/motion/release 并按矩形框选，headless 16/真窗口 16 项；G52 新增 `editor.view drag`，在 2D 视口注入 press→motion→release 拖动选中节点并进入编辑器撤销栈，headless 13/真窗口 13 项；G53 给 `task.cleanup` 增加 `restore_path/restore_ids`，把归档任务恢复回任务库，dry-run/选择性恢复/跳过已存在/重启持久 27 项；G54 给 `editor.view` 增加 `zoom`，按归一化锚点向 2D 视口注入滚轮，`steps` -16..16 正放负缩，回读 `zoom_before/zoom_after`，headless 12/真窗口 12 项；G55 给 `editor.view` 增加 `translate`，按 3D gizmo 世界轴与 `translate_distance` 位移单选 `Node3D`，复算 `gizmo_scale`、注入 press/motion/release、返回 `before/after/delta`，撤销走 `agent_only=false`，headless 17/真窗口 17 项；G56 给 `editor.view` 增加 `scale`，按 3D gizmo 抓取球与 `scale_factor` 换算轴位移缩放任一单选 `Node3D`，返回 `scale_before/scale_after/delta`，撤销走 `agent_only=false`，headless 20/真窗口 20 项；G57 给 `editor.view` 增加 `rotate`，按 gizmo 世界/局部轴与 `rotation_degrees` 直接旋转单选 `Node3D`，提交 `UndoRedo Rotate`，返回 `rotation_before/rotation_after/angle_delta`，撤销走 `agent_only=false`，headless 22/真窗口 22 项；G58 让 `editor.view translate/scale` 的 `axis` 支持 `xy/xz/yz`，用 gizmo 平面轴做直接位移/局部缩放并提交 `UndoRedo`，返回 `plane/direct` 与前后值，撤销走 `agent_only=false`，headless 24/真窗口 24 项；G59 让 `translate/scale/rotate` 一次作用于多个顶层选中 `Node3D`，多选走直接变换、旋转绕 gizmo pivot，返回 `count/multi/nodes`，单个 `UndoRedo` action 覆盖全部节点，headless 26/真窗口 26 项；G60 让 `editor.view click/select_box` 支持 `additive` 追加选择，click 用普通点击后补回原顶层选择，select_box 跳过清空并用 Shift 框选追加，headless 36/真窗口 36 项；G61 给 `editor.view` 增加 `lock/unlock/group/ungroup`，按当前 2D/3D 编辑器 dock 内的快捷键按钮触发原生选择命令，`state` 回读 `selection` 的 `locked/grouped`，并补 2D `edit_pivot/list_select` 工具模式，headless 43/真窗口 43 项；G62 让 `resource.import` 支持 `all=true` 全工程扫描，递归资源树、按 `ResourceFormatImporter` 过滤、`limit` 1–20000、扫描中拒绝、dry-run 预览、live 异步任务与大任务 compact 状态，headless 23/真窗口 23 项；G63 给 `editor.view tool_mode` 的 3D 模式补 `list_select`，按 `ListSelect` 图标触发原生工具栏按钮，`supported` 与 dry-run 同步，headless 16/真窗口 16 项；G64 补十四项能力（AnimationTree Object 参数/播放中编辑/状态机类型、DSP 与逐 send 增益、材质预览、3D 拖拽、`scene.batch`、日志聚合、事件持久化、任务进度、归档压缩/加密、`engine.relaunch/render`），headless 43/真窗口 44 项；G65 把 `engine.object` 扩展为统一对象层，新增 `attach/inspect`，可借入编辑场景节点、`res://` 资源与 editor-only Engine 单例，原有 get/set/call/release/list 对同一句柄生效，attached 写/调用走动态确认且不进撤销栈，真机 69 项。G66 新增 `runtime.object` 游戏对象层、`runtime.command list/describe` 与 `runtime.input` 原生键鼠：游戏场景树/句柄/实时属性/脚本方法、命令 schema 发现、键/鼠标按键/移动/滚轮，直接端点 60/0、真实工具层 19/0。G67 新增 `runtime.ui` 的实时 Control 查询与路径化点击，并给 `runtime.input` 增加 `kind=drag` 原子拖拽，直接端点 headless 43/0、真窗口 43/0、真实工具层 17/0。G68 新增 `runtime.capture` 每次刷新截图、`runtime.pick` 3D 物理拾取、`runtime.input` 组合键/手柄/`hold_ms`/路径拖拽与 `runtime.wait` 条件轮询，直接端点 headless 36/0、真窗口 43/0、真实工具层 30/0（见 72）。G69 给 `runtime.capture/pick` 增加 `viewport` 参数，可抓/拾取指定 `Viewport`/`SubViewport`，headless 7/0、真窗口 9/0、工具层 7/0（见 73）。G70 让 `runtime.input` 的鼠标事件与 `runtime.ui.click` 按目标 `Viewport` 注入本地坐标，SubViewport 内 Button 已真机点中，headless 15/0、真窗口 15/0、工具层 10/0（见 74）。G71 又让 `runtime.input/capture/pick` 接受 `SubViewportContainer`，key/keys/joypad 可走目标视口，直接 headless 32/0、真窗口 33/0、工具层 13/0（见 75）。G76 补 27 个工具：`project.query/plugin/create`、`export.preset/run`、`resource.references/relocate/delete`、`navigation.query/bake`、`physics.query/mutate`、`world.query/mutate`、`particles.query/mutate`、`theme.query/mutate`、`localization.query/mutate`、`test.run`、`runtime.stats`、`git.status/diff/log/commit`、`script.rename_symbol`，工具面 67→94，能力位仍 12；`tests/g76_tools.py` 85/0，覆盖真实导出预设、引用重写/回滚门、导航烘焙出多边形、物理/环境/粒子真写、主题/本地化保存回读、测试 pass/fail、多文件重命名、Git commit 与运行时统计（见 82）。G77 补 4 个工具：`debug.state`（调试服务器/会话/断点/栈位置/错误计数）、`debug.control`（启停服务器、设置/清除断点、continue/next/step/out/break）、`runtime.profile`（游戏端点逐帧历史聚合，上限 240 帧）、`script.format`（GDScript 行尾空白/连续空行/末尾换行保守格式化，dry-run/确认/回滚），工具面 94→98，能力位仍 12；`tests/g76_tools.py` 扩到 103/0，G1 83、G2 103、G3 187、G64 43、G65 69、C6 3/3 全过（见 83）。G78 补引擎硬缺口：`project.input`（InputMap 动作与键鼠/手柄事件，写回 `project.godot`）、`project.autoload`（注册/删除 autoload 并持久化）、`scene.query include_connections`（编辑场景持久信号 + PackedScene 连接图）、`physics.query action=ray`（2D/3D 射线命中）、`navigation.query action=path`（2D/3D 烘焙图寻路），工具面 98→100，能力位仍 12；`tests/g76_tools.py` 140/0，G1 83、G2 103、G3 187、G64 43、G65 69、C6 3/3 全过（见 84）。G79 补剩余窄口：`physics.query action=point/shape/cast_motion`、服务器单例 attach、`tileset.mutate`、`mesh_library.mutate`、`workspace.read mode=tree`、`workspace.batch`、`runtime.stats` 的 XR/多人字段，工具面 100→103，能力位仍 12；`tests/g76_tools.py` 167/0，G64 43/0、G65 75/0（见 85）。G80 收尾网络/XR/真实导出：`runtime.multiplayer` 的 state/host/join/close/rpc、`runtime.xr` 的 state/initialize/uninitialize/set_world_scale、`export.run` 真实 Windows 导出（no-agent 模板，导出游戏不含 agent），并把 3D/2D 导航改为有界等待 NavRegion 异步 iteration；工具面 103→105，T1 38 / T2 45 / T3 22；G80 network 21/0、export 11/0、G76 167/0，官方外部基准 p50 tools **1.44 ms**（IO 快路径，多次 1.44–1.89 ms，约 4–5×）/ snapshot 6.97 ms / workspace 6.98 ms，流水线 20 条 tools/list 约 3.0k req/s，`G7_BENCH=PASS`（见 86）。G81 收尾外部桥与导出：`agent/snapshot` IO 线程结果缓存（snapshot p50 6.97→2.02 ms）、`tools/batch`（≤32 条，20 条/批时每调用 p50 0.72 ms、约 1.38k calls/s）、`template_debug` 拆净 editor-only 引用并导出带 agent 的 Windows 游戏，游戏进程也可启动本机外部桥；G81 export-agent 14/0、G80 export 11/0、G7 PASS（见 87）。G82 把单条 `workspace.read` 的纯文件读移到 IO 线程，加 1 ms reader 可读唤醒与 `CryptoCore::sha256` 直调，p50 7.02 ms→0.85 ms（多次 788–1,045 µs，p95 2.25 ms）；`agent/snapshot` 增加 opt-in `dedupe=true`，响应 139,467→70,041 bytes、p50 1.28 ms，默认形状不变；G82 fast-read 22/0、G7 PASS、G1 83、G2 103、G3 187、C6 3/3、G64 43、G65 75、G76 167、G80 network 21、G80 export 11、G81 export-agent 14（见 88）。G83 给工具参数补 `enum`/`description`（四端同源：生成器、`tools/list`、`agent/snapshot`、引擎内 LLM），非法 enum 回结构化 `invalid_params`；`agent/snapshot` 默认 compact（142,008→71,310 bytes，`legacy=true` 兼容旧形状），`serverInfo.version=2.1.0`；G83 schema 20/0、G82 22/0、G7 PASS、G64 46/0。G84 验证 grouped 状态机内部过渡已可编辑（只补回归）、给 `scene.batch` 增加 `atomic=true` 两阶段提交与失败字节回滚（G64 53/0，ACL 拒绝第二场景写目录后第一场景 SHA-256 恢复）、给 `editor.view drag` 增加 `deterministic=true` 平移 gizmo 命中与变换（G55 22/0，含 `drag_distance` 推导）。G85 复核引擎覆盖：真机 ClassDB 探针 945 个可实例化类，按“语义工具 + 通用导轨 + 窄口”三层口径审计 14 个区域，补上 `runtime.scene`（SceneTree 状态、暂停/恢复、切场景、重载当前场景），工具面 105→106、T3 22→23；G4 37/0、G66 工具层 26/0、G64 53/0、G65 75/0、G76 167/0，仍保留游戏内结构增删、二进制资产、EditorSettings、Image/Mesh、进程级单例、游戏内脚本 6 类硬缺口（见 90）。G86 补四类硬缺口：`runtime.object` 增加 add/remove/reparent（白名单 Node、remove/reparent 确认门、根/当前场景根保护），`workspace.read` 增加 bytes（base64+SHA-256，8 MiB 上限），`workspace.batch` 增加 write（base64、临时文件 rename、16 MiB 上限），`engine.settings` 增加 scope=editor（EditorSettings，确认门+可选 save），`runtime.stats` 增加 OS/DisplayServer/Audio/Rendering 只读信息；工具面仍 106、T3 23；G66 直接 72/0、工具层 36/0，G82 36/0，G36 27/0，G64 53/0、G65 75/0、G76 167/0、G80 21/0（见 91）。G87 补 Image/Texture 与 ArrayMesh 语义工具：`image.mutate` 的 create/load/get/set_pixels/fill/fill_rect/resize/flip/convert/mipmaps/texture/save（像素编辑上限 4096、贴图 4096、原始数据 4 MiB，保存 PNG/JPG/WebP 走确认门）与 `mesh.mutate` 的 create/load/get/add_surface/clear/trimesh_shape/save（surface/数组格式、顶点/索引上限、保存与清空确认门），工具面 106→108、T3 23、能力位仍 12；`tests/g87_image_mesh.py` 34/0，G64 53/0、G65 75/0、G76 167/0、G80 21/0（见 92）。G163 新增工作模式：`game`（游戏研发团队）、`engine`（引擎研发团队）、`project`（跟随项目策略），运行时切换预设并重置会话默认负责人，父/子代理 system prompt 与团队任务都带模式取向，Workbench 中文下拉与徽标；G163 61/0（1 次 mock）、G161 106/G162 33/G159 91/G157 53 PASS（见 171）。G164 把团队做成可跨编辑器重启的持久团队：每个会话在 `ChatStore` 里保存最近 80 条团队任务（角色、任务、状态、步数、工具数、结果、错误、耗时），工作模式写入项目级 `project_preferences`，重启自动恢复模式并把上次未完成的任务标成“已中断”；团队页显示“历史 N 项（跨重启保留）”和“上次：角色 · 状态 · 结果”，父代理 `llm_context.ambient.team_history` 能读回最近 6 条任务；G164 三阶段 51/0（模式恢复、历史恢复、运行中任务重启后中断），G163 61/G161 106/G162 33/G159 91/G157 53 PASS（见 172）。G165 把团队接到长活队列：`agent.team action=enqueue` 先落盘 1..16 项，单会话 4 个运行槽满后排队、成员空闲自动领取，队列容量 32、历史 80；每会话 `team.auto_resume` 默认开启，重启把 `running/starting/waiting_approval` 且未续跑过的任务改回 `queued` 并最多自动续跑一次，关闭时仍标 `interrupted`；Workbench 增加“自动续跑”开关、蓝色“排队中”卡片、待办队列列表与“排队/历史/任务”计数，父代理 ambient 读回最近 6 条待办；G165 两阶段 54/0（4 运行 + 2 排队、重启 2 项续跑后 6 项完成），G164 52/G163 61/G161 106/G162 33/G159 91/G157 53 PASS，工具面仍 123 / 能力位 12 / 162 Python 文件（见 173）。G166 只改 Workbench 视图层：隐藏 `TabContainer` 原生标签栏，改成 8 列单行中文工作区导航；聊天会话条横置，`ChatBodyScroll` 承载正文、卡片、状态与审批，`ChatComposer` 固定在底部；团队页 Hero 压成标题+状态，双列角色卡只给负责人和有实时状态的成员显示第三行任务，`TeamScroll` 承载角色卡、成员列表与日志；`AgentsRoster` 文本保留并转为 tooltip；品牌头新增 `WorkbenchFloat`“大窗”，把同一 Dock 转入独立大窗，宽窗下角色卡自动 3/4 列。G166 headless 30/0、真窗口 35/0（含输入框完整可见、正文可滚、团队日志滚到底可达，以及大窗尺寸与宽窗 4 列卡片），G157 53/G159 91/G161 106/G163 61/G164 52/G165 54/G6/G149/G155 45/G162 PASS，工具面仍 123 / 能力位 12 / 163 Python 文件（见 174）。G171 把模型设置改成提供商目录：12 个内置提供商、密钥环境变量、服务端获取模型/添加模型、重试策略，并把 Anthropic Messages 请求转换与 SSE 解析接进真实请求链路；G171 78/0（含 Anthropic mock 真机回路），G126/G128/G131/G166/G168 PASS。G172 修模型地址语义：设置只保存基础地址，`llm_endpoint_base/chat_endpoint/models_endpoint` 推导 `/chat/completions`、`/messages`、`/models`，旧配置 `http://127.0.0.1:3425/v1` 不再 POST 到裸 `/v1`；模型设置收成单页（提供商+协议同排、地址解析提示、测试对话、模型目录、折叠高级项），G171 夹具 87/0，真实 Magpie `workbuddy/deepseek-v4.1-flash` 返回 `pong`，G126/G128/G131/G166/G168 PASS（见 178）。G173 把模型接入与选择分层：设置页只留提供商/地址/密钥/默认模型摘要与“管理模型”，模型目录移入 560×480 的 `LLMModelsDialog`；聊天输入框上方新增搜索选择器，`ChatStore` 每会话保存模型，`llm_set_chat_model` 只重配目标会话并让新会话继承最近选择；修嵌入子窗口 `wrap_controls` 导致的 1525/947 px 虚高；G173 39/0 + 2 capture，G171 87/0，见 `docs/179`。G174 把聊天区对齐主流对话：用户右对齐蓝色气泡、助手 AI 头像 + Markdown 正文（粗体/行内代码/代码块/标题/列表）、工具卡单行折叠且成功不再重复摘要，消息少时贴近输入框并自动滚底；助手正文 32 px 缩进、隐藏消息卡状态/详情、工具卡改中性底色只留状态条，`ChatBodyScroll`/`ChatCardsScroll` 扩展、sidecar 默认 43 px；G75/G6/G126 PASS，G166 30/0，G168 headful PASS，见 `docs/180`。工具契约由 `specs/` 单一来源生成**。v1/v2 能力面对比见 [14-v1-v2-compare.md](14-v1-v2-compare.md)，G11 性能证据见 [16-g11-native-bench.md](16-g11-native-bench.md)，G12 性能证据见 [17-g12-performance.md](17-g12-performance.md)，G13 稳健性证据见 [18-g13-external-robustness.md](18-g13-external-robustness.md)，G14 动画证据见 [19-g14-animation.md](19-g14-animation.md)，G15 tilemap/gridmap 证据见 [20-g15-tilemap.md](20-g15-tilemap.md)，G16 音频证据见 [21-g16-audio.md](21-g16-audio.md)，G17 材质证据见 [22-g17-material.md](22-g17-material.md)，G18 日志证据见 [23-g18-logs.md](23-g18-logs.md)，G19 脚本与日志文件证据见 [24-g19-script-logfile.md](24-g19-script-logfile.md)，G20 engine 证据见 [25-g20-engine.md](25-g20-engine.md)，G21 编辑器 UI 证据见 [26-g21-editor-ui.md](26-g21-editor-ui.md)，G22 动画播放证据见 [27-g22-animation-playback.md](27-g22-animation-playback.md)，G23 持久引擎对象证据见 [28-g23-engine-object.md](28-g23-engine-object.md)、[29-g24-audio-effects.md](29-g24-audio-effects.md)、[30-g25-animation-tree.md](30-g25-animation-tree.md)、[31-g26-animation-tree-graph.md](31-g26-animation-tree-graph.md)、[32-g27-animation-audio-keys.md](32-g27-animation-audio-keys.md)、[33-g28-audio-playback.md](33-g28-audio-playback.md)、[34-g29-audio-effect-order.md](34-g29-audio-effect-order.md)、[35-g30-g31-animation-tilemap.md](35-g30-g31-animation-tilemap.md)、[36-g32-log-clear.md](36-g32-log-clear.md)、[37-g33-gridmap-random-fill.md](37-g33-gridmap-random-fill.md)、[38-g34-engine-quit.md](38-g34-engine-quit.md)、[39-g35-tilemap-layers.md](39-g35-tilemap-layers.md)。
> 目标不是把 P14 改得更复杂，而是用干净架构做一版真正能开发游戏的
> 原生 agent。旧仓库保留为 v1 参考，不在旧工具面上继续堆补丁。G1 证据见 [05-g1-acceptance.md](05-g1-acceptance.md)，
> G2 切片证据见 [06-g2-patch-acceptance.md](06-g2-patch-acceptance.md)，G3 场景与资源切片见 [07-g3-scene.md](07-g3-scene.md)，G8 见 [12-g8-editor-task.md](12-g8-editor-task.md)。

## 1. 结论

- **核心语言选 C++**：引擎模块、原生 UI、工具执行、场景/资源操作、LLM 本地循环。
- **外部入口是引擎内的本机适配器**：本地 NDJSON JSON-RPC 只用于外部脚本调用同一套原生工具；不引入 Rust 控制面，不做 MCP transport，不进入热路径。
- **Python 只做工程工具**：生成器、检查器、打包、真机测试驱动。
- **GDScript 只做用户项目脚本**：不写工具热路径。
- **内部调用不走 JSON**：`ToolCall` / `ToolResult` 直接传 `Variant`；JSON-RPC 只做外部适配。
- **“操控一切”按能力面定义**：场景、资源、编辑器、运行时、项目文件、Git 检查点；
  不做任意 shell、任意进程、任意内存写入、反作弊绕过。

## 2. 产品目标

在 Godot 编辑器里，agent 能完成一条真实开发闭环：

```text
理解项目 → 计划 → 改代码 → 诊断 → 运行游戏 → 看日志/截图 → 修复 → 再运行
```

必须能：

- 生成场景、节点、脚本、资源、材质、动画、TileMap/GridMap 数据；
- 修改现有代码，带 Diff 预览、冲突检测、接受/拒绝；
- 运行游戏、注入输入、控制时间、截图、读日志；
- 改场景/资源后 `Undo/Redo` 有效；
- 每次危险修改前有 Git 检查点，失败可恢复；
- 在编辑器内看到 agent 在做什么，而不是只看一个端口。

## 3. “操控一切”的准确边界

“一切”不能是无限权限。v2 把它定义成 **六个可控面 + 一条游戏命令桥**：

| 控制面 | 能做什么 | 约束 |
|---|---|---|
| 场景 | 查询/创建/删除/重挂/属性/信号/组/实例化/保存 | 全部走 `UndoRedo`；路径沙箱 |
| 资源 | 创建/加载/读属性/写属性/保存/重导入 | 句柄租约；不覆盖未确认文件 |
| 编辑器 | 打开脚本、定位行、选中、撤销/重做、主屏幕/面板 | 只在编辑器进程；`editor.*` 能力位 |
| 运行时 | 起停游戏、时间缩放/冻结、输入注入、截图、日志 | 只在游戏进程或明确危险档 |
| 工作区 | 读/搜/统一 Diff/多文件 patch/诊断/Git 检查点 | `fs.write` + 确认门 + 冲突检测 |
| 游戏命令 | 调用游戏自己注册的命令 | 游戏显式注册；不反射任意方法 |

**游戏命令桥**是“在游戏里操控一切”的正解：游戏作者注册 `agent_commands`（名称、参数 schema、
处理函数），agent 只能调用注册过的命令；没有注册的东西不可见。这样既能控制游戏逻辑，
又不会把“任意方法调用/任意内存写”下放给模型。

明确不做：

- 任意 shell / 任意进程启动；
- 读写凭据、token、系统目录；
- 绕过反作弊、修改在线游戏对手状态；
- 用 `engine.classdb.call` 这种 full 档逃生口替代日常工具；
- 运行中的编辑器热替换自己的 C++ 二进制。

## 4. 语言选型

| 层 | 语言 | 为什么 |
|---|---|---|
| 引擎模块 / UI / 工具 / LLM 本地循环 | **C++（跟随 Godot 4.8 标准，当前 C++17）** | 唯一能直接碰 `EditorInterface`、`UndoRedo`、`SceneTree`、`EditorFileSystem` 的语言；无 GDExtension 编组；性能和生命周期可控 |
| 外部入口 / 打包 | **C++ 本机适配器 + Python** | 外部入口只监听回环、复用原生工具；不引入 Rust 控制面，失败不影响编辑器 |
| 生成器 / 检查 / 打包 / 真机测试 | **Python** | 仓库已有工具链；标准库即可；跨平台；不进入运行时 |
| 用户项目脚本 | **GDScript**（后续 C#/shader） | Godot 原生工作流；只作为被编辑/被运行的对象，不作为 agent 热路径 |
| 协议 | **JSON-RPC 2.0** | 外部兼容；内部不用 |

一句话：**C++ 做引擎内的“手”和“脑”，Python 做工程“尺子”，GDScript 做用户“作品”。**

## 5. 目标架构

```text
Godot Editor（C++ 模块，原生）
├── core/          会话、能力位、预算、事件、任务状态
├── execute/       ToolRegistry、ToolCall/ToolResult、Undo 接缝
├── workspace/     文件索引、CodeService、Diff、诊断、Git 检查点
├── scene/         场景查询/批量修改、句柄、UndoRedo
├── runtime/       起停游戏、输入、时间、截图、日志、游戏命令桥
├── editor/        打开脚本/场景、选择、撤销/重做
├── task/          任务计划、步骤状态、工具结果回填
├── llm/           Provider 适配、SSE、上下文、工具调用解析
├── ui/            原生 Workbench：聊天/轨迹/Diff/Problems
└── external/      可选本机 NDJSON JSON-RPC 适配器（非 MCP transport）
```

线程：

- 主线程：所有场景/资源/编辑器状态；
- IO 线程：socket、SSE、协议解析（G12 已落地到外部桥；主线程只分发工具与序列化响应）；
- Worker：只读文件索引、纯数据 diff、token 估算；
- 跨线程只投递完整事件，不投递裸 `Object*`。

## 6. 工具面：当前 111 个高层工具（G0 先做 5 个）

v1 的 114 个低层工具不再照搬。v2 用“少工具 + 批量操作 + 明确返回”减少 LLM 往返：

| 域 | 工具 | 关键返回 |
|---|---|---|
| workspace | `workspace.read` / `search` / `apply_patch` / `diagnostics` | 文件、匹配、Diff 结果、结构化错误 |
| scene | `scene.query` / `mutate` / `open` / `save` | 节点快照、操作结果、undo_seq |
| resource | `resource.query` / `mutate` / `save` / `release` / `import` / `import_status` | 资源属性、句柄、导入任务 |
| runtime | `runtime.run` / `stop` / `input` / `capture` / `command` | 运行状态、日志、截图、命令结果 |
| editor | `editor.open` / `selection` / `undo` | 打开位置、选中、撤销结果 |
| git | `git.checkpoint` / `diff` / `restore` | 检查点 id、Diff、恢复结果 |
| task | `task.plan` / `status` / `verify` | 计划、步骤状态、失败原因、验收证据 |
| animation | `animation.query` / `animation.mutate` / `animation.playback` / `animation.tree_query` / `animation.tree` | 动画/轨道/关键帧、播放状态、AnimationTree 状态机/参数/playback、批量编辑结果、undo_seq |
| tilemap / gridmap | `tilemap.query` / `tilemap.mutate` / `gridmap.query` / `gridmap.mutate` | used cell、TileSet/MeshLibrary 摘要、批量 cell 变更、undo_seq |
| audio | `audio.query` / `audio.mutate` / `audio.layout` | 总线/效果器链、批量总线与效果器变更、布局文件保存/加载 |
| material | `material.query` / `material.mutate` | 材质属性与 ShaderMaterial uniform、create/apply 批量变更、保存结果 |
| image | `image.mutate` | Image 创建/加载/像素读写/笔画/形状/PNG 预览/撤销重做/填充/缩放/翻转/格式转换/mipmap/转 ImageTexture/PNG-JPG-WebP 保存 |
| mesh | `mesh.mutate` | ArrayMesh 创建/加载/surface 查询/加面/清空/Trimesh 形状/`.res`-`.tres` 保存 |
| logs | `logs.query` / `logs.clear` | 编辑器进程日志尾部、level 过滤、序号游标与丢弃计数；清空内存尾部但不回退序号 |

设计规则：

- 读工具和写工具分开；写工具必须 `dry_run` + `confirm`（不可撤销时）；
- `scene.mutate` 接受操作数组，一次完成多节点修改；
- `workspace.apply_patch` 接受统一 Diff，一次改多文件；
- `runtime.run` 一次返回启动、日志尾部、错误、截图引用，不让模型轮询；
- 所有返回带 `truncated` / `next_cursor`，不静默截断。

## 7. Agent 循环

```text
任务
 → 收集上下文（项目索引、场景、脚本、日志）
 → 计划（步骤 + 风险 + 验收）
 → 执行工具（可批量）
 → 检查（diagnostics / 运行 / 截图）
 → 失败修复（同一错误第二次换策略）
 → Git 检查点 / 回滚
 → 交付
```

上下文管理：

- `WorkspaceIndex` 提供文件、符号、场景、资源的结构化摘要；
- 工具结果只回必要字段，长文本分页；
- 工具轨迹保留最近 N 条，失败原因单独存；
- 任务状态由引擎进程内的 `TaskStore` 保存，不靠模型记忆；当前不跨编辑器重启持久化。

## 8. 性能预算

| 指标 | 目标 |
|---|---|
| 工具分发 | p50 ≤30 µs，p99 ≤150 µs |
| 全链路 RTT | p99 ≤20 ms（本机 runtime 端点，单帧轮询） |
| 流式输出时主线程 | ≤1 ms/帧 |
| 空闲帧额外开销 | p50 ≤20 µs，max ≤100 µs |
| 1 MB 文件 patch | ≤30 ms |
| 模块内存 | ≤16 MB |
| 场景查询 1000 节点 | p50 ≤5 ms，p99 ≤8 ms（热缓存；冷加载单列） |

G12 复测（100 节点 × 30 轮，紧凑 create）：客户端 create p50 10.85 ms / p99 12.73 ms，undo p99 11.59 ms，redo p99 8.78 ms，读分发 p99 8.06 ms；全链路 p99 已进入 20 ms 预算，但 p50 只与 v1 追平（1.07×），不能表述为“全面最快”。见 [17-g12-performance.md](17-g12-performance.md)。

实现手段：C++ 直调、预编译 schema、`StringName` 参数查找、批量工具、IO 线程 SSE、
UI 合并刷新、文件索引缓存、场景快照增量更新。

## 9. 分阶段

| 阶段 | 目标 | 验收 |
|---|---|---|
| G0 走通 | 空项目 + 原生 Dock + 5 个工具 + 一个真实任务 | 生成 Player 场景/脚本、运行、截图 |
| G1 内核 | 会话、能力位、Tool ABI、确认门、取消/超时、审计 | L1 5 组 / 108 断言 + L2 假服务端 32 + L3 真机 79 通过；C6 游戏进程三档 × 20 断言通过（见 05 §5.1） |
| G2 代码闭环 | Workspace + CodeService + Diff + 诊断 + Git 检查点 | **工作区切片完成**：patch update/delete、`base_hashes`、批量原子性、幂等重放、W6 回滚 + `workspace.search`（text/regex/symbol、过滤、上下文、游标分页）+ `workspace.diagnostics`（parser + analyzer、10 项真机）+ CodeService `workspace.symbols`（AST 符号索引、过滤/分页/缓存，18 项）+ `git.checkpoint/restore`（17 项真机、W9），合计 103 项真机连续 3 次通过；`specs/` 生成器（G2 时 10 工具 / 12 能力位；G64 后 62 工具，G66 后 63 工具，G67 后 64 工具，G68 后 67 工具） |
| G3 场景/资源 | 批量查询/修改、Undo/Redo、资源生命周期 | **G3a + G3b 核心完成**：`scene.mutate`、`scene.open/save`、节点句柄租约、按 `UndoRedo` 历史隔离的 `scene_version/base_version` 乐观并发、信号连接与参数签名校验、节点组与场景实例化 187 项真机；批量 delete 动态确认门已覆盖；`resource.query/mutate/save/release` 的资源句柄租约、强引用、创建/改属性、保存、挂载与重开，以及 `resource.import/import_status` 的异步队列、8 路径批量导入确认门、失败恢复与 S8，共 102 项真机；独立 `stale_handle` 已覆盖节点与资源 |
| G4 游戏控制 | 起停、输入、时间、截图、日志、游戏命令桥 | **完成**：`runtime.input/time/step/command` 四个 T3 工具 + 游戏 `AgentHost.register_command` 命令桥；游戏端点 22 项、编辑器全链路 15 项真机通过，C6 危险档 19 工具 3/3（见 08） |
| G5 Agent 循环 | LLM 流式、工具调用、上下文、失败修复 | **完成（mock 验收）**：非阻塞 HTTPS/SSE、工具循环、24 条上下文裁剪、瞬时失败单次重试；10 任务 × 5 断言 + 重试用例 52 项 PASS（见 09）。真实外部模型需注入 endpoint/key，协议路径相同 |
| G6 Workbench | 聊天/轨迹/Diff/Problems/文件跳转 | **完成**：原生四 Tab；Chat 由真实输入框驱动 G5 流式、流式期间帧继续跑；Problems 扫 128 个 `.gd` 并回读当前脚本确认跳转；Diff 预览不写盘、拒绝不改文件、接受才走确认写盘；26 项真机 PASS（见 10）。G9 增加只读 Tasks，当前五 Tab |
| G7 外部与发布 | 本机 NDJSON、打包、CI、基准 | **完成（本地 NDJSON，不是 MCP transport）**：`--agent-external-port/token` 起本机桥，`initialize/tools/list/tools/call/agent/snapshot` + 确认重试；真机与包内二进制均 PASS；`package.py` 11 项检查全 PASS、`b1_external` p95 8.3 ms、CI 跑无引擎门（见 11） |
| G8 编辑器/任务 | 打开脚本/场景、选择、撤销/重做、任务计划与步骤状态 | **完成**：`editor.open/selection/undo` + `task.plan/status`；任务状态机 `planning → executing → verifying / repairing → failed`，工具结果自动回填；真机 50 项 0 失败；同构建 G1/G2/G3/G4/G5/G6/G7/C6 回归通过（见 12） |
| G9 任务闭环 | Tasks 面板、任务步骤参数级匹配 | **完成**：Workbench 五 Tab（新增只读 Tasks）；`task.plan` 步骤支持 `match` 顶层参数子集，回填按工具名 + 参数匹配，实际参数摘要写入 `args_digest`；真机 43 项 0 失败；G1–G8/C6 回归通过（见 13） |
| G11 基线与闭环 | v1/v2 同机性能、50 节点真实任务、性能闸门 | **完成**：同机 100 节点 × 30 轮，引擎自报 create 3 vs 4 ms、undo 1 vs 2 ms，客户端 create/redo 约 2×、undo 0.45×；v2 读分发 p99 57 ms 超过 20 ms 预算。50 节点计划→材质→保存→undo/redo→证据验收 44 项 PASS；修掉外部参数数字未归一化。结论：G12 先修批量路径与尾部，不扩域（见 16） |
| G12 性能收口 | 真实 IO 线程、紧凑批量、可测尾部 | **完成**：外部桥 IO 线程负责 socket/解析/写回，主线程每帧约 4 ms 分发；`scene.mutate` 支持 `count/name_prefix`（1..256）并保持单 action Undo；`external/stats` 记录解析/排队/分发/序列化/写回。100 节点 × 30 轮 create p50 10.85 ms / p99 12.73 ms，读分发 p99 8.06 ms，全部进入 20 ms 预算；p50 与 v1 同量级（1.07×），不宣称全面最快（见 17） |
| G13 外部桥稳健性 | 非阻塞写回、慢客户端、第二连接边界 | **完成**：`put_partial_data` + 每连接待发字节队列，慢读不再阻塞 IO 线程；8 MiB 待发上限；第二客户端显式 `-32000 busy`，第一个客户端不被清队列；修正 `get_partial_data` 短读追加；4 MiB 入站、1024 请求队列上限；真机 14 项（见 18） |
| G14 动画域 | 高层动画读取、批量关键帧编辑、单 action 撤销 | **完成**：`animation.query` 读动画/轨道/关键帧；`animation.mutate` 支持 create/set/track/key/delete 与 dry-run，单 `UndoRedo` action；默认库与新库、rotation/method/bezier 轨道、保存重开；真机 66 项 0 失败（见 19）。未做播放动作、audio 轨道 key 与播放中编辑保持 |
| G15 TileMap/GridMap 域 | 高层 cell 读取、批量铺/擦、单 action 撤销 | **完成**：`tilemap.query/mutate` 覆盖 TileMapLayer 与 legacy TileMap 的 used cells、source/atlas/alternative、TileSet 摘要与 `cell.set/erase`、`cells.fill`、`layer.clear`；`gridmap.query/mutate` 覆盖 GridMap 的 item/orientation、MeshLibrary 摘要与 `cell.set/erase`、`cells.fill`、`cells.clear`；支持 `dry_run`、`base_version`、引用存在性校验、保存重开；真机 113 项 0 失败（见 20）。未做自动图块/地形、随机填充、TileMap 多层的批量跨层操作 |
| G16 音频域 | 高层总线/效果器批量读写、布局文件保存/加载 | **完成**：`audio.query` 读总线与效果器链；`audio.mutate` 批量 create/set/delete 总线、add/remove/set 效果器，影子模型整批校验、dry-run、失败快照回滚；`audio.layout` 保存/加载 `AudioBusLayout`，可选写项目默认布局，确认门 + editor-only；真机 106 项 0 失败（见 21）。未做效果器参数、总线 send 路由、播放控制 |
| G17 材质域 | 高层材质属性与 ShaderMaterial 参数读写、保存 | **完成**：`material.query` 按 path/handle 读属性与 shader uniform；`material.mutate` 的 create/apply 支持批量 set/texture/shader、点号深层路径、shader 短参数名、影子材质整批校验、journal 回滚与保存确认门；路径加载复用 `ResourceStore` 已租约实例，create overwrite 替换同路径句柄；真机 112 项 0 失败（见 22）。未做材质导入、贴图导入设置、预览渲染与 `resource.material.*` 单步工具 |
| G18 日志域 | 编辑器进程日志尾部、级别过滤、增量游标 | **完成**：`logs.query` 读进程内 2000 行环形缓冲，按 `info/warning/error` 过滤，按 `since_seq` 增量取尾部；ANSI CSI 与控制字符在入环前清洗，保证外部 NDJSON 合法；编辑器日志为 `editor.read` / T1 / editor-only，游戏进程日志仍由 `runtime.run` 取；真机 31 项 0 失败（见 23）。未做日志文件读取、清空、结构化 backtrace 与多进程聚合 |
| G19 脚本/日志文件 | 进程内脚本执行、固定日志文件尾部 | **完成**：`script.run` 实例化 `res://` GDScript 并调用一个方法、收集本次日志；`logs.file` 读固定 `user://logs/godot.log` 末尾 8 MiB，可按子串过滤；均 editor-only，T3/T1；真机 38 项 0 失败（见 24） |
| G20 engine 反射 | ClassDB 描述、一次性实例调用 | **完成**：`engine.classdb` 列/描述类、方法、属性、信号、整数常量；`engine.call` 一次性实例化、可选设属性、调用一个方法、JSON 安全返回值，拒绝 `free/queue_free`；T1/T3；不引入持久对象句柄；真机 50 项 0 失败（见 25） |
| G21 编辑器 UI | UI 树查询、控件编辑、按钮/菜单/对话框 | **完成**：`editor.ui_query`（T1）查 UI 树/菜单/对话框；`editor.ui_edit`（T2）set_text/select/focus；`editor.ui_act`（T3）press/menu/dialog；绝对路径、重名冲突不猜、不进 `UndoRedo`、`FileDialog` accept 拒绝；真机 56 项 0 失败（见 26） |
| G22 动画播放 | 播放、定位、停止、队列 | **完成**：`animation.playback` 高层入口，支持 play/seek/stop/queue、`position_ms`、`keep_state`、`clear`、dry-run；不写撤销栈、不改 `scene_version`；G25 已补 AnimationTree 查询/控制，G26 已补根状态机图编辑，G27 已补 audio 轨道 key；嵌套状态机仍缺；真机 33 项 0 失败（见 27） |
| G23 持久引擎对象 | 游离对象创建、属性、方法、释放、列表 | **完成**：`engine.object` 一个入口覆盖 create/get/set/call/release/list；会话级句柄 256 上限、普通 `Object` 由 store 销毁、`RefCounted` 强引用保活、释放后 `stale_handle`、`set` 整批校验、`dry_run`；拒绝进程级单例类与生命周期方法；真机 57 项 0 失败（见 28）。未覆盖 `engine.quit` 与进程设置 |
| G24 音频深度 | 效果器参数读写、总线 send 路由 | **完成**：不新增工具；`audio.query` 的 `include_parameters` 回读参数，`audio.mutate` 的 `bus.set send` 与 `effect.add/effect.set properties` 支持参数包；按 `PropertyInfo` 类型/range 校验，send 拦截自环/Master/反馈环，删除被 send 总线回 `conflict`；影子模型整批校验 + 布局快照回滚 + 写入回读；真机 79 项 0 失败（见 29）。未做播放控制、实时 DSP 实例、效果器链重排与 audio 轨道 key |
| G25 AnimationTree | 状态机查询、参数/active、playback 控制 | **完成**：新增 `animation.tree_query`（T1）与 `animation.tree`（T2）；读根状态机的 states/transitions/playback，`include_parameters` 读 primitive 参数；`set` 改 active/参数，`start/travel/next/stop` 控制 `AnimationNodeStateMachinePlayback`；短条件名唯一解析、参数类型/range 校验、写入回读与回滚；控制要求 active，`dry_run` 不改状态，不写 `UndoRedo`/不改 `scene_version`；真机 55 项 0 失败（见 30）。G26 已补根状态机图编辑，G27 已补 audio 轨道 key；嵌套/组状态机与播放中编辑保持仍缺 |
| G26 AnimationTree 图编辑 | 根状态机 state/transition 增删改、单 action 撤销 | **完成**：新增 `animation.tree_graph`（T2）；`state.add/remove/set` 与 `transition.add/remove/set`；`state.add` 校验动画名存在，`transition.add` 校验端点；`xfade_ms` 整数写入、查询返回 `xfade_time` 秒；副本校验 + `set_tree_root` 单 action 撤销，`dry_run` 不碰真实树，保存重开保持；真机 65 项 0 失败（见 31）。未做嵌套状态机、transition 换端点与播放中编辑保持 |
| G27 animation audio key | audio 轨道创建、音频关键帧、`use_blend`、保存重开 | **完成**：不新增工具；`animation.mutate` 的 `track.add type=audio` 允许空 path，`track.add/update` 支持 `use_blend`；`key.insert/update` 接受 `{stream,start_offset,end_offset}`，stream 走 `ResourceLoader` 且必须是 `AudioStream`；`animation.query` 返回 `use_blend` 与结构化 audio key；缺失/非 AudioStream/负 offset/反向 offset 均 `invalid_params`；真机 36 项 0 失败（见 32）。播放控制由 G28 覆盖；audio 导入设置与播放中编辑保持仍缺 |
| G28 音频播放 | 播放器快照、play/seek/stop、dry-run | **完成**：新增 `audio.playback`（T2/editor-only），`audio.query include_players` 返回三种播放器快照；播放不写 `UndoRedo`、不改 `scene_version`；真机 51 项 0 失败（见 33）。headless Dummy 驱动下位置不推进，已记录边界；实时 DSP、逐 send 增益仍缺 |
| G29 效果器链重排 | `effect.move`、enabled 保留、批量原子性 | **完成**：`audio.mutate` 增加 `effect.move`，`to` 是最终下标，`AudioServer` remove + add 后还原 `enabled`；不新增工具；真机 27 项 0 失败（见 34）；实时 DSP、逐 send 增益仍缺 |
| G30 过渡端点 | `transition.set from/to`、保留字段与索引 | **完成**：`animation.tree_graph` 的 `transition.set` 支持换端点，`from/to` 必须成对、端点存在、重复拒绝；保留 transition 字段和原索引；仍单 action undo/redo；真机 26 项 0 失败（见 35）；嵌套/组状态机仍缺 |
| G31 随机填充 | `cells.random_fill`、tile 池、seed、概率 | **完成**：`tilemap.mutate` 增加确定性随机填充，支持 `probability`、`seed`、`alternative_tile` 与 `source_id=-1` 随机擦除；真机 35 项 0 失败（见 35）；自动图块/地形、多层跨层批量仍缺 |
| G32 日志清空 | `logs.clear`、dry-run、序号不回退 | **完成**：新增 `logs.clear`（T2/editor-only），清空进程内环形日志但保留 `next_seq`，旧游标不会重读；dry-run 返回 `would_clear` 且不改 live 缓冲；真机 21 项 0 失败（见 36）；实时订阅、多进程聚合仍缺 |
| G33 GridMap 随机填充 | `gridmap.mutate cells.random_fill`、seed、item 池、随机擦除 | **完成**：`min`/`max` 闭区间、体积 <=4096、`items` 1..64、`orientation` 0..23、`probability` 与 `seed`；`item=-1` 随机擦除；真机 29 项 0 失败（见 37）；自动图块/地形与跨 GridMap 批量仍缺 |
| G34 进程退出 | `engine.quit`、确认门、dry-run、退出码 | **完成**：`runtime.control` / T3、编辑器与游戏进程、`exit_code` 0..255；未确认拒绝、dry-run 不退出、确认后真实退出；真机 16 项 0 失败（见 38）；进程启动设置仍缺 |
| G35 TileMap 多层批量 | 每 operation `layer`、单 action undo/redo | **完成**：legacy TileMap 0/1/2 三层一次调用混排，越界层整批拒绝，dry-run 不碰 live；真机 28 项 0 失败（见 39）；跨节点批量已由 G41 补上 |
| G36 项目设置 | `engine.settings` get/list/set、value_type、save | **完成**：`editor.control` / T3 / editor-only / dry-run / 确认门；`list` 只回 EDITOR/STORAGE 可见键，`set` 写 `ProjectSettings` 并可选 `save()`；真机 27 项 0 失败（见 40）；进程启动设置仍不可在进程内修改 |
| G37 任务持久化 | `user://agent_tasks.json`、跨会话按 id 恢复 | **完成**：`task.plan/record_tool_result/verify/release_session` 落盘，`task.status` 显式 id 可读旧会话任务，`release_session` 保留任务；真机 10 项 0 失败（见 41）；任务清理策略由 G45 补上 |
| G38 编辑器视图 | 主屏幕、工具模式、吸附、相机、focus | **完成**：新增 `editor.view`（T2/editor-only/dry-run）；2D 工具用 `set_current_tool`，3D 工具触发快捷键按钮，相机写后 `update_camera(0)`；真机 28 项 0 失败（见 42）；2D zoom setter 与 3D lock/group/list_select 无公开 API |
| G39 嵌套 AnimationTree | `machine_path`/`kind`、非 primitive 参数 | **完成**：根状态机复制后按路径编辑嵌套状态机/混合树，一个 undo；参数支持 Vector2/3、Color、NodePath、Array、Dictionary；真机嵌套 17/0、参数 9/0（见 43）；BlendTree 内部节点与 Object 参数仍缺 |
| G40 导入设置 | `.import` 参数 get/set、类型校验、可选 reimport | **完成**：新增 `resource.import_settings`（T2/editor-only/dry-run）；读 `.import` 的 importer/params，按 `get_import_options()` 校验选项名与类型，合并后走 `reimport_file_with_custom_parameters()`；`reimport=false` 只写 `.import`；真机 24 项 0 失败（见 44）；材质预览与贴图内容编辑仍缺 |
| G41 跨节点 TileMap/GridMap 批量 | `nodes` 1–16、同组 operations、单 action undo | **完成**：`tilemap.mutate/gridmap.mutate` 的 `node` 可选并新增 `nodes`，全部目标先校验，任一失败不写入；一次调用对每个目标应用同一组 operations，一个 `UndoRedo` action 撤销全部；真机 36 项 0 失败（见 45）；逐节点不同参数已由 G44 补上；跨场景批量仍缺 |
| G42 TileMap 地形自动铺设 | `cells.terrain_connect/path`、副本模拟、单 action undo | **完成**：`tilemap.mutate` 新增地形 connect/path，先快照 used cells，在节点副本上调用引擎自动选块，再对 diff 走 `set_cell/erase_cell` 单 action；支持 TileMapLayer、legacy 多层与 `nodes` 多目标；真机 34 项 0 失败（见 46）；不修改 TileSet 地形定义 |
| G44 逐节点 TileMap/GridMap 批量 | `targets` 每节点 operations、默认 layer、单 action undo | **完成**：`targets` 1–16 条，每条 `node` + 1–256 operations（tilemap 可选 layer），全部目标先解析校验，任一失败不写；不同 target 可用不同 tile/地形/清理范围，仍一个 `UndoRedo` action；真机 46 项 0 失败（见 48）；跨场景批量仍缺 |
| G43 外部事件订阅 | `agent/subscribe/unsubscribe`、`agent/event`/`agent/log`、1024 条事件环、增量游标 | **完成**：工具完成与场景版本变化进环，订阅响应可带最多 256 条 backlog，每帧最多推 100 event / 200 log；断线自动清订阅，退订后不再推送；G43 时工具面仍 58；真机 15 项 0 失败（见 47）；不做多进程日志聚合与事件持久化 |
| G45 任务清理 | `task.cleanup`、按条数/最后更新时间、保护当前计划 | **完成**：G45 时新增第 59 个工具（`task.write` / T1 / dry-run / 非 editor-only）；`max_tasks` 默认 50、`older_than_ms` 默认 0，所有会话的 `current_task` 永不删除；无删除不重写 `user://agent_tasks.json`；真机 30 项 0 失败（见 49）；归档由 G47 补、压缩/加密与跨进程目录锁由 G64 补 |
| G46 BlendTree 编辑 | `animation.tree_graph blend.*`、`tree_query state` | **完成**：同一工具内 add/remove/set/connect/disconnect/move；支持 animation/blend2/blend3/add2/add3/time_scale/time_seek/transition；`output` 可连接不可删；副本 + 单 action undo、dry-run；真机 47 项 0 失败（见 50）；不做节点内部 blend 参数与 BlendTree 作根 |
| G47 任务归档 | `task.cleanup archive_path`、删除前归档 | **完成**：`archive_path` 只允许 `user://agent/...json`；按 id 去重追加；归档成功后才删除并保存；归档失败 `io_error` 且不丢任务；dry-run 返回 `would_archive`；真机 34 项 0 失败（见 51）；恢复由 G53 补上；不做压缩或加密 |
| G48 编辑器视口截图 | `editor.view` 的 `screenshot` action | **完成**：3D 当前/固定视角 + 2D 当前视角，`save_to` PNG、`max_width`、dry-run、相机恢复校验；默认只回路径/尺寸，`include_image=true` 才回 PNG base64；headless 12 项 + 真窗口 22 项 0 失败（见 52）；不写场景 |
| G49 2D 视口点击选择 | `editor.view` 的 `click` action、`state` 画布几何 | **完成**：`x/y` 归一化 0..1，向 2D 视口注入左键 press/release，返回 `selected`/`selection_count`/`world_point`；未知 `space` 拒绝；headless 15 项 + 真窗口 15 项 0 失败（见 53）；不做拖拽/框选/gizmo |
| G50 3D 视口点击选择 | `editor.view click space=3d`、`viewport_index` | **完成**：向 `Node3DEditorViewport` 注入左键 press/release，按射线选中 `Node3D` 并回读路径；headless 11 项 + 真窗口 11 项 0 失败（见 54）；不做 gizmo 拖拽/框选/Shift 多选 |
| G51 2D/3D 视口框选 | `editor.view` 的 `select_box` action、`x2/y2` | **完成**：两个归一化角点注入 press/motion/release，2D 用 `DRAG_BOX_SELECTION`、3D 用 `region_select`，替换选择并回读路径；headless 16 项 + 真窗口 16 项 0 失败（见 55）；Shift 追加由 G60 补；不做 gizmo/拖拽 |
| G52 2D 视口拖拽 | `editor.view` 的 `drag` action | **完成**：归一化起点/终点注入 press→4 步 motion→release，2D 用 `DRAG_QUEUED`→`DRAG_MOVE` 移动选中节点，编辑器生成撤销 action；headless 13 项 + 真窗口 13 项 0 失败（见 56）；Shift 追加由 G60 补；不做 3D gizmo 拖拽 |
| G53 任务归档恢复 | `task.cleanup restore_path/restore_ids` | **完成**：恢复 G47 归档的 JSON 任务，整批校验、dry-run、选择性恢复、跳过已存在/重复/缺失、推进 id 计数器并重启持久；27 项 0 失败（见 57）；不做 v1 导入/压缩/加密/跨进程写保护 |
| G54 2D 视口缩放 | `editor.view` 的 `zoom` action、`steps` | **完成**：归一化锚点注入 `WHEEL_UP/WHEEL_DOWN`，复用 2D `ViewPanner` 缩放路径，`steps` 非零 -16..16，返回前后 zoom 与 `zoomed`，3D 明确拒绝；headless 12 项 + 真窗口 12 项 0 失败（见 58）；只做 2D，不写撤销栈/不改 `scene_version` |
| G55 3D 视口沿轴位移 | `editor.view` 的 `translate` action、`axis`、`translate_distance` | **完成**：单选 `Node3D`、按 `gizmo_scale` 复算箭头抓取点，投影后注入 press→4 motion→release，临时切 `move` 并恢复原工具模式；返回前后全局 origin 与 delta，dry-run 不改节点；headless 17 项 + 真窗口 17 项 0 失败（见 59）；不做多选（缩放/旋转/平面由 G56–G58 补齐） |
| G56 3D 视口沿轴缩放 | `editor.view` 的 `scale` action、`axis`、`scale_factor` | **完成**：单选 `Node3D`、按 `GIZMO_SCALE_OFFSET` 复算抓取球，轴位移按 `scale_factor - 1` 换算，注入 press→4 motion→release，临时切 `scale` 并恢复原工具模式；返回前后局部 scale 与 delta，dry-run 不改节点；headless 20 项 + 真窗口 20 项 0 失败（见 60）；不做多选/负倍率（旋转/平面由 G57/G58 补齐） |
| G57 3D 沿轴旋转 | `editor.view` 的 `rotate` action、`axis`、`rotation_degrees` | **完成**：单选 `Node3D`、取 gizmo 当前轴，按 `rotation_degrees` 直接旋转全局基并提交 `UndoRedo Rotate`；返回局部前后欧拉角与世界轴 `angle_delta`，dry-run 不改节点，撤销走 `agent_only=false`；headless 22 项 + 真窗口 22 项 0 失败（见 61）；不做平面旋转/任意轴/多选/拖拽手势 |
| G58 3D 平面位移与缩放 | `editor.view` 的 `translate`/`scale` action、`axis=xy/xz/yz` | **完成**：取 gizmo 平面两轴，位移沿对角线加 `translate_distance`，缩放乘局部两轴 scale；`UndoRedo Translate/Scale`，返回 `plane/direct` 与前后值，dry-run 不改节点，撤销走 `agent_only=false`；headless 24 项 + 真窗口 24 项 0 失败（见 62）；不做平面旋转/任意平面/多选 |
| G59 多选 3D 位移/缩放/旋转 | `editor.view` 的 `translate`/`scale`/`rotate`、多选 `Node3D` | **完成**：顶层选择全部处理，单轴单选仍走手柄注入，其余走直接变换；旋转多选绕 gizmo pivot，三种 action 各一个 `UndoRedo`；返回 `count/multi/nodes` 与逐节点前后值；headless 26 项 + 真窗口 26 项 0 失败（见 63）；Shift 追加由 G60 补；不做任意平面/负倍率 |
| G60 追加选择 | `editor.view` 的 `click`/`select_box`、`additive` | **完成**：click 记录顶层选择并在普通点击后补回，select_box 跳过清空并给注入事件带 Shift；返回 `additive/retained_count`，dry-run 不改选择；headless 36 项 + 真窗口 36 项 0 失败（见 64） |
| G61 选择锁/组与 2D 工具模式 | `editor.view` 的 `lock`/`unlock`/`group`/`ungroup`、2D `tool_mode` | **完成**：按当前 2D/3D 编辑器 dock 内的快捷键按钮触发原生选择命令，`state.selection` 回读 `locked/grouped`；2D 补 `edit_pivot/list_select`；无选择/已处于目标状态/dry-run 均有明确返回；headless 43 项 + 真窗口 43 项 0 失败（见 65）；3D `list_select` 由 G63 补上 |
| G62 全工程重导入 | `resource.import` 的 `all`/`limit` | **完成**：递归资源树并用 `ResourceFormatImporter` 只收集真正可导入的源文件，跳过 `.tscn/.log/.txt`；`limit` 1–20000；扫描中 `precondition_failed` 而不是空结果；dry-run 返回计数/前 20 条/截断，live 总是异步返回 `task_id`，≥8 文件走确认门，大任务状态只回前 20 条路径；headless 23 项 + 真窗口 23 项 0 失败（见 66）；不做导入选项批量矩阵 |
| G63 3D list_select | `editor.view` 的 `tool_mode` | **完成**：3D 下新增 `list_select`，按 `EditorIconManager` 的 `ListSelect` 图标在 `Node3DEditor` 子树找按钮并触发 `pressed`，由原生 `MENU_TOOL_LIST_SELECT` 设置模式；accessibility name/tooltip 仅作回退；`supported` 补 `list_select`，dry-run 不改模式；headless 16 项 + 真窗口 16 项 0 失败（见 67）；真正点击节点后的候选弹窗仍归 `editor.ui` |
| G64 十四项能力 | `animation.tree/tree_graph`、`audio.mutate/query`、`material.query`、`editor.view drag`、`scene.batch`、`logs.file`、`agent/subscribe`、`resource.import`、`task.cleanup`、`engine.relaunch/render` | **完成**：Object 参数/播放中编辑/状态机类型、DSP 与逐 send 增益、离屏材质预览、3D 拖拽手势、跨场景 TileMap/GridMap 批量、多文件日志、事件 JSONL 持久回放、任务进度事件、归档压缩/加密与目录锁、新进程启动、实时渲染设置；工具面 62；headless 43 + 真窗口 44 项 0 失败（见 68）；`scene.batch atomic=false` 无跨场景 Undo；G96 起 `kind=node` 支持 set/add/remove/rename/move，3D drag 仍只保证平移 |
| G65 统一引擎对象层 | `engine.object attach/inspect`、场景节点/资源/editor-only 单例借入、返回值自动句柄 | **完成**：`attach` 支持 node（编辑场景根内）/resource（`res://`）/singleton（editor-only），`inspect` 回类/继承/instance_id/脚本/属性/方法/信号；原有 get/set/call/release/list 对同一句柄生效；`handle_objects` 默认把返回 Object 自动接入句柄（单次≤64）；attached 写/非只读调用走动态确认门并回 `raw=true`、`undo_recorded=false`；借入对象 release 保留，Node/单例用 ObjectID stale 校验，RefCounted 强 Ref 保活；工具仍 62；真机 69 项 0 失败（见 69）；编辑器内自定义脚本方法需 `@tool` |
| G66 运行时操控层 | `runtime.object`、`runtime.command list/describe`、`runtime.input kind` | **完成**：游戏场景树 BFS、Node/Resource 借入与 inspect、实时属性 get/set、脚本方法 call、返回值自动句柄、release/list；游戏注册命令 schema 发现；key/mouse_button/mouse_motion/mouse_wheel 原生输入与 action 回归；G66 时 63 工具；直接端点 60/0、真实工具层 19/0（见 70）；raw 写/调用不进 Undo，不覆盖 OS 级全局输入与游戏未启动时的对象 |
| G67 游戏 UI 与拖拽 | `runtime.ui query/click`、`runtime.input kind=drag` | **完成**：实时 Control BFS（path/name/text/type/visible/depth/limit）、`rect/center/disabled/mouse_filter` 回读；按精确路径点击中心，hidden/disabled/ignore/zero_size/subviewport/outside-viewport 拒绝，dry-run 只回 `would_click`；拖拽一次完成 approach→press→steps 线性 motion→release，`steps` 1..64，临时关闭累积输入避免 motion 合并；工具 64；直接端点 headless 43/0、真窗口 43/0、真实工具层 17/0（见 71）；不覆盖 3D 拾取、SubViewport 与遮挡检测，点击成功仍需回读游戏状态 |
| G68 视觉与空间闭环 | `runtime.capture`、`runtime.pick`、`runtime.wait`、`runtime.input keys/joypad/hold_ms/path` | **完成**：每次调用都刷新根视口截图（headless 明确 `no_renderer`）、`save_to` 沙箱与 `max_width`；`Camera3D` 射线 + `PhysicsDirectSpaceState3D::intersect_ray` 返回 collider/point/normal/distance，支持 mask/exclude；`kind=keys` 组合键、手柄按键/轴、`hold_ms` 在游戏帧内到期释放、`path` 路径拖拽；`runtime.wait` 支持 frames/milliseconds/command/property 与 timeout；工具 67；直接端点 headless 36/0、真窗口 43/0、真实工具层 30/0（见 72）；截图不覆盖 SubViewport，pick 不覆盖 2D 自绘/遮挡，等待不监听引擎 signal |
| G69 多视口截图与拾取 | `runtime.capture viewport`、`runtime.pick viewport` | **完成**：`viewport` 可选路径，默认根视口；`SubViewport` 截图要求 `UPDATE_ALWAYS`，拾取用 `find_world_3d()` 取自己的物理世界；返回实际 `viewport` 路径与视口尺寸；夹具 160×90 SubViewport；直接端点 headless 7/0、真窗口 9/0、工具层 7/0（见 73）；仍不覆盖离屏纹理/外部窗口，输入坐标仍只按根视口 |
| G70 多视口输入 | `runtime.input viewport`、`runtime.ui.click` SubViewport | **完成**：鼠标 press/wheel/motion/drag 按目标视口归一化；根视口走 `Input::parse_input_event`，子视口走 `Viewport::push_input(..., true)`；每视口独立指针位置与按键位；`runtime.ui.click` 可按 Control 所属视口注入；夹具 SubButton；直接 headless 15/0、真窗口 15/0、工具层 headless/headful 各 10/0（见 74）；键盘/手柄仍全局，不做 Container 屏幕坐标映射 |
| G71 多视口输入补齐 | `SubViewportContainer` 坐标、key/joypad `viewport` | **完成**：`runtime.input/capture/pick` 接受容器并解析唯一子视口；`stretch` 按 `shrink` 映射，非 stretch 恒等且越界拒绝；key/keys/joypad 走 `push_input`，`action` 仍全局；`hold_ms` 释放记 `ObjectID`；夹具两个容器 + 两个 probe；直接 headless 32/0、真窗口 33/0、工具层 headless/headful 各 13/0（见 75） |
| G98 真模型端到端 | `tests/real_model_e2e.py` | **完成**：真实 OpenAI 兼容网关下六任务（读文件/搜索/查场景/写节点/3D rotate/长程多操作），27 项判据全部读引擎状态；`auto/deepseek-v4.1-flash` 连续 3 次 27/0；密钥只走子进程环境；3D 任务用单步预算避开网关长历史 400（见 103） |
| G99 引擎内 LLM 视觉 | `editor.view include_image`、`extract_tool_image()` | **完成**：截图可选回 PNG base64；模型调用截图时视觉循环自动补 `include_image`；LLM 从 `data.base64`/`data.preview.base64` 提取图片，作为请求级 `image_url` user 消息发送，不进 ChatStore/ContextBuilder；多图按 `max_images_per_step` 入队裁剪；`llm_state.images_sent/images_sent_last/images_dropped/images_pending` 可核对；三阶段 mock 30/0（2 图/never/1 图丢 1），真实模型 `--headful --vision` 第 7 任务回答红色 33/0（见 104） |

每个阶段必须过：

- G0/G1 的契约测试与假服务端测试；G7 再补外部协议兼容测试；
- 目录规则；协议生成物、工具契约生成物（`tools/gen-tool-specs.py --check`，已生效）；
- v1 回归仅作行为参考；v2 按本阶段新建对应的 P5/T3/game 等价套件，不直接复用 v1 断言；
- 性能基准前后对比；
- 无静默覆盖用户文件、无未撤销场景修改。

## 10. 仓库与迁移

旧仓库：

- `main` 保留 P14，打 tag `v1-final`；
- 不再往 114 工具面上加新功能，只修安全问题。

v2：

- **已决定：同一仓库的 orphan `v2` 分支，不新建独立仓库，不把 v1 历史拖进来**；
  这样 GitHub 备份、Issue 和发布入口保持一个，v2 的提交仍然从干净根开始；
- 从 v1 **参考并移植**，不直接依赖 v1 的目录或运行产物：`undo/`、`handle/`、`metrics/`、
  `event/`、`io/` 的编解码思路、`tests/integration` 方法、`tools/self-dev.py`、`package.py`；
- 不照搬：114 工具注册表、旧 AgentDock、重复的 `fs/script` 工具边界、366 条 P5 断言。

## 11. 不能保证零问题，但保证早暴露

“不要后面又出现啥问题”不能靠口头承诺，靠硬门：

- 每个写操作有 `dry_run`；
- 场景/资源改动必须 `UndoRedo`；
- 代码修改必须 `mtime + sha256` 冲突检测；
- 危险操作必须确认门；
- 每次提交跑 `self-dev.py check`；
- 每个阶段跑真机回归和基准；
- 失败就回退到上一个 Git 检查点，不把“部分成功”写成“完成”。

## 12. 第一步

G0 只做**最小纵向切片**：

1. 空 Godot 项目 + C++ 模块 + 原生 Dock；
2. 5 个工具：`workspace.read`、`workspace.apply_patch`、`workspace.diagnostics`、
   `scene.query`（带可选 `scene_path`，可在不打开编辑器场景的情况下读取刚生成的 `.tscn`）、
   `runtime.run`（G0 只做 smoke：启动、等 ready、截图、收尸）；
3. 一个任务：生成 `Player` 场景 + 移动脚本 → 运行 → 截图；
4. 记录 dispatch、RTT、UI 帧、patch 耗时。

G0 通过后再扩工具面。先证明“能生成、能改、能跑、能看”，再谈“操控一切”。

## 13. G100 起的产品下限

G99 之前，v2 的上限是“工具很强、任务能跑”；下限仍是“没有一款能从头玩到尾的游戏”。G100 把下限改成 **可玩垂直切片**：`tests/fixtures/g100-project` 的 `Null Signal` 从标题页进入，三波敌人 + Boss，冲刺/无敌帧/掉落/存档/设置/胜负流程齐全，headless 与真窗口都能自动验收，无作弊机器人连续通关。

但这不是“专业游戏开发者水平”。G100 只证明：

- 能做出一款**可通关**的小游戏；
- 关键状态能被命令面读取并独立断言；
- 真实窗口 60 fps、截图、音频、存档、设置都能工作。

尚未证明：

- 5–8 分钟内容与难度曲线；
- 真实美术/音频资产管线；
- Windows 导出包与干净机器运行；
- 真人试玩的手感、引导与重玩价值；
- 平台级 QA（缩放、失焦、手柄、存档损坏、长时间运行）。

因此 G101 的入口不是“再加工具”，而是把这五项逐条变成硬验收。详见 [105-g100-vertical-slice.md](105-g100-vertical-slice.md)。

G101 的落地形态是同一套 `Null Signal` 规则的八波分支 `tests/fixtures/g101-project`：G100 保持冻结，不把基线改坏。八波、双 boss、NORMAL/HARD、真实 PNG/WAV/TTF 资产、Windows 单文件导出与干净目录自检（16/0、包 68,088,208 B、selftest 24/0）、73/79 项 floor、`g101_autoplay.py` 12/0 + 发布包 421.8 秒无作弊通关、平台级 QA 清单都已拆成独立脚本；真人试玩单独放在 [107-g101-playtest-kit.md](107-g101-playtest-kit.md)，**没有真人记录就写“未完成”**。设计、取舍与最终证据见 [106-g101-professional-floor.md](106-g101-professional-floor.md)。

G111–G115 把产品层剩余五个缺口补上：G111 最近 64 条调用轨迹与卡片按 `call_id` 精确行定位（G6 57/0）；G112 每会话按工具 `allow/deny` 偏好、`rejected_by_preference` 与审批记录 `preference`（G72 30/0、G73 57+17/0）；G113 逐请求 trace 与输入/输出单价成本估算（G73 trace 5 项 PASS、Activity 展示）；G114 每 chat 一个 `LlmAgent`，后台会话继续飞行、`llm_chats` 带 `busy/phase`（G73 parallel 12 项 + 重启 17/0）；G115 外部桥最多 8 连接、每连接授权/订阅/游标与第 9 个拒绝（G115 17/0、G13 14/0、G43 15/0）。工具面仍 117/12，详见 [117](117-g111-call-trace.md)–[121](121-g115-multi-client.md)。

G78R 把发布质量补成可执行的门：真实 `Northstar Studio` 工程 20 个任务（读工程/搜索/符号/场景查询/诊断/建节点/改位置/改名/复制/重挂/删除/材质/主题/本地化/工程查询/输入注入/动画/计划/建场景/保存）全部 PASS，4 类故障（503 重试、未知工具后恢复、畸形 SSE 后不粘死、primary 失败 fallback 成功）全部 PASS；`benchmarks/g78r_release_perf.py` 的 `tools/list` p95 3.13 ms、`workspace.read` p95 8.43 ms、`agent/snapshot` p95 3.10 ms 均在 20 ms 预算内；`tools/installer.py` 产出约 91 MB portable 包并完成安装/启动/卸载 19/19 往返；`tools/release_gate.py` 一条命令串起静态检查、20 任务、性能、安装包，第二次全绿 `RELEASE_GATE=PASS`。证据见 [153-g78r-release-quality.md](153-g78r-release-quality.md) 与 `docs/evidence/g78r/`。

G77 把多模型路由与会话预算补成产品能力：`model_routes` 按 `plan/execute/vision` 选择模型，`fallback_models` 支持最多 4 级有序降级并兼容旧 `fallback_model`；`trace` 记录实际模型与 `route`；单轮/会话的 USD 与 token 预算在发请求前阻止下一跳，缓存命中仍可零成本返回；Workbench 新增并持久化会话成本预算。G7 产出 `G77_MODEL_ROUTING=PASS`、`G77_BUDGET_POLICY=PASS`，G131 的 5 项设置断言、G5/G6/G126/G145 全部 PASS；边界是 session 花费按 chat 内存累计、不跨进程恢复，预算不回滚已执行工具。见 [154-g77-routing-budget.md](154-g77-routing-budget.md) 与 `docs/evidence/g77/`。

G147 把审批从“无限期等待”改成有界安全门：`approval_timeout_ms` 默认 60 秒、可配 0..3600000，0 表示沿用工具 hint；进入 `waiting_approval` 时记录 `deadline=now+MIN(tool hint, 配置上限)`，`poll()` 到期自动拒绝当前工具并追加 `approval_expired` tool message，`approve()` 过期不再执行工具；`llm_state` 暴露 `approval_timeout_ms`、`approval_expired_count` 与 `pending.timeout_ms`；Workbench 批准区和跨会话收件箱显示有效期，审批历史卡与 tool 卡映射为 `expired`。G72 新增 `expire write` 场景，47/0（含 `expire_no_file`、`expire_tool_closed`、`expire_card`），G5/G6/G7 PASS。边界：只处理仍在等待的调用，不回滚更早的工具副作用，截止点不跨进程恢复，过期后 `approve()` 返回 `precondition_failed`。见 [155-g147-approval-expiry.md](155-g147-approval-expiry.md) 与 `docs/evidence/g147/`。

G148 把“谁能用哪些工具”从会话偏好提升为项目级团队策略：项目根 `.agent/team_policy.json` 定义角色、`default_role`、`allow/deny` 模式（精确名 / `前缀*` / `*`），`allow` 缺省即默认拒绝、`deny` 优先；每个 Workbench 会话持久化角色，新会话用默认角色；LLM 请求只携带角色可见工具 schema，执行入口再次校验并返回 `policy_denied`，模型即使猜到隐藏工具名也拿不到执行；无 `chat_id` 的外部/默认会话使用 `default_role`；策略文件可热重载，无效 JSON/字段 fail closed。Workbench 增加角色选择器、策略摘要与“重载 `.agent/team_policy.json`”按钮。`tests/g148_team_policy.py` 67/0，覆盖 mock LLM 工具面无写工具且强行调用被拒、坏 JSON 全拒、角色跨会话持久与 UI 切换；G5/G6/G7/G72 全 PASS；工具面仍 117/12。见 [156-g148-team-policy.md](156-g148-team-policy.md) 与 `docs/evidence/g148/`。

G149 把单角色会话扩成多角色集合：`ChatStore.Chat.roles` 最多 8 个角色，`llm_set_roles` 校验非空/字符串/1..64 字符/角色存在/去重，旧 `llm_set_role` 与旧 JSON `role` 字段继续兼容；权限计算取所有选中角色 `allow` 的并集，任一角色 `deny` 命中即拒绝，未知/空角色忽略，过滤后为空回退 `default_role`，无策略不限制、无效策略全拒。LLM 工具面、执行入口、`call_tool_ex` 与 `llm_state` 全部改用角色数组并保留 `team_role` 旧字段。Workbench 保留 `ChatRoleSelect` 单角色快捷切换，新增 `ChatRolesMenu` 多选菜单、当前角色勾选、`viewer + editor` 状态、取消最后一个角色拒绝与无效策略禁用。`tests/g149_team_roles.py` 72/0，覆盖并集/deny 优先/未知角色/空集合回退/非法角色集合/持久化/mock LLM 强行调用被拒/多选 UI/失败关闭；G148 67/0、G5/G6/G7/G72 全 PASS；工具面仍 117/12。见 [157-g149-multi-role.md](157-g149-multi-role.md) 与 `docs/evidence/g149/`。

G150 补只读父/子代理：`agent.spawn`（T2/editor.control/dry-run）创建 `sub-<n>` 临时 `LlmAgent`，`agent.wait`/`agent.list`（T1）轮询与列出，`agent.cancel`（T2）取消；子代理独立消息上下文、不写 ChatStore、不出现在 Workbench 会话列表。子角色默认继承父角色，显式角色必须是父角色子集；工具面只留 capability 以 `.read` 结尾的工具，执行入口再次硬拦截非只读调用并返回 `policy_denied`。每父会话最多 4 个 running、全局 16 条记录，`max_steps` 1..12、`timeout_ms` 5000..120000，`llm_cancel/llm_cancel_chat/llm_reset/llm_delete_chat` 会传播取消。`tests/g150_subagents.py` 15 请求、父工具面 121、子只读工具面 36、45 PASS/0 FAIL，G149 72/0、G5/G6/G7/G72 全 PASS；工具面 117→121、T1 38→40、T2 52→54。见 [158-g150-subagents.md](158-g150-subagents.md) 与 `docs/evidence/g150/`。

G151 补子代理的 Workbench 可观测性：Tab 从 7 个增到 8 个，新增 `Agents` 页（`AgentsStatus/AgentsList/AgentsLog/AgentsCancel`），列表按 `sub-1 · running · admin · 2/4 步 · 1 工具` 展示，详情含任务、角色、步数、工具调用、耗时、结果与错误，运行中子代理可取消；`llm_subagents`/`llm_subagent_wait` 增加 `task`/`elapsed_ms`，`agent/ui_state` 增加 `subagents`，宿主新增 `subagent_revision` 并入 Workbench 刷新 revision，`_poll_subagents` 在步数/工具数变化与 done/failed/timeout 时递增。G150 扩到 51 PASS/0 FAIL（含 6 条 Agents UI 断言），G6 69 PASS/0 FAIL（`tabs_eight`、`agents_controls`、`agents_empty`），G149/G5/G7/G72 全 PASS；工具面仍 121/12。见 [159-g151-subagent-workbench.md](159-g151-subagent-workbench.md) 与 `docs/evidence/g151/`。

G152 补父/子代理共享预算：`LlmAgent.absorb_external_usage` 把子代理累计 prompt/completion token 与 USD 并入父会话账本，同时单列 `subagent_*` 计数；`Subagent.reported_*` 做增量吸收，避免每帧重复计费，取消/销毁/`llm_reset` 路径也可 drain。`remaining_budget()` 返回已用/剩余/上限/是否耗尽，`llm_subagent_spawn` 在父剩余预算恰为 0 时返回 `precondition_failed` + `budget_exhausted`，否则把子代理 `max_session_tokens/max_session_cost_usd` 收紧为 `min(原配置, 父剩余)`。`llm_subagents` 增加子代理 `session_prompt_tokens/session_completion_tokens/session_cost_usd`，`llm_state` 增加 `subagent_total_tokens/subagent_cost_usd`。G150 扩到 53 PASS/0 FAIL（新增 `parent_absorbs_child_tokens`、`parent_budget_blocks_spawn`），G6 69/0、G149/G5/G7/G72 PASS；工具面仍 121/12。见 [160-g152-subagent-budget.md](160-g152-subagent-budget.md) 与 `docs/evidence/g152/`。

G153 补子代理 cancel/timeout 覆盖：G150 探针新增 `agent.cancel` 工具入口（`call_tool_ex` → `tool_agent_cancel` → `llm_subagent_cancel`）与 `status=timeout` 断言（`timeout_ms=5000`，mock 延迟 6.5 秒），不新增工具、不改生产代码。G150 扩到 17 请求、57 PASS/0 FAIL（`agent_cancel_tool_entry`、`child_timeout_status` 等 4 条），工具面仍 121/12。见 [161-g153-subagent-cancel-timeout.md](161-g153-subagent-cancel-timeout.md) 与 `docs/evidence/g153/`。

G154 把项目级角色从“用户自己抄 allow 列表”推进到内置职能角色包：`TeamPolicy` 支持 `preset: "godot-team"`，内置 `viewer/orchestrator/scene/script/resource/ui/qa/admin` 八个角色及工具白名单，策略仍可有本地 `roles`；同名角色整条替换预设、新角色追加，未知预设 fail closed。八个角色分别覆盖只读巡检、编排与验收、场景/关卡、脚本/工程代码、资源/资产、编辑器 UI/主题、测试/日志/运行时、全权限；会话仍可多角色并集/deny 优先，子代理仍只拿各自角色的 `.read` 子集，写工具不因子代理角色放开。`tests/fixtures/g154-project/.agent/team_policy.json` 是该预设的最小参考配置。新增 `tests/g154_team_roles.py`：`pack` 83 PASS/0 FAIL、`merge` 88 PASS/0 FAIL（自定义 `docs` 追加与同名 `scene` 覆盖），G148 67/0、G149 72/0、G150 17 请求 57/0、G6 69/0、G5/G7/G72 PASS；工具面仍 121/12。见 [162-g154-built-in-team-roles.md](162-g154-built-in-team-roles.md) 与 `docs/evidence/g154/`。

G155 把“引擎研发”纳入 Agent 的能力范围：`godot-engine-team` 预设提供 `viewer/orchestrator/engine-core/renderer/physics/build/module/patch-docs/admin` 九个角色，覆盖源码/符号/日志只读巡检、任务编排、引擎核心与模块 C++、渲染、物理、构建测试、补丁文档；`build` 角色没有源码写权限，`patch-docs` 没有 `engine.build`，默认仍是最小权限 `viewer`。`engine.build` 从项目根 `.agent/engine.json` 读取 `build/test` 两段命令，首参数走可执行 allowlist，`cwd`/`env`/参数长度都做校验，启动脱离的 `cmd.exe`/`/bin/sh` 子进程，输出写 `user://agent_builds/job-<id>/build.log`，退出码写 `exit.txt`；`config/start/status/log/cancel` 分步调用，`start` 支持 dry-run，`cancel` 在 Windows 走 `taskkill /T /F`。修复了 Windows 子进程退出后日志短暂被锁、`status=ok` 但 log 为空的重试竞态。G155 45 项 REQUIRED / 129 条 PASS / 0 FAIL，G6/G154/G148/G149/G150 全 PASS；工具面 121→122、T3 27→28、能力位仍 12。见 [163-g155-engine-team-build.md](163-g155-engine-team-build.md) 与 `docs/evidence/g155/`。

G156 把 Workbench Chat 页从普通表单面板改成 Agent 窗口：深色主题、AGENT 品牌头（在线状态 + 工具数）、左侧会话/角色侧栏、`ChatHeader` 阶段徽标（IDLE/STREAMING/DONE/FAILED/WAITING_APPROVAL）、`ChatEmpty` 空状态、卡片化 `ChatComposer`、带左侧状态强调条的卡片；保留 G6 的 8 个 Tab 名/顺序和全部既有节点名，功能契约不变。headful 截图见 `docs/evidence/g156/workbench.png`，G155 与 G6 回归 PASS。见 [164-g156-workbench-agent-ui.md](164-g156-workbench-agent-ui.md)。

G157 把九个引擎研发角色从“同一会话换角色帽子”升级为真正的父/子团队：父会话的 `orchestrator` 是负责人，`agent.team` 的 `roster/spawn/status/cancel` 负责组队、派出 1..4 名成员、查看状态与取消；每名成员是独立 `LlmAgent`、独立上下文、只读工具面，任务自动包一层中文提示，负责人收到成员报告后统一修改与落盘。成员仍禁止 `admin`/`orchestrator`，每父会话最多 4 个运行中、全局 16 条记录，父预算与并发上限沿用 G150/G152；启动失败会取消已启动成员，未配置模型时返回干净失败且不留下运行中子代理。Workbench 全部用户可见文案改为中文（品牌、阶段、Tab、角色标签、`允许/拒绝`、`成功/失败`、接口地址/模型名/接口密钥/最大步数/词元），角色下拉显示中文标签而不是 `engine-core` 这类内部 id，Agents 页改为“团队”页并用 4×2 成员卡片展示团队名、负责人与 7 名成员。G157 45 项真机断言 PASS（含 mock 模型下 2 名成员真实启动、独立完成与结果回读），G155/G6/G154/G148/G149/G150 全 PASS；工具面 122→123（T2 54→55）、能力位仍 12。截图见 `docs/evidence/g157/workbench-chat.png` 与 `docs/evidence/g157/workbench-team.png`。见 [165-g157-agent-team-chinese-ui.md](165-g157-agent-team-chinese-ui.md)。
G158 把团队页的静态卡片升级为实时状态：按角色显示待命/运行中/完成/失败/超时/已取消、步数与耗时，卡片只在团队结构变化时重建、状态原地刷新；新增 `llm_team_report` 与 `agent.team action=report`，把成员任务、结论、证据与错误合成一份中文报告，Workbench 团队页可进入独立报告阅读模式并返回成员列表。G157 断言从 45 扩到 53 项全 PASS（含报告渲染、报告按钮和实时卡片），G6/G148/G149/G150/G154/G155 回归 PASS；工具面仍 123、能力位 12。截图见 `docs/evidence/g158/workbench-team.png`、`workbench-report.png` 与 `workbench-chat.png`。见 [166-g158-team-live-report.md](166-g158-team-live-report.md)。
G159 把团队成员从只读升级为受控写入：`agent.team action=spawn` 的任务可带 `write/write_tools/write_paths`，`_call_tool_in_session` 对非读工具、工具白名单与 `res://`/`user://` 路径范围做硬拦截；每次子代理写强制 `confirmation_required`，父代理的 `agent.team action=approve` 才能推进，子代理自己的 `allow` 偏好不能自动放行。批准写入延后一帧执行，避开 `agent.team` 自身的会话写事务，否则 `workspace.batch` 会返回 `busy`。G159 74 项断言 PASS（12 次 mock 请求），G157 53/G6/G148/G149/G150/G154/G155 回归 PASS；工具面仍 123、能力位 12。截图见 `docs/evidence/g159/workbench-write-approval.png` 与 `workbench-write-report.png`。见 [167-g159-team-controlled-write.md](167-g159-team-controlled-write.md)。
G160 给团队页补人工接管：`TeamApprovalBar` 显示待批角色/工具/调用 id，`TeamWriteApprove/TeamWriteReject` 以 `actor="user"` 调用 `llm_team_approve`，只处理当前第一条；批准仍延后一帧，拒绝带中文原因且不落盘；子代理新增 `last_approval_actor` 审计字段。G159 套件扩到 91 项断言（16 次 mock 请求，含真机 `pressed` 信号批准/拒绝与文件断言），G157 53/G6/G148/G149/G150/G154/G155 回归 PASS；工具面仍 123、能力位 12。截图见 `docs/evidence/g160/workbench-human-approval.png` 与 `workbench-team-report.png`。见 [168-g160-human-team-approval.md](168-g160-human-team-approval.md)。
G161 新增 `godot-game-team` 专业游戏研发团队：制作人 `orchestrator` + 系统策划 `designer`、关卡策划 `level`、叙事策划 `narrative`、美术 `art`、音频 `audio`、程序 `engineer`、测试 `qa`，共 8 个角色、4×2 中文卡片；每个角色有独立职责描述与工具白名单，`llm_team_spawn` 把职责写进子代理任务，只读子代理系统提示改为中文。G161 106 项断言 PASS（7 次 mock 请求、两批真实启动 7 名成员），G6/G148/G149/G150/G154/G155/G157/G159 回归 PASS；工具面仍 123、能力位 12、158 Python 文件。截图见 `docs/evidence/g161/workbench-game-team.png` 与 `workbench-game-report.png`。见 [169-g161-game-dev-team.md](169-g161-game-dev-team.md)。
G162 新增全权开发模式：`--agent-full` 与 Workbench 第四档“全权（不确认；子代理同样全权）”。full 下 12/12 能力位、123/123 工具全部可见，`list_tools_for_roles` 跳过 `team_policy`；父代理写工具跳过 `requires_confirmation`，子代理跳过写授权与逐次审批，`llm_team_spawn` 自动给成员 `write=true`；`engine.object` 的危险类/单例/方法黑名单与 `engine.call` 的 `free/queue_free` 拒绝在 full 下放行。私有未绑定 C++ 方法仍不可反射调用，“加功能”仍走 `workspace.apply_patch` + `engine.build` + `test.run`。G162 33 项断言 PASS（2 次 mock 请求：父代理无确认写文件、`engine.object` attach `OS` 并调用、子代理无审批落盘），G161 106/G159 91/G157 53 回归 PASS；工具面仍 123、能力位 12、159 Python 文件。见 [170-g162-full-access.md](170-g162-full-access.md) 与 `docs/evidence/g162/`。


G168 解决“切到团队页就看不到对话上下文”：在 `WorkbenchNav` 与 `WorkbenchTabs` 之间新增 `WorkbenchContextBar`，非对话页显示最近一条用户目标与智能体结论（三行、可换行、tooltip 全文），右侧“对话”一键切回正文；品牌行新增 `ChatTeamBadge`（团队/运行/排队，点击进团队页）。修复两个真实布局 bug：隐藏子项显示后 `VBoxContainer` 不重排导致上下文条只有 71 px 宽，以及 `Label.clip_text=true` 与 autowrap 冲突只画一行；显示时强制 `NOTIFICATION_SORT_CHILDREN`，`clip_text=false`、`max_lines_visible=3`，摘要长度 32/90。G168 真实发送 + mock 回复 16/0（`G168_RESULT=PASS`），G166 35/0 + 5 条新节点断言，截图见 `docs/evidence/g168/`，见 `docs/175`。G169 按用户选择把“大窗”改成右侧 Agent 侧窗：520 px 宽、编辑器高，贴编辑器右边缘（屏幕够宽时并排，否则覆盖检查器列），上方对话、下方团队/审批/任务三页签，输入框固定底部；G168 侧窗扩展 22/0、G166 38/0，截图见 `docs/evidence/g169/`，见 `docs/176`。




