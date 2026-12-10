# v2 交接：现在到哪、下一步做什么

> 这份文件不是设计散文，是给下一个会话的**防忘清单**。
> 长期方案在 [docs/00-plan.md](docs/00-plan.md)；契约在 [docs/01-g0-contracts.md](docs/01-g0-contracts.md)；
> 真实验收数据在 [docs/04-g0-acceptance.md](docs/04-g0-acceptance.md)、[docs/05-g1-acceptance.md](docs/05-g1-acceptance.md)、
> [docs/06-g2-patch-acceptance.md](docs/06-g2-patch-acceptance.md)、[docs/07-g3-scene.md](docs/07-g3-scene.md)、
> [docs/08-g4-runtime-control.md](docs/08-g4-runtime-control.md)、[docs/09-g5-llm-loop.md](docs/09-g5-llm-loop.md)、
> [docs/10-g6-workbench.md](docs/10-g6-workbench.md)、[docs/11-g7-external-release.md](docs/11-g7-external-release.md)、[docs/12-g8-editor-task.md](docs/12-g8-editor-task.md)、[docs/13-g9-task-loop.md](docs/13-g9-task-loop.md)、[docs/14-v1-v2-compare.md](docs/14-v1-v2-compare.md)、[docs/15-g10-task-verify.md](docs/15-g10-task-verify.md)、[docs/16-g11-native-bench.md](docs/16-g11-native-bench.md)、[docs/17-g12-performance.md](docs/17-g12-performance.md)、[docs/18-g13-external-robustness.md](docs/18-g13-external-robustness.md)、[docs/19-g14-animation.md](docs/19-g14-animation.md) 、[docs/20-g15-tilemap.md](docs/20-g15-tilemap.md) 与 [docs/21-g16-audio.md](docs/21-g16-audio.md)。

## 1. 当前状态

| 项 | 状态 |
|---|---|
| v1 | **冻结**，tag `v1-final`；`main` 只保留 v1 参考，不再加 114 工具面的新功能 |
| v2 | 分支 `v2`；G0、G1 内核、G2 工作区切片、C6 游戏进程、G3a 场景切片、G3b 资源核心与异步导入、G4 游戏控制、G5 引擎内 LLM 循环、G6 Workbench、G7 外部入口与发布、G8 编辑器/任务域、G9 任务面板与参数级回填、G10 任务验收闭环、G11 同机基准与 50 节点闭环、G12 真实 IO 线程/紧凑 create/尾部统计、G13 非阻塞写回/慢客户端/第二客户端拒绝、G14 高层动画读取与批量关键帧编辑、G15 TileMap/GridMap 单元查询与批量 cell 编辑、G16 音频总线/效果器/布局读写、G17 高层材质读写、G18 编辑器日志查询、G19 进程内脚本执行与日志文件尾部、G20 ClassDB 反射与一次性引擎调用、G21 编辑器 UI 查询/控件编辑/按钮菜单对话框操作、G22 动画播放/定位/停止/队列、G23 持久引擎对象句柄、G24 音频效果器参数与总线 send 路由、G25 AnimationTree 状态机查询与运行时控制、G26 AnimationTree 根状态机图编辑、G27 animation audio 轨道关键帧、G28 音频播放查询与控制、G29 音频效果器链重排、G30 AnimationTree 过渡端点、G31 TileMap 随机填充、G32 编辑器日志清空、G33 GridMap 随机填充、G34 `engine.quit` 进程退出、G35 legacy TileMap 多层批量、G36–G162 已验收；当前 123 个产品工具 / 12 个能力位（T1 40 / T2 55 / T3 28）；文档见 `docs/00`–`170` |
| G100 验收 | 可玩垂直切片 `Null Signal`：标题/三波/Boss/胜利失败、自动瞄准/冲刺无敌帧/掉落、程序化音效与音乐、检查点存档与设置；真游戏进程 headless 50/0、真窗口 53/0、无作弊机器人 10/0 三次通关（36–46 秒）；修 `runtime.ui.click` 奇异变换兜底、低帧率子弹扫掠碰撞、击杀回调顺序；未做导出模板与真人试玩；见 `docs/105` |
| G104 验收 | 证据链补齐：资产 strict `actual=36/ledger=25/warnings=[]`；真窗口 1280×720 UI 对比度 9 文本 `contrast_failures=0`（修 `#4f6479`→`#7089a3`）；Windows 低级键鼠钩子 + `os-record --launch`（注入冒烟 2 事件，真人记录仍空）；G101 发布包恢复 WAV 原生循环音乐，152.8s 到 defeat、125s 带截图存活；工具面仍 117/12；见 `docs/110` |
| G150 验收 | 只读父/子代理：`agent.spawn/wait/cancel/list`；子代理 `sub-<n>` 临时 `LlmAgent`、独立上下文、不落 ChatStore；角色继承/子集、`.read` 工具面与执行入口二次拦截；每父会话 4 running、全局 16 条、`max_steps` 1..12、`timeout_ms` 5s..120s、父取消传播；G150 15 请求 / 父 121 / 子 36 / 45 PASS，G149/G5/G6/G7/G72 全 PASS；工具面 117→121；见 `docs/158` 与 `docs/evidence/g150/` |
| G151 验收 | 子代理 Workbench：第 2 个 Tab `Agents`，`AgentsStatus/AgentsList/AgentsLog/AgentsCancel` 展示子代理状态/角色/步数/工具数/耗时/任务/结果并取消 running；`llm_subagents`/`llm_subagent_wait` 增加 `task`/`elapsed_ms`，`ui_state` 增加 `subagents`，`subagent_revision` 并入刷新；G150 51 PASS/0 FAIL（含 6 条 UI 断言）、G6 69 PASS/0 FAIL（8 Tab），G149/G5/G7/G72 PASS；工具面仍 121/12；见 `docs/159` 与 `docs/evidence/g151/` |
| G152 验收 | 父/子代理共享预算：`LlmAgent.absorb_external_usage` 把子代理累计 token/USD 并回父会话并单列 `subagent_*`，`Subagent.reported_*` 增量吸收，`_poll_subagents` 对已结束/已取消子代理继续 drain；`remaining_budget` 在 spawn 时收紧子代理 `max_session_*`，父预算耗尽返回 `precondition_failed/budget_exhausted`；`llm_subagents` 回子代理 `session_*`；G150 53/0（新增 `parent_absorbs_child_tokens`、`parent_budget_blocks_spawn`）、G6 69/0、G149/G5/G7/G72 PASS；工具面仍 121/12；见 `docs/160` 与 `docs/evidence/g152/` |
| G153 验收 | 子代理 cancel/timeout 覆盖：`agent.cancel` 工具入口（`call_tool_ex`）返回 `status=cancelled`；`timeout_ms=5000` 的子代理撞 5 秒超时，`llm_subagent_wait` 返回 `status=timeout`、错误含 `exceeded`；G150 17 请求、57/0（4 条新断言），生产代码与工具面不变；见 `docs/161` 与 `docs/evidence/g153/` |
| G154 验收 | 内置职能角色包 `godot-team`：`TeamPolicy` 支持 `preset`，内置 viewer/orchestrator/scene/script/resource/ui/qa/admin 八个角色；本地同名角色整条覆盖、新角色追加，未知预设 fail closed；`tests/fixtures/g154-project` 是最小参考配置；G154 pack 83/0 + merge 88/0，G148 67/0、G149 72/0、G150 57/0、G6 69/0、G5/G7/G72 PASS；工具面仍 121/12；见 `docs/162` 与 `docs/evidence/g154/` |
| G155 验收 | 引擎研发角色包 `godot-engine-team`：viewer/orchestrator/engine-core/renderer/physics/build/module/patch-docs/admin 九个角色，默认 viewer；`engine.build` 从 `.agent/engine.json` 启动受控 build/test 子进程，`config/start/status/log/cancel`，日志尾部与 `exit.txt`；修复 Windows 退出后日志短暂被锁导致 `status=ok` 但 log 空的重试竞态；G155 45 REQUIRED / 129 PASS / 0 FAIL，G6/G154/G148/G149/G150 PASS；工具面 121→122、T3 27→28、能力位 12；见 `docs/163` 与 `docs/evidence/g155/` |
| G156 验收 | Workbench Agent 窗口：深色主题、AGENT 品牌头（在线/工具数）、左侧会话/角色栏、ChatHeader 阶段徽标、ChatEmpty 空状态、ChatComposer 卡片输入区、左强调条状态卡；保留 G6 的 8 Tab 名/顺序与全部既有节点名；headful 截图 `docs/evidence/g156/workbench.png`（`G156_SCREENSHOT ERROR=0`），同次 G155 PASS；见 `docs/164` |
| G157 验收 | 引擎研发团队：`orchestrator` 负责人 + `agent.team` 派 1..4 名独立上下文只读成员（roster/spawn/status/cancel，失败回滚，admin/orchestrator 禁止）；中文角色标签；Workbench 全中文（品牌、阶段、8 个 Tab 标题、4×2 团队卡片、设置、状态、词元），节点名不变；G157 45 PASS（含 mock 模型下 2 名成员真实完成）、G155/G6/G154/G148/G149/G150 PASS；工具面 122→123、T2 54→55；截图 `docs/evidence/g157/workbench-{chat,team}.png`；见 `docs/165` |
| G158 验收 | 团队实时卡片与汇总报告：卡片按角色显示运行中/完成/失败/超时/已取消与步数/耗时；`llm_team_report` + `agent.team action=report` 汇总成员结论、证据和错误；Workbench 团队页报告阅读模式可返回成员；G157 53 PASS（含报告渲染与实时卡片）、G6/G148/G149/G150/G154/G155 PASS；工具面仍 123、能力位 12；截图 `docs/evidence/g158/workbench-{chat,team,report}.png`；见 `docs/166` |
| G159 验收 | 团队受控写入与父代理审批：`agent.team action=spawn` 任务可带 `write/write_tools/write_paths`，子代理非读工具、工具白名单与 `res://`/`user://` 路径范围在 `_call_tool_in_session` 硬拦截；每次写强制 `confirmation_required`，父代理用 `agent.team action=approve` 逐次批准；批准写入延后一帧，避开 `agent.team` 的会话写事务；G159 74 PASS（12 次 mock 请求）、G157 53/G6/G148/G149/G150/G154/G155 PASS；工具面仍 123、能力位 12；截图 `docs/evidence/g159/workbench-write-{approval,report}.png`；见 `docs/167` |
| G160 验收 | 团队写入人工接管：Workbench 团队页新增 `TeamApprovalBar`、`TeamApprovalStatus`、`TeamWriteApprove`、`TeamWriteReject`；有待批写入时显示角色/工具/调用 id，按钮以 `actor="user"` 调用 `llm_team_approve`，批准仍延后一帧，拒绝带中文原因；子代理新增 `last_approval_actor` 审计字段；G159 套件扩到 91 PASS（16 次 mock 请求，含真机 `pressed` 信号批准/拒绝与文件落盘断言）、G157 53/G6/G148/G149/G150/G154/G155 PASS；工具面仍 123、能力位 12；截图 `docs/evidence/g160/workbench-{human-approval,team-report}.png`；见 `docs/168` |
| G161 验收 | 专业游戏研发团队：新增 `godot-game-team` 预设，制作人 `orchestrator` + 系统策划/关卡策划/叙事策划/美术/音频/程序/测试 7 名成员；每个角色有中文标签、职责描述和工具白名单，`llm_team_spawn` 把职责写入子代理任务，只读子代理系统提示改为中文；G161 106 PASS（7 次 mock 请求、两批真实启动 7 名成员、4×2 团队卡片）、G6/G148/G149/G150/G154/G155/G157/G159 PASS；工具面仍 123、能力位 12、158 Python 文件；截图 `docs/evidence/g161/workbench-game-{team,report}.png`；见 `docs/169` |
| G162 验收 | 全权开发模式：新增 `--agent-full` 与 Workbench“全权”第四档；full 下 12/12 能力位、123/123 工具全部可见，`team_policy` 角色白名单在列表/执行两处跳过；父代理写跳过确认，子代理跳过写授权与逐次审批，`llm_team_spawn` 自动给成员 `write=true`；`engine.object` 危险类/单例/方法黑名单与 `engine.call` 的 `free/queue_free` 拒绝放行；G162 33 PASS（2 次 mock 请求：父代理无确认写文件、`engine.object` attach `OS` 并调用、子代理无审批落盘）、G161 106/G159 91/G157 53 PASS、123 tools / 12 capabilities / 159 Python 文件；见 `docs/170` 与 `docs/evidence/g162/` |
| G72 验收 | 原生 Workbench 写路径：`set_host_tier(read-only/write/danger/full)` 仅编辑器进程；LLM 遇 `confirmation_required` 进入 `waiting_approval`，批准带一次性 token 重试，拒绝/取消补齐 tool 消息；`tests/g72_approval.py` 20 项 0 失败（`%TEMP%\g72-approval-etf3g6q9\g72.log`，构建 `%TEMP%\v2-g73-build-7.log`）；见 `docs/77` |
| G73a 验收 | 原生 Workbench 会话持久化：project-scoped `ChatStore` 写 `user://agent_chats_<hash>.json`，消息清洗/尾组裁剪/内联图片剥离；`llm_chats/llm_new_chat/llm_select_chat` + `ChatSelect`；`tests/g73_chat.py` 两进程 27 项 0 失败（`%TEMP%\g73-chat-bhg9r0ox\g73-phase-*.log`）；G5/G6/G72 回归 PASS；见 `docs/78` |
| G73b 验收 | 上下文构建：`ContextBuilder` 按 user 回合分组、ASCII/非 ASCII 启发式估算、512..128000 预算、最新回合强制保留、Workbench `ContextToggle/ContextPanel`；修掉 `Array::clear()` 不触发 COW 导致回合被清空的缺陷；`tests/g74_plan.py` 紧预算/截断断言 PASS；G5/G6 回归 PASS；见 `docs/79` |
| G74 验收 | 计划-执行-验证：`PlanRunner` 只读 `TaskStore` 快照，`done/verifying/repairing` 四类 nudge、`max_repair_rounds` stop；`tests/g74_plan.py` PASS（task done、step done、verify prompt、plan card）；`tests/g75_cards.py` 回归 PASS；见 `docs/80` |
| G75 验收 | Workbench 卡片：`ChatPresentation` 纯投影，message/tool/approval/error/plan/note 卡，按 `tool_call_id` 合并，批准历史进 `llm_state.approvals`；`ChatCards/ChatRawToggle` + 兼容 `ChatLog`；`tests/g75_cards.py` PASS，G5/G6/G72/G73/G74 回归 PASS；见 `docs/81` |
| G76 验收 | 工具面补齐 27 个（工程/导出/插件、资源引用图与安全改名、导航/物理/环境/粒子、主题/本地化、测试与运行时性能、Git 读提交、GDScript 符号重命名），总数 67→94，能力位仍 12；`tests/g76_tools.py` 85 项 0 失败，覆盖 `export.preset/run`、真实创建项目启动、引用重写/移动回滚门、真实导航烘焙出多边形、物理/环境/粒子真写、主题保存回读、本地化真写、测试 pass/fail、多文件符号重命名、Git commit 与 `runtime.stats`；`tools/check.py` 94 tools / 12 capabilities / 90 Python files；见 `docs/82` |
| G77 验收 | 工具面收尾 4 个：`debug.state`（调试服务器/会话/断点/栈位置/错误计数）、`debug.control`（启停服务器、设置/清除断点、continue/next/step/out/break）、`runtime.profile`（游戏端点逐帧历史聚合，上限 240 帧）、`script.format`（GDScript 行尾空白/连续空行/末尾换行保守格式化，dry-run/确认/回滚）；总数 94→98，T1 38 / T2 40 / T3 20，editor 只读 38 / 写 76 / 危险 98；`tests/g76_tools.py` 扩到 103 项 0 失败；G1 83、G2 103、G3 187、G64 43、G65 69、C6 3/3 全过；`tools/check.py` 98 tools / 12 capabilities / 90 Python files；见 `docs/83` |
| G78 验收 | 引擎覆盖补齐：`project.input`（InputMap 动作/键鼠/手柄事件，写回 `project.godot`）、`project.autoload`（autoload 注册/删除/持久化）、`scene.query include_connections`（编辑场景持久信号 + PackedScene 连接图）、`physics.query action=ray`（2D/3D 射线，命中点/法线/collider/shape）、`navigation.query action=path`（2D/3D 烘焙图寻路，返回点列/到达判定）；总数 98→100，T1 38 / T2 42 / T3 20，editor 只读 38 / 写 78 / 危险 100；`tests/g76_tools.py` 扩到 140 项 0 失败；G1 83、G2 103、G3 187、G64 43、G65 69、C6 3/3 全过；`tools/check.py` 100 tools / 12 capabilities / 90 Python files；见 `docs/84` |
| G79 验收 | 窄口收尾：`physics.query action=point/shape/cast_motion`（2D/3D，`dimension=auto`）、`engine.object` 允许 `RenderingServer/PhysicsServer2D/3D/AudioServer/NavigationServer2D/3D` 只读绑定、`tileset.mutate`（建 TileSet/atlas/tile）、`mesh_library.mutate`（命名 item/mesh/transform）、`workspace.read mode=tree`（递归目录树）、`workspace.batch`（文件 copy/move/delete/mkdir，确认门）、`runtime.stats` 增加 XR/多人只读字段；总数 100→103，T1 38 / T2 45 / T3 20，editor 只读 38 / 写 81 / 危险 103；导航首查空路径改为 region 标脏后强制重建；`tests/g76_tools.py` 167 项 0 失败，G64 43/0、G65 75/0；导出仍受本机无模板限制；见 `docs/85` |
| G80 验收 | 网络/XR/导出/性能收尾：`runtime.multiplayer` state/host/join/close/rpc（ENet，Offline peer 兼容）、`runtime.xr` state/initialize/uninitialize/set_world_scale；`export.preset options` + `export.run` 真实 Windows 导出（no-agent 模板）；3D/2D 导航改为有界等待 NavRegion 异步 iteration；外部桥 `tools/list` / `agent/snapshot` 缓存 + `tools/list` IO 线程快路径、部分写立即续写。总数 103→105，T1 38 / T2 45 / T3 22，editor 只读 38 / 写 82 / 危险 105；G80 network 21/0、export 11/0、G76 167/0、G1 83/0、G2 103/0、G3 187/0、G64 43/0、G65 75/0、C6 3/3、G7 PASS；官方基准 p50 tools **1.44 ms**（多次 1.44–1.89 ms，约 4–5×）/ snapshot 6.97 ms / workspace 6.98 ms，流水线 20 条 tools/list 约 3.0k req/s，`G7_BENCH=PASS`；导出游戏不含 agent；见 `docs/86` |
| G81 验收 | 外部桥/导出收尾：`agent/snapshot` IO 线程结果缓存（非 snapshot 主线程请求即失效）、`tools/batch`（≤32 条，单条失败不终止整批）、`template_debug` 拆净 `EditorInterface`/`EditorUndoRedoManager`/`EditorExport*` 引用、导出游戏也启动外部桥。snapshot p50 **2.02 ms**（G80 6.97，约 3.4×），tools 1.84 ms，workspace 仍 7.02 ms；`tools/batch` 20 条/批，每调用 p50 **0.72 ms**、约 1.38k calls/s（`benchmarks/g81-batch.json`）。带 agent 模板 79,770,112 bytes；`tests/g81_export_agent.py` 14/0（preset、导出、游戏 initialize/tools/batch/engine.quit、日志 `G81_GAME_READY` + `AGENT_EXTERNAL_LISTENING`）；G80 export 11/0、network 21/0、G7 PASS、G76 167/0、G64 43/0、G65 75/0、G1 83/0、G2 103/0、G3 187/0、C6 3/3；见 `docs/87` |
| G82 验收 | 单条读与 snapshot 去重：`workspace.read` 纯文件读下沉 IO 线程（默认 session + `mode=file` + 无确认门），1 ms reader 可读唤醒，`CryptoCore::sha256` 直调；p50 **7.02 ms→0.85 ms**（多次 788–1,045 µs），p95 2.25 ms；`agent/snapshot` opt-in `dedupe=true`，默认形状不变，响应 **139,467→70,041 bytes**、dedupe p50 1.28 ms；`tests/g82_fast_read.py` 22/0、G7 PASS、G1 83、G2 103、G3 187、C6 3/3、G64 43、G65 75、G76 167、G80 network 21、G80 export 11、G81 export-agent 14；G82 模板 79,782,912 bytes；构建必须 `module_agenthost_enabled=no`；见 `docs/88` |
| G83/G84 验收 | 体感打磨：参数 `enum`/`description` 四端同源，非法 enum 回 `invalid_params`；`agent/snapshot` 默认 compact（142,008→71,310 bytes，`legacy=true` 兼容旧形状），`serverInfo.version=2.1.0`；grouped 状态机内部过渡经探针确认已可编辑；`scene.batch atomic=true` 两阶段提交，保存失败按原始字节回滚；`editor.view drag deterministic=true` 命中 3D 平移箭头后走既有 `translate`。G83 schema 20/0、G82 22/0、G7 PASS、G64 53/0、G55 22/0；`tools/check.py` OK；模板仍为 G82 产物；见 `docs/89` |
| G12 验收 | 外部桥改为 IO 线程收包/解析 + 主线程每帧约 4 ms 分发；`scene.mutate` 支持 `{op:"create", count:1..256, name_prefix:"..."}` 单 action 展开；`external/stats` 记录 parse/queue/dispatch/serialize/write。同机 100 节点 × 30 轮紧凑 create p50 10.85 ms / p99 12.73 ms，读分发 p99 8.06 ms，全部进入 20 ms 预算；p50 与 v1 同量级（create 1.07×）；`tests/g12_compact.py` 20 项 0 失败（`docs/17`，结果 `benchmarks/g12_results.json` / `g12_objects_results.json`） |
| G12 发布包 | `tools/package.py --with-exe` 生成 `dist/godot-agent-v2-<commit>.zip`（约 74.9 MB）；`--check --with-exe` 11 项 PASS；包内 G12 20 项、G11 44 项、G10/G9/G8/G7 均 PASS |
| G13 验收 | 外部桥写回改 `put_partial_data` + 待发字节队列，慢读不再阻塞 IO 线程；待发 8 MiB 上限、请求队列 1024、入站 4 MiB；第二客户端 `-32000 busy` 且不清第一个客户端队列；修正 `get_partial_data` 短读追加。真机 14 项 0 失败（`docs/18`，日志 `%TEMP%\g13-final2-g13_external_robust.out`）；G12 20、G11 44 同构建回归 |
| G13 发布包 | 提交后重建；`--check --with-exe` 11 项 PASS；包内 G13/G12/G11/G10/G9/G8/G7 复跑通过 |
| G14 验收 | 新增 `animation.query`（动画/轨道/关键帧读取）与 `animation.mutate`（create/set/track/key/delete 批量编辑，单 `UndoRedo` action）；`animation` 支持 `library/name`；节点日志路径修正为 `/root/<edited root>/...`；`tests/g14_animation.py` 66 项 0 失败（`%TEMP%\g14-animation-9.out`，构建 `%TEMP%\g14-build-4.log`）；G14 时 `tools/check.py` 30 工具 / 12 能力位 / 21 Python 文件；见 `docs/19` |
| G14 发布包 | `tools/package.py --with-exe` 生成 `dist/godot-agent-v2-<commit>.zip`（约 74.95 MB）；`--check --with-exe` 11 项 PASS；包内 G14 66、G13 14、G12 20、G11 44、G10/G9/G8/G7 均复跑通过 |
| G15 验收 | 新增 `tilemap.query/mutate` 与 `gridmap.query/mutate`，覆盖 TileMapLayer / legacy TileMap / GridMap 的 used cells、TileSet/MeshLibrary 摘要、`cell.set/erase`、`cells.fill`、`layer.clear`/`cells.clear`、`dry_run`、`base_version`、引用存在性校验与单 `UndoRedo` action；`tests/g15_tilemap.py` 113 项 0 失败（`%TEMP%\g15-tilemap-3.out`，构建 `%TEMP%\g15-build-5.log`）；`tools/check.py` 34 工具 / 12 能力位 / 22 Python 文件；同构建 G1 83、G2 103、G3 187、G11 44、C6 3/3 回归通过；见 `docs/20` |
| G15 发布包 | G15 提交后生成 `dist/godot-agent-v2-<commit>.zip`（约 75.0 MB）；`--check --with-exe` 11 项 PASS（34 工具）；包内 G15 113、G14 66、G13 14、G12 20、G11 44、G10/G9/G8/G7 均复跑通过 |
| G16 验收 | 新增 `audio.query/mutate/layout`，批量总线/效果器、dry-run、快照回滚、布局保存/加载确认门与 editor-only；`tests/g16_audio.py` 106 项 0 失败（`%TEMP%\g16-audio-2.out`，构建 `%TEMP%\g16-build-3.log`）；同构建 G1 83、G2 103、G3 187、G11 44、C6 3/3 回归通过；见 `docs/21` |
| G16 发布包 | 最终提交 `ea7f3b18eb91`；`dist/godot-agent-v2-ea7f3b18eb91.zip` 75,068,189 bytes，SHA-256 `B7D1EE080F67F6769D2EC6F1D978D73A64EF11ECA24E3B82FF2177099A1755E9`；`--check --with-exe` 11 项 PASS（37 工具）；包内 G16 106、G15 113、G14 66 均 0 失败 |
| G17 验收 | 新增 `material.query/mutate`：按 path/handle 读材质与 ShaderMaterial uniform；create/apply 批量 set/texture/shader，点号深层路径、shader 短参数名、影子整批校验、journal 回滚、保存确认门；路径加载改为复用已租约实例，create overwrite 替换句柄；外部桥 `confirm=true` 复用动态确认 token；`tests/g17_material.py` 112 项 0 失败（`%TEMP%\g17-material-11.out`，构建 `%TEMP%\g17-build-7.log`）；同构建 G1 83、G2 103、G3 187、G11 44、C6 3/3、G15 113、G16 106 回归通过；见 `docs/22` |
| G17 发布包 | 最终提交 `15fe847fc182`；`dist/godot-agent-v2-15fe847fc182.zip` 75,145,623 bytes，SHA-256 `FC0930DFCCDD428E0EC00285BB07522BEC7E013AF6041B05338243E324C536D6`；包内主程序 SHA-256 `AA941658F0787C0F0F16DA4327CB112364CC4E4E77B07929A82F639AD7E47008`；`--check --with-exe` 11 项 PASS（39 工具）；包内 G17 112、G16 106、G15 113、G14 66 均 0 失败 |
| G18 验收 | 新增 `logs.query`：进程内 2000 行环形日志、`info/warning/error` 三档、`since_seq` 排他游标、尾部截断与 `dropped` 计数；入环前清洗 ANSI CSI 与 C0 控制字符，修复外部 NDJSON 非法 JSON；编辑器 `editor.read` / T1 / editor-only，游戏进程不可见；`tests/g18_logs.py` 31 项 0 失败，连续 3 次稳定（`%TEMP%\g18-logs-3.out`、`%TEMP%\g18-logs-loop-{1,2,3}.out`，构建 `%TEMP%\g18-build-2.log`）；同构建 G1 83、G2 103、G3 187、G11 44、C6 3/3、G15 113、G16 106、G17 112 回归通过；见 `docs/23` |
| G18 发布包 | 功能提交 `0f3220b2e5c8`；`dist/godot-agent-v2-0f3220b2e5c8.zip` 75,175,365 bytes，SHA-256 `C2AA6B21F671689827B9D1FA028E74C58A8E3D8376509D7D16C72690F9070EC8`；包内主程序 SHA-256 `C6FB79CAA6B8ACF5471061E11C9FD3CC4D8B83A0943678E39A04AA62F42AADDA`；`--check --with-exe` 11 项 PASS（40 工具）；包内 G18 31、G17 112、G16 106、G15 113 均 0 失败；包内二进制测试用 `D:\godot-master\g18bin`（本机 `%TEMP%` 下 Godot console 包装器找不到同目录主程序，详见 `docs/23` §7） |
| G19 验收 | 新增 `script.run`（`editor.control` / T3 / editor-only，实例化 `res://` GDScript 并调用一个方法，收集本次日志）与 `logs.file`（`editor.read` / T1 / editor-only，读固定 `user://logs/godot.log` 末尾 8 MiB、可按子串过滤）；不新增能力位；`tests/g19_script.py` 38 项 0 失败，连续 3 次（`%TEMP%\g19-test-3.out`、`%TEMP%\g19-reg-g19_script-2.out`、`%TEMP%\g19-package-g19_script.out`，构建 `%TEMP%\g19-build-6.log`）；同构建 G1 83、G2 103、G3 187、G11 44、C6 3/3、G15 113、G16 106、G17 112、G18 31 回归通过；见 `docs/24` |
| G19 发布包 | 功能提交 `040953a62116`；`dist/godot-agent-v2-040953a62116.zip` 75,192,023 bytes，SHA-256 `904C0966F61E559CF452A2401E265372127FC7CF95A8340A377400F30FCB8BF5`；包内主程序 SHA-256 `60321B4670DDD68B90275B944845012FC4B4C0C81173DD1F3755CBD8AE0F9491`；`--check --with-exe` 11 项 PASS（42 工具，276 entries）；包内 G19 38、G18 31、G17 112 均 0 失败；包内二进制用 `D:\godot-master\g19bin` |
| G20 验收 | 新增 `engine.classdb`（`editor.read` / T1 / editor-only，类列表/过滤/可实例化过滤/描述方法属性信号常量）与 `engine.call`（`editor.control` / T3 / editor-only / `dry_run`，一次性实例化、可选设属性、调用一个方法、JSON 安全返回值，拒绝 `free/queue_free`）；不新增能力位；不引入持久对象句柄；`tests/g20_engine.py` 50 项 0 失败（`%TEMP%\g20-test-4.out`，构建 `%TEMP%\g20-build-4.log`）；同构建 G1 83、G2 103、G3 187、C6 3/3、G11 44、G15 113、G16 106、G17 112、G18 31、G19 38 回归通过；见 `docs/25` |
| G20 发布包 | 文档提交 `633f1cdc846b`；`dist/godot-agent-v2-633f1cdc846b.zip` 75,230,663 bytes，SHA-256 `44028E7F6B77A6F6B2EA5C75FF7875ED585639009C8FC9841839C242ADBC35AD`；包内主程序 SHA-256 `F989AD5A4FC197E243C93AE590593097CEA84E6C11A9D0EE11AE78C3BE595AA2`；`--check --with-exe` 11 项 PASS（44 工具，282 entries）；包内 G20 50、G18 31、G19 38 均 0 失败；包内二进制用 `D:\godot-master\g20bin` |
| G21 验收 | 新增 `editor.ui_query`（`editor.read` / T1 / editor-only，UI 树查询、可见性/文本/矩形/菜单项/对话框内容）与 `editor.ui_edit`（`editor.control` / T2 / `dry_run`，set_text/select/focus）、`editor.ui_act`（`editor.control` / T3 / `dry_run`，press/menu/dialog）；不新增能力位；不进 `UndoRedo`；`FileDialog` accept 被拒绝；`tests/g21_editor_ui.py` 56 项 0 失败（`%TEMP%\g21-test-4.out`，构建 `%TEMP%\g21-build-5.log`）；同构建 G1 83、G2 103、G3 187、C6 3/3、G11 44、G15 113、G16 106、G17 112、G18 31、G19 38、G20 50 回归通过；见 `docs/26` |
| G21 打包 | 按用户要求**不生成里程碑包**；打包冻结，剩余能力域完成并统一验收后再打最终包 |
| G22 验收 | 新增 `animation.playback`（`scene.write` / T2 / editor-only / `dry_run`）：`action=play/seek/stop/queue`，`position_ms` 整数毫秒、`keep_state`、`clear`；不写 `UndoRedo`、不改 `scene_version`；`stop(keep_state=true)` 回 `position_before/current_before` 与实际 `position=0`；`tests/g22_animation_playback.py` 33 项 0 失败（`%TEMP%\g22-test-5.out`，构建 `%TEMP%\g22-build-3.log`）；同构建 G1 83、G2 103、G3 187、G11 44、G14 66、G15 113、G16 106、G17 112、G18 31、G19 38、G20 50、G21 56 回归通过；见 `docs/27` |
| G22 打包 | 按用户要求**不生成里程碑包**；打包冻结，剩余能力域完成并统一验收后再打最终包 |
| G23 验收 | 新增 `engine.object`（`editor.control` / T3 / editor-only / `dry_run`）：`action=create/get/set/call/release/list`，会话级游离对象句柄、普通 `Object` 由 store 销毁、`RefCounted` 强引用保活、256 上限、句柄不复用、释放后 `stale_handle`；`set` 整批校验后写，`dry_run` 覆盖 create/set/call/release；拒绝全局单例/进程级类与 `free/queue_free/add_child/reparent` 等生命周期方法；`engine.call` 保留为一次性快捷入口；`tests/g23_engine_object.py` 57 项 0 失败（`%TEMP%\g23c-g23.out`，构建 `%TEMP%\g23-build-6.log`）；同构建 G1 83、G2 103、G3 187、C6 3/3、G11 44、G14 66、G15 113、G16 106、G17 112、G18 31、G19 38、G20 51、G21 56、G22 33 回归通过；见 `docs/28` |
| G23 打包 | 按用户要求**不生成里程碑包**；打包冻结，剩余能力域完成并统一验收后再打最终包 |
| G24 验收 | 不新增工具，扩展现有 `audio.query` / `audio.mutate`：`include_parameters` 回读效果器 bool/int/float/string 参数（`PropertyInfo` 类型与 range 校验，`or_less`/`or_greater` 不强制边界）；`bus.set send` 做存在性/自环/Master/反馈环校验，删除被 send 总线回 `conflict`+`senders`；`effect.add/effect.set properties` 走影子模型整批校验、布局快照回滚与写入回读；`tests/g24_audio_effects.py` 79 项 0 失败（`%TEMP%\g24d-audio.out`，构建 `%TEMP%\g24-build-8.log`）；同构建 G1 83、G2 103、G3 187、G16 106 回归通过；见 `docs/29` |
| G24 打包 | 按用户要求**不生成里程碑包**；打包冻结，剩余能力域完成并统一验收后再打最终包 |
| G25 验收 | 新增 `animation.tree_query`（T1）与 `animation.tree`（T2）：读根 `AnimationNodeStateMachine` 的 states/transitions/playback 与可选 primitive 参数；`set` 改 active/参数，`start/travel/next/stop` 控制 `AnimationNodeStateMachinePlayback`；短条件名唯一解析、参数类型/range 校验、写入回读与回滚；控制要求 active，`dry_run` 不改状态，不写 `UndoRedo`/不改 `scene_version`；`tests/g25_animation_tree.py` 55 项 0 失败（`%TEMP%\g25-test-2.out`，构建 `%TEMP%\g25-build-2.log`）；同构建 G1 83、G2 103、G3 187、G11 44、G14 66、G15 113、G16 106、G17 112、G18 31、G19 38、G20 51、G21 56、G22 33、G23 57、G24 79 回归通过；见 `docs/30` |
| G25 打包 | 按用户要求**不生成里程碑包**；打包冻结，剩余能力域完成并统一验收后再打最终包 |
| G26 验收 | 新增 `animation.tree_graph`（`scene.write` / T2 / editor-only / `dry_run`）：`state.add/remove/set` 与 `transition.add/remove/set`；`state.add` 校验动画名与保留节点，`transition.add` 校验端点；`xfade_ms` 整数转 `xfade_time` 秒；副本校验 + `set_tree_root`/`set_active` 单 action 撤销；`tests/g26_animation_tree_graph.py` 65 项 0 失败（`%TEMP%\g26-test-5.out`，VS 2026 14.52 全量重建 `%TEMP%\g26-build-5.log`，20m12s）；同构建 G1 83、G2 103、G3 187、G11 44、G14 66、G15 113、G16 106、G17 112、G18 31、G19 38、G20 51、G21 56、G22 33、G23 57、G24 79、G25 55 回归通过；见 `docs/31` |
| G26 打包 | 按用户要求**不生成里程碑包**；打包冻结，剩余能力域完成并统一验收后再打最终包。**构建环境已恢复**：VS 2026 Enterprise（MSVC 14.52）+ Windows SDK 10.0.26100，`bin\godot.windows.editor.x86_64.exe` 已全量重建可用。 |
| G27 验收 | 不新增工具；`animation.mutate` 的 `track.add type=audio` 允许空 path，`track.add/update` 支持 `use_blend`；`key.insert/update` 接受 `{stream,start_offset,end_offset}`，stream 走 `ResourceLoader` 且必须是 `AudioStream`；`animation.query` 返回 `use_blend` 与结构化 audio key；缺失/非 AudioStream/负 offset/反向 offset 均 `invalid_params`；`tests/g27_animation_audio.py` 36 项 0 失败（`%TEMP%\g27-test-4.out`，`%TEMP%\g27-build-2.log`），G14 同构建 66/0（`%TEMP%\g27-g14.out`）；见 `docs/32` |
| G27 打包 | 按用户要求**不生成里程碑包**；打包冻结，剩余能力域完成并统一验收后再打最终包 |
| G28 验收 | 新增 `audio.playback`（`scene.write` / T2 / editor-only / `dry_run`）：`play/seek/stop`，`position_ms` 0..86400000，`seek` 必须显式给位置；`audio.query include_players=true` 返回编辑场景内最多 128 个 `AudioStreamPlayer` / `2D` / `3D` 快照；播放不写 `UndoRedo`、不改 `scene_version`；`tests/g28_audio_playback.py` 51 项 0 失败（`%TEMP%\g28-test-3.out`，`%TEMP%\g28-build-3.log`）；同构建 G1 83、G2 103、G3 187、G16 106、G24 79 回归通过；见 `docs/33` |
| G28 打包 | 按用户要求**不生成里程碑包**；打包冻结，剩余能力域完成并统一验收后再打最终包 |
| G29 验收 | 不新增工具；`audio.mutate` 增加 `effect.move`，`bus/effect/to` 必填，`to` 是移除后的最终下标，`to == effect` 为 no-op；`AudioServer` 无 `move_bus_effect`，实现为读 `is_bus_effect_enabled` → `remove_bus_effect` → `add_bus_effect(..., to)` → `set_bus_effect_enabled`；影子模型按顺序校验，批量失败不写 live；`tests/g29_audio_effect_order.py` 27 项 0 失败（`%TEMP%\g29-test-1.out`，`%TEMP%\g29-build-1.log`）；同构建 G16 106、G28 51 回归通过；见 `docs/34` |
| G29 打包 | 同 G28，不生成里程碑包 |
| G30 验收 | 不新增工具；`animation.tree_graph` 的 `transition.set` 增加可选 `from`/`to`，必须成对、端点存在、重复端点 `conflict`；换端点保留 transition 字段与原索引；`tests/g30_animation_transition_endpoints.py` 26 项 0 失败（54 工具二进制，`%TEMP%\g32-g30.out`）；G25 55、G26 65 同构建回归通过；见 `docs/35` |
| G31 验收 | 不新增工具；`tilemap.mutate` 增加 `cells.random_fill`，支持 `rect`、1..64 tile 池、`probability`、`seed`、`alternative_tile` 与 `source_id=-1` 随机擦除；同 seed 确定性；`tests/g31_tilemap_random_fill.py` 35 项 0 失败（54 工具二进制，`%TEMP%\g32-g31.out`）；G15 113 同构建回归通过；见 `docs/35` |
| G32 验收 | 新增 `logs.clear`（T2 / `editor.control` / editor-only / dry-run）；清空内存 2000 行环但不重置 `next_seq`，旧 `since_seq` 游标不重读；dry-run 返回 `would_clear` 且不改 live 缓冲；`tests/g32_log_clear.py` 21 项 0 失败（`%TEMP%\g32-test-3.out`，构建 `%TEMP%\g32-build-2.log`）；G18 31、G1 83、G2 103、G3 187、G30 26、G31 35 同构建回归通过；见 `docs/36` |
| G33 验收 | 不新增工具；`gridmap.mutate` 增加 `cells.random_fill`，`min`/`max` 闭区间、体积 <=4096、`items` 1..64、`orientation` 0..23、`probability`、`seed`、`item=-1` 随机擦除；同 seed 确定性；`tests/g33_gridmap_random_fill.py` 29 项 0 失败（`%TEMP%\g33-test-3.out`，构建 `%TEMP%\g33-build-2.log`）；G15 113、G32 21 同构建回归通过；见 `docs/37` |
| G34 验收 | 新增 `engine.quit`（`runtime.control` / T3 / 编辑器与游戏进程 / `dry_run` / `requires_confirmation`）：`exit_code` 0..255；dry-run 报 `would_quit` 且不退出；未确认返回 `confirmation_required`；确认后 `SceneTree::quit`，退出回包不保证送达；`tests/g34_engine_quit.py` 16 项 0 失败（`%TEMP%\g34-test-1.out`，构建 `%TEMP%\g34-build.log`）；G1 83、G2 103、G3 187、C6 游戏危险档 25 工具、G20 51、G15 113、G33 29、G11 44 回归通过；见 `docs/38` |
| G35 验收 | 不新增工具；`tilemap.mutate` 的每个 operation 可带 `layer`，一次调用混排 legacy `TileMap` 的 0/1/2 三层，整批一个 `UndoRedo` action；越界 layer 整批 `invalid_params` 不写 live；dry-run 不碰任何层；`tests/g35_tilemap_layers.py` 28 项 0 失败（`%TEMP%\g35-test-3.out`）；G15 113、G34 16 同构建回归通过；跨 `TileMapLayer`/`GridMap` 节点批量仍缺；见 `docs/39` |
| G36 验收 | 新增 `engine.settings`（`editor.control` / T3 / editor-only / dry-run / 确认门）：`get/list/set`，`value_type` string/int/float/bool/json，`list` 只回 EDITOR/STORAGE 可见键，`set` 写 `ProjectSettings` 并可选 `save()`；真机 27 项 0 失败（`%TEMP%\g36-test-1.out`）；G15 113、G33 29、G34 16、G35 28 同构建回归通过；见 `docs/40` |
| G37 验收 | 任务持久化：`TaskStore` 写 `user://agent_tasks.json`，`task.plan/record_tool_result/verify/release_session` 落盘，`task.status` 显式 `task_id` 可跨会话恢复，`release_session` 不再删任务；真机 10 项 0 失败（`%TEMP%\g37-test-1.out`）；见 `docs/41` |
| G38 验收 | 新增 `editor.view`（`editor.control` / T2 / editor-only / dry-run）：主屏幕切换、2D/3D 工具模式、3D 吸附、3D 视口相机位置/旋转/距离/正交与 focus；真机 28 项 0 失败（`%TEMP%\g38-test-1.out`）；见 `docs/42` |
| G39 验收 | 不新增工具；`animation.tree_graph` 增加 `machine_path`/`kind` 编辑嵌套状态机，`animation.tree_query/tree` 参数扩展到 Vector2/Vector3/Color/NodePath/Array/Dictionary；真机嵌套 17/0（`%TEMP%\g39-test-2.out`）、参数 9/0（`%TEMP%\g39-test-3.out`）；见 `docs/43` |
| G40 验收 | 新增 `resource.import_settings`（`resource.write` / T2 / editor-only / dry-run）：`get` 读 `.import` 的 importer/params，`set` 按导入器 `get_import_options()` 校验选项名与类型，合并后 `reimport_file_with_custom_parameters()`；`reimport=false` 只写 `.import`；真机 24 项 0 失败（`%TEMP%\g40-test-4.out`）；G36 27、G38 28 同构建回归通过；见 `docs/44` |
| G28–G35 打包 | 同 G28，不生成里程碑包；G20 包保留为最后一次里程碑产物 |
| G11 验收 | 同机 100 节点 × 30 轮：引擎自报 create 3 vs 4 ms、undo 1 vs 2 ms；客户端 create/redo 约 2×、undo 0.45×；v2 读分发 p99 57 ms 超 20 ms 预算。50 节点计划→材质→保存→undo/redo→证据验收 44 项 PASS；修掉外部参数数字未归一化。结论 G12 先修批量路径/尾部（`docs/16`，日志 `%TEMP%\g11-workflow-1.out`、`%TEMP%\g11-native-final4.out`） |
| G10 验收 | 新增 `task.verify`：`passed=true` 必须引用本任务步骤里成功工具调用的 `call_id`，全部验收通过才从 `verifying` 进入 `done`；52 项真机 0 失败（`%TEMP%\g10-task-verify-h0304ao4\g10.log`）；G1 83、G2 103、G3 187、G3b 102、G4 26、G6 26、G8 50、G9 43、C6 3/3 同构建通过；见 `docs/15` |
| G9 验收 | Workbench 五 Tab（新增 Tasks）；`task.plan` 步骤支持 `match` 顶层参数子集，回填按工具名 + 参数匹配并写入实际 `args_digest`；真机 43 项 0 失败；G1 83、G2 103、G3 187、G4/G5/G6/G7/G8 PASS、C6 3/3；见 `docs/13` |
| G8 验收 | `editor.open/selection/undo` + `task.plan/status`；真机 50 项 0 失败（`%TEMP%\g8-editor-task-6.out`）；同构建 G1 83、G2 103、G3 187、G4 26、G5/G6/G7 PASS、C6 3/3；见 `docs/12` |
| G8 发布包 | `tools/package.py --with-exe` 重建 `dist/godot-agent-v2-<commit>.zip`；`--check --with-exe` 11 项 PASS（G8 时 27 工具）；包内二进制从用户目录复跑 G8 50 项与 G7 PASS |
| G9 发布包 | `tools/package.py --with-exe` 生成 `dist/godot-agent-v2-<commit>.zip`；`--check --with-exe` 11 项 PASS（G9 时 27 工具）；包内二进制复跑 G9 43 项、G8 50 项与 G7 PASS |
| G10 发布包 | `tools/package.py --with-exe` 生成 `dist/godot-agent-v2-<commit>.zip`；`--check --with-exe` 11 项 PASS（28 工具）；包内二进制复跑 G10 52 项、G9 43 项与 G8 50 项 |
| G11 发布包 | `tools/package.py --with-exe` 生成 `dist/godot-agent-v2-<commit>.zip`（约 74.8 MB）；`--check --with-exe` 11 项 PASS；包内二进制复跑 G11 44 项、G10 52 项、G9 43 项、G8 50 项与 G7 PASS |
| G7 验收 | `127.0.0.1` NDJSON JSON-RPC 外部桥；握手/工具发现/读/写确认/坏 JSON/快照/重连 10 组断言 PASS，发布包内主程序复跑也 PASS；`b1_external` p95 ≤8.31 ms；`package.py --check --with-exe` 11 项 PASS；见 `docs/11` |
| G6 验收 | 五 Tab 原生 Workbench（G9 增加 Tasks，G72 批准栏，G73 会话选择器）；Chat 由真实输入框驱动流式、Problems 扫 128 个 `.gd` 并回读脚本确认跳转、Diff 预览/拒绝/接受；29 项 PASS（`%TEMP%\g6-workbench-1216dk1e\g6.log`），G0 10/10、G5 回归 PASS |
| G4 验收 | `runtime.input/time/step/command` + 游戏命令桥；游戏端点 22 项、编辑器全链路 15 项真机；C6 危险档 19 工具 3/3；见 `docs/08` |
| G5 验收 | 非阻塞 HTTPS/SSE + 工具循环 + 24 条上下文裁剪 + 瞬时失败单次重试；10 任务 × 5 断言 + 重试共 52 项 PASS（本地 mock SSE，`%TEMP%\g5-llm-zy8zkhs7\g5.log`）；真实模型凭据未注入，见 `docs/09` |
| G0 实现 | `engine/modules/agent/` C++ 模块、原生 `AgentDock`、G0 的 5 个产品工具、runtime 进程管理、编辑器插件探针、Python 验收驱动 |
| G0 验收 | **2026-12-01 收口轮 10/10 通过**：1 MB create patch p50 `16.044 / 19.583 / 19.597 ms`（门限 30）；1000 节点热查询 p50 `3.330 / 4.603 / 3.567 ms`、p99 `4.879 / 6.273 / 4.925 ms`；dispatch p99 `31–48 µs`、RTT p99 `16.5–18.1 ms`；无头截图 `unsupported`；120 帧空闲 p50=1 µs、max=4 µs。日志 `%TEMP%\g0-final-10.out`。同机负载 48–100%（8 个 `worldctl`），调度尖峰窗口仍会偶发单项超门限，验收以连续 3 轮全绿为准 |
| G1 实现 | 会话、12 能力位、`requires[]`、确认门 token、取消、软超时、写串行、512 条审计；G1 当时 5 个产品工具 |
| G1 验收 | L1 原生单测 5 组/108 断言；L2 假服务端 32 条；L3 真机 79 条连续 3 次 0 失败；G19 工具面下按 44/20/35/44 重新通过（83/0） |
| G2 实现 | `workspace.apply_patch` 支持 update/delete、`base_hashes`、批量原子性、幂等重放、W6 回滚；`sha256_hex` 修复为固定 64 位；新增 `workspace.search` 的 text/regex/symbol、include/exclude、上下文、游标分页；`workspace.diagnostics` 接入 `GDScriptAnalyzer`；`workspace.symbols` 用 `GDScriptParser` AST 做只读符号索引、过滤、分页与 `mtime + size` 缓存；`git.checkpoint/restore` 用临时 index + 独立 ref 快照 agent 改过的路径 |
| G2 验收 | patch 44 项 + search 13 项 + diagnostics 10 项 + CodeService 19 项 + Git 17 项，合计 103 项连续 3 次 0 失败（含 W6/W9 与符号缓存）；G1 L2 32 / L3 83；G0 2026-12-01 连续 3 轮 10/10 |
| C6 验收 | 无 `--editor` 游戏进程三档：只读 12 / 写档 17 / 危险 24 个产品工具（G19 后，`logs.query`/`logs.file`/`script.run` 都 editor-only，不增加游戏面），每档 20 项断言，连续 3 次 3/3；`editor.*` 为零、`scene.query` 无 `scene_path` 返回 `unsupported`、不崩溃；真窗口危险档一次通过（`tests/c6_game.py`，见 `docs/05` §5.1） |
| G3a 实现 | `scene.mutate`：create/delete/set/reparent/connect/group、`create` 支持 `type | scene_path` 实例化与 `groups`、dry-run、批量预校验、单 `EditorUndoRedoManager` action、重名 warning、删除子树统计、`editor_only`；批量 delete 动态确认门（2 个 delete 操作或 10 个节点触发 `confirmation_required`，host 按 session+tool+args 摘要签发一次性 token）；`scene.open`：打开/重载 `.tscn/.scn`、未保存冲突；`scene.save`：保存/save-as、确认门、覆盖与只读保护、失败恢复原字节；`scene.query` 返回真实 `scene_path`、节点 `groups`、实例根 `scene_file_path`、`include_handles` 节点句柄与 `scene_version`；`SceneNodeStore` 节点租约（ObjectID + 场景根 ObjectID、不持强引用、会话释放、4096 上限）；`scene.mutate` 支持 `handle` / `parent_handle`、独立 `stale_handle`、`base_version` 乐观并发（`AgentHost` 按 `UndoRedo` 历史对象隔离维护版本，`version_changed` 只推进对应场景）与信号 `connect`（参数个数/默认参数/Variant 类型/Object 继承校验，持久化 flags、Undo 断开/redo 恢复） |
| G3a 验收 | `tests/g3_smoke.py` 真机 187 项断言 0 失败（含句柄复用、跨会话未知句柄、删子树/场景切换 stale、reparent/undo 不失效、版本增长/冲突/undo 后冲突/跨场景隔离、信号连接/重复拒绝/签名拒绝/默认参数/Object 兼容/undo/redo/持久化、组创建/增删/undo/redo/保存重开、PackedScene 实例化/属性/边界/undo/redo、批量 delete 确认门/token 单次/undo 后新 action 不回收节点、预生成 4200 节点场景的 4096 句柄上限与 `too_large`）；100 节点批量创建一次 undo 全回退、redo 恢复；dry-run 不改场景；批量失败无部分节点；reparent 后 owner 保持；open/save/save-as/只读/覆盖保护全通过；同一普通构建上 G1 83、G2 103、G3b 102、C6 3/3 全部 0 失败 |
| G2 契约 | `specs/capabilities.toml` + `specs/tools/*.toml` 为单一来源；`tools/gen-tool-specs.py` 生成 `register_tools.cpp`；`tools/check.py` 无引擎门通过（G64 后 62 工具 / 12 能力位 / 72 个 Python 文件） |
| G55 验收 | `editor.view action="translate"` 用 `axis` + `translate_distance` 沿 3D gizmo 世界轴位移单选 `Node3D`：按 Godot `gizmo_scale` 公式算箭头抓取球，投影后注入 press→4 motion→release，临时切 `move` 并恢复原工具模式；返回 `before/after/delta`，dry-run 不改节点；`editor.undo(agent_only=false)` 可回退；headless 17/0、真窗口 17/0（`docs/59`，日志 `%TEMP%\g55-test-headless-7.out` / `g55-test-headful-4.out`）；G49–G54、G38、G53、G1、G2 同构建回归通过 |
| G56 验收 | `editor.view action="scale"` 用 `axis` + `scale_factor` 沿 3D gizmo 轴缩放单选 `Node3D`：按 `GIZMO_SCALE_OFFSET` 算抓取球，轴位移按 `scale_factor - 1` 换算，注入 press→4 motion→release，临时切 `scale` 并恢复原工具模式；返回 `scale_before/scale_after/delta`，dry-run 不改节点；`editor.undo(agent_only=false)` 可回退；headless 20/0、真窗口 20/0（`docs/60`，日志 `%TEMP%\g56-test-headless-2.out` / `g56-test-headful-2.out`）；G55、G54、G38、G49 同构建回归通过 |
| G57 验收 | `editor.view action="rotate"` 用 `axis` + `rotation_degrees` 绕 3D gizmo 当前轴旋转单选 `Node3D`：直接改全局基并提交 `UndoRedo Rotate`，返回 `rotation_before/rotation_after/angle_delta`，dry-run 不改节点；`editor.undo(agent_only=false)` 可回退；headless 22/0、真窗口 22/0（`docs/61`，日志 `%TEMP%\g57-test-headless-1.out` / `g57-test-headful-1.out`）；G55、G56、G54、G38、G49 同构建回归通过 |
| G58 验收 | `editor.view translate/scale` 的 `axis` 增加 `xy/xz/yz`：取 gizmo 平面两轴 `u/v`，位移沿 `(u+v).normalized()` 加 `translate_distance`、缩放把局部两轴 scale 乘 `scale_factor`，各提交 `UndoRedo Translate/Scale`，返回 `plane/direct` 与 `before/after/delta`（位移全局 origin、缩放局部 scale），dry-run 不改节点；`editor.undo(agent_only=false)` 可回退；headless 24/0、真窗口 24/0（`docs/62`，日志 `%TEMP%\g58-test-headless-1.out` / `g58-test-headful-1.out`）；G55、G56、G57 同构建回归 17/20/22 全绿 |
| G59 验收 | `editor.view translate/scale/rotate` 支持多选 `Node3D`：按 `get_top_selected_node_list()` 收集顶层节点，单选单轴仍走 G55/G56 手柄注入，其余直接变换；多选旋转绕 gizmo `pivot`，三种 action 各用一个 `UndoRedo` 覆盖全部节点，返回 `count/multi/nodes` 与逐节点前后值；dry-run 不改节点；`editor.undo(agent_only=false)` 可回退；headless 26/0、真窗口 26/0（`docs/63`，日志 `%TEMP%\g59-test-headless-3.out` / `g59-test-headful-2.out`）；G55 17、G56 20、G57 22、G58 24、G38 28、G49 15 同构建回归全绿 |
| G60 验收 | `editor.view click/select_box` 新增 `additive`：click 记录顶层选择 `ObjectID`，普通点击后把仍存活的原节点补回；select_box 跳过清空并给注入事件带 Shift，让 2D/3D 视口自身追加；返回 `additive/retained_count`，dry-run 不改选择；headless 36/0、真窗口 36/0（`docs/64`，日志 `%TEMP%\g60-test-headless-7.out` / `g60-test-headful-2.out`）；G38 28、G49 15、G51 16、G55 17、G56 20、G57 22、G58 24、G59 26 同构建回归全绿 |
| G61 验收 | `editor.view` 新增 `lock/unlock/group/ungroup`：按当前 2D/3D 编辑器 dock 内的 `EditorSettings` 快捷键按钮触发 Godot 原生选择命令，`state.selection` 回读 `path/type/locked/grouped`；已处于目标状态短路，空选择 `precondition_failed/no_selection`，dry-run 不改元数据；2D `tool_mode` 补 `edit_pivot/list_select`；headless 43/0、真窗口 43/0（`docs/65`，日志 `%TEMP%\g61-test-headless-2.out` / `g61-test-headful-2.out`）；G38 28、G49 15、G51 16、G55 17、G56 20、G57 22、G58 24、G59 26、G60 36 同构建回归全绿 |
| G62 验收 | `resource.import` 新增 `all=true` 全工程扫描：递归 `EditorFileSystemDirectory`，用 `ResourceFormatImporter` 过滤真正可导入的源文件（跳过 `.tscn/.log/.txt`），`limit` 1–20000、默认 2000；扫描中返回 `precondition_failed` 而不是空结果；dry-run 返回 `count/would_reimport/limit_reached`，live 总是异步并返回 `task_id/count/preview`，`count==0` 不登记任务，≥8 文件仍走确认门；队列新增 compact 状态（只回前 20 条路径）以支持大工程；headless 23/0、真窗口 23/0（`docs/66`，日志 `%TEMP%\g62-test-headless-6.out` / `g62-test-headful-6.out`，构建 `%TEMP%\g62-build-6.log`）；G40 24、G3b 102、G2 103、G1 32、G11 44 同构建回归全绿 |
| G63 验收 | `editor.view tool_mode` 在 3D 下新增 `list_select`：按 `EditorIconManager` 的 `ListSelect` 图标在 `Node3DEditor` 子树找工具栏按钮并 `emit_signal("pressed")`，由原生 `_menu_item_pressed(MENU_TOOL_LIST_SELECT)` 设置 `tool_mode/按钮/gizmo`；文本 accessibility name 与 tooltip 仅作回退；`supported` 补 `list_select`，dry-run 不改模式；headless 16/0、真窗口 16/0（`docs/67`，日志 `%TEMP%\g63-test-headless-3.out` / `g63-test-headful-1.out`，构建 `%TEMP%\g63-build-3.log`）；G38 28、G60 36、G61 43、G62 23 同构建回归全绿 |
| G64 验收 | 十四项能力：AnimationTree `Object` 参数与播放中编辑、`machine.set` 状态机类型；`AudioEffectAgentDSP` 与 `AudioEffectAgentSendGain` 逐 send 增益；材质离屏预览（base64 PNG）；`editor.view drag space=3d`；`scene.batch` 跨场景 TileMap/GridMap；`logs.file paths/scan` 多文件聚合；事件 JSONL 持久回放与 `task` 前缀过滤；任务 `queued/progress/finished` 事件；任务归档 ZSTD/加密与目录锁；`engine.relaunch`；`engine.render`。工具面 62；headless 43/0、真窗口 44/0（`docs/68`，日志 `%TEMP%\g64-test-6.out` / `g64-test-headful-5.out`，构建 `%TEMP%\g64-build-16.log`）；G1 83、G2 103、G3 187、G19 38、G25 55、G28 51、G17 112、G18 31、G37 10、G43 15、G47 34、G63 16、G15 113、G20 51、G36 27、G45 30 同构建回归全绿 |
| G65 验收 | `engine.object` 扩展为统一对象层：新增 `attach`（node 编辑场景根内 / resource `res://` / singleton editor-only）与 `inspect`（类、继承、instance_id、脚本、属性、方法、信号）；原有 get/set/call/release/list 对同一句柄生效；`handle_objects` 默认把返回 Object 自动接入句柄（单次≤64）；attached 写/非只读调用走动态确认门，确认后回 `raw=true`、`undo_recorded=false`；借入对象 release 保留，Node/单例用 ObjectID stale 校验，RefCounted 强 Ref 保活；工具仍 62；真机 69/0（`%TEMP%\g65-test-8.out`，构建 `%TEMP%\g65-build-6.log`）；G23 57/0（`%TEMP%\g65-g23-3.out`）；同构建 G1 L2 32/0、G1 L3 83/0、G2 103/0、G3 187/0、G20 51/0、G64 43/0；见 `docs/69`。编辑器内自定义脚本方法需 `@tool`，非 `@tool` 脚本回 `script_instance=false` 与原因 |
| G65 边界 | 非 `@tool` 脚本在编辑器内无 `script_instance`；非 `@export` 变量不进属性表；attached raw 写/调用不进撤销栈、不改 `scene_version`；只读判定是前缀启发式，自定义 getter 可能多一次确认；自动句柄单次≤64、句柄表≤256；一次一个对象，不做批量；`engine.object` editor-only，不覆盖游戏进程对象；不提供 `free` 语义 |
| G66 验收 | `runtime.object` 游戏进程对象层：`tree/attach/inspect/get/set/call/release/list`；`runtime.command` 增加 `action=list/describe`；`runtime.input` 增加 `kind=key/mouse_button/mouse_motion/mouse_wheel`；游戏 raw 写/非只读调用走动态确认门，回 `raw=true`、`undo_recorded=false`；直接端点 60/0、真实工具层 19/0（`%TEMP%\g66-test-6.out` / `%TEMP%\g66-tool-5.out`，构建 `%TEMP%\g66-build-6.log`）；同构建 G1 83、G2 103、G3 187、C6 3/3、G4 PASS、G23 57、G65 69 回归全绿；工具面 63；见 `docs/70` |
| G66 边界 | `runtime.object` editor-only，只覆盖游戏端点；不覆盖 OS 级全局输入、窗口外点击、进程内存；`runtime.input` 只发 Godot 事件，游戏是否消费必须回读状态；游戏 raw 写/调用不进撤销栈、不改 `scene_version`；自动句柄单次≤64、store≤256；一次一个对象；`runtime.command` 只列 `AgentHost.register_command` 注册项，脚本方法不是命令；启动游戏后须等 `runtime.run query status=="ready"` |
| G67 验收 | `runtime.ui` 实时 Control 查询（path/name/text/type/visible/depth/limit）与精确路径点击；`runtime.input kind=drag` 一次完成 approach→press→steps 线性 motion→release；hidden/disabled/ignore/zero_size/subviewport/outside-viewport 拒绝、dry-run、headless hover 补丁；直接端点 headless 43/0、真窗口 43/0、真实工具层 17/0（`%TEMP%\g67-direct-8.out` / `%TEMP%\g67-direct-headful-2.out` / `%TEMP%\g67-tool-4.out`，构建 `%TEMP%\g67-build-7.log`）；同构建 G1 83、G2 103、G3 187、G4 PASS、G23 57、G65 69、G66 直接 60/工具 19、C6 3/3 回归全绿；工具面 64；见 `docs/71` |
| G67 边界 | 只支持根视口 `Control`（G70 起 SubViewport 也可）；不做遮挡检测，点击成功不等于业务成功；G67 时不做 3D 物理拾取/`SubViewport`/OS 级输入；headless 根视口可能只有 2×2，需跳过 outside-viewport 并补 `notify_mouse_entered` + `NOTIFICATION_MOUSE_ENTER`；拖拽需临时关闭 `Input::use_accumulated_input`，否则 motion 会被合并；目标键已按下时回 `precondition_failed` |
| G68 验收 | `runtime.capture` 每次刷新根视口截图（默认唯一路径、`save_to` 沙箱、`max_width`、headless `no_renderer`）；`runtime.pick` 用 Camera3D 射线 + `intersect_ray` 做 3D 物理拾取（mask/exclude/areas/bodies/max_distance，回 collider/point/normal/distance）；`runtime.input` 增加组合键、手柄按键/轴、`hold_ms` 帧内释放、`path` 路径拖拽；`runtime.wait` 支持 frames/milliseconds/command/property 与 timeout。直接端点 headless 36/0、真窗口 43/0、真实工具层 30/0（`%TEMP%\g68-direct-3.out` / `g68-direct-headful-2.out` / `g68-tool-7.out`，构建 `%TEMP%\g68-build-7.log`）；回归集来自 build-6：G1 L2 32/0、G1 L3 83/0、G2 103/0、G3 187/0、G4 PASS、G64 43/0、G65 69/0、G66 直接 60/0 + 工具层 19/0、G67 直接 43/0 + 工具层 17/0、C6 3/3 全绿；工具面 67；见 `docs/72` |
| G68 边界 | 截图默认只覆盖根视口（G69 起可 `viewport` 指定 `SubViewport`），不覆盖离屏/外部窗口；`pick` 只覆盖 3D 物理，不做屏幕像素颜色/UV/遮挡可见性，也不发点击；输入只注入 Godot `InputEvent`，业务成功必须回读游戏命令/属性；`hold_ms` 由游戏 `poll()` 到期队列释放，不在主线程 sleep；`runtime.wait` 是编辑器主线程轮询，不监听引擎 signal，最长 60 s；`runtime.capture` headless 恒 `unsupported/no_renderer` |
| G69 验收 | `runtime.capture/pick` 增加 `viewport` 路径（默认根视口）：指定 `SubViewport` 截图（160×90，`UPDATE_ALWAYS`）、按其尺寸归一化坐标、用 `find_world_3d()` 拾取独立物理世界；非 `Viewport` 路径回 `not_found`，成功回包带 `viewport`。直接端点 headless 7/0、真窗口 9/0、工具层 7/0（`%TEMP%\g69-tool-layer-2.out`，构建 `%TEMP%\g69-build-2.log`）；同构建 G68 直接 headless 36/0、真窗口 43/0、工具层 30/0（`%TEMP%\g69-g68-tool-1.out`）；工具面仍 67；见 `docs/73` |
| G69 边界 | 只支持场景树内已渲染的 `Viewport`，不抓 `ViewportTexture`/离屏/外部窗口；`SubViewport` 不持续渲染（`UPDATE_ALWAYS`）或未手动 `ONCE` 时可能旧帧；`pick` 仍只回答第一个 3D 物理命中；`runtime.input` 鼠标坐标在 G69 时仍只按根视口，G70 已补 |
| G70 验收 | `runtime.input` 的 `mouse_button/mouse_wheel/mouse_motion/drag` 增加 `viewport`，按目标视口 `get_visible_rect().size` 归一化；根视口走 `Input::parse_input_event`，非根视口走 `Viewport::push_input(event, true)`；每视口独立 `PointerState`（位置/按键位/headless hover）；`runtime.ui.click` 按 `control->get_viewport()` 注入，支持 SubViewport Control；夹具 `SubButton`。直接端点 headless 15/0、真窗口 15/0、工具层 headless/headful 各 10/0（`%TEMP%\g70-tool-1.out`/`g70-tool-2.out`，构建 `%TEMP%\g70-build-1.log`）；同构建 G67 直接 43/43 + 工具 17/0、G68 36/43/30、G69 7/9/7、G4 PASS；工具面仍 67；见 `docs/74` |
| G70 边界 | `viewport` 只作用于鼠标类 kind，键盘/手柄仍走全局 `Input`；只支持场景树内真实 `Viewport`，不自动映射 `SubViewportContainer` 屏幕矩形；不发送 OS 级事件；`runtime.ui` 仍只处理 Control；`push_input` 同步注入，不保证下一帧前消费完 |
| G71 验收 | `runtime.input/capture/pick` 的 `viewport` 接受 `SubViewportContainer`，按容器尺寸归一化并解析唯一子视口；`stretch=true` 除以 `stretch_shrink`，`stretch=false` 恒等映射且越界拒绝；key/keys/joypad 也走 `Viewport::push_input(event, true)`，`action` 仍全局；`hold_ms` 释放记录 `ObjectID`；运行时桥用递增请求 `id` 关联响应，超时旧回包不再串到下一次调用。夹具 `HUD/SubContainer`（200×120→100×60）、`HUD/SubContainerRaw`（200×120→60×40）、无子视口与双子视口容器 + 两个 probe。直接端点 headless 32/0、真窗口 33/0、工具层 headless/headful 各 13/0（`%TEMP%\g71-direct-7.out`/`g71-direct-8.out`/`g71-tool-7.out`/`g71-tool-8.out`，构建 `%TEMP%\g71-build-5.log`）；同构建 G69 7/9/7、G70 15/15/10、G68 36/43/30、G67 43/43/17、G4 PASS；工具面仍 67；见 `docs/75` |
| G71 边界 | 容器必须恰好一个 `SubViewport` 子节点；非 stretch 不缩放、越界拒绝；`push_input` 的 key/joypad 不更新全局 `Input` action 状态（`Input.is_action_pressed()` 看不到），全局 action 仍用 `kind=action`；不发送 OS 级事件；不检查可见/遮挡 |
| G64 边界 | Object 参数 resource 分支有正向夹具、node 分支无；3D drag 不保证命中 gizmo 产生变换；`scene.batch atomic=false` 无跨场景 Undo；`logs.file scan` 只扫一层；事件文件 8 MB 轮转为 `.1`；归档压缩与加密互斥、密码为明文参数；`engine.relaunch` 实际 spawn `--version`，固定 `--editor`、`quit_current=true` 未测；`engine.render` 只改实时 Viewport、不持久化；材质预览要求已保存 `res://` 材质，首次可能 pending |
| 当前二进制 | `D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.exe`，v2-only 普通构建；VS 2026 Enterprise（MSVC 14.52）+ Windows SDK 10.0.26100 全量重建（`%TEMP%\g26-build-5.log`，20m12s），`--version` 返回 `4.8.beta.custom_build`；G26 65/0（`%TEMP%\g26-test-5.out`），G27 36/0（`%TEMP%\g27-test-4.out`），G28 51/0（`%TEMP%\g28-test-3.out`）；G29 27/0（`%TEMP%\g29-test-1.out`），G29 增量构建（`%TEMP%\g29-build-1.log`）上同构建 G16 106、G28 51 通过；G30 26/0（`%TEMP%\g32-g30.out`）、G31 35/0（`%TEMP%\g32-g31.out`）、G32 21/0（`%TEMP%\g32-test-3.out`）；G33 29/0（`%TEMP%\g33-test-3.out`）；G33 增量构建（`%TEMP%\g33-build-2.log`）上同构建 G15 113、G32 21 通过；G32 增量构建（`%TEMP%\g32-build-2.log`）上同构建 G18 31、G1 83、G2 103、G3 187、G30 26、G31 35 通过；G31 增量构建（`%TEMP%\g31-build-1.log`）上同构建 G15 113、G25 55、G26 65 通过；G28 增量构建（`%TEMP%\g28-build-3.log`）上同构建 G1 83、G2 103、G3 187、G16 106、G24 79 通过；G64 增量构建（`%TEMP%\g64-build-16.log`）上 G64 headless 43/0、真窗口 44/0，G25 55、G28 51、G17 112、G18 31、G47 34、G63 16、G15 113、G20 51、G36 27、G45 30 回归全绿；G11 44、G14 66、G15 113、G17 112、G18 31、G19 38、G20 51、G21 56、G22 33、G23 57、G25 55 的最近证据仍来自 G26 全量构建 build-5（见 `docs/31`）。G65 增量构建 `%TEMP%\g65-build-6.log` 上 G65 69/0、G23 57/0、G1 L2 32、G1 L3 83、G2 103、G3 187、G20 51、G64 43 全绿。G66 增量构建 `%TEMP%\g66-build-6.log` 上 G66 直接端点 60/0、工具层 19/0，G1 83、G2 103、G3 187、G4 PASS、G23 57、G65 69、C6 3/3 全绿。G67 增量构建 `%TEMP%\g67-build-7.log` 上 G67 直接端点 headless 43/0、真窗口 43/0、工具层 17/0，G1 L2 32、G1 L3 83、G2 103、G3 187、G4 PASS、G23 57、G65 69、G66 直接 60/工具 19、C6 3/3 全绿。G68 加固增量构建 `%TEMP%\g68-build-7.log` 上 G68 直接端点 headless 36/0、真窗口 43/0、工具层 30/0；build-6 回归 G1 L2 32、G1 L3 83、G2 103、G3 187、G4 PASS、G64 43、G65 69、G66 直接 60/工具 19、G67 直接 43/工具 17、C6 3/3 全绿。G69 增量构建 `%TEMP%\g69-build-2.log` 上 G69 直接端点 headless 7/0、真窗口 9/0、工具层 7/0，同构建 G68 直接 headless 36/0、真窗口 43/0、工具层 30/0 全绿。G70 增量构建 `%TEMP%\g70-build-1.log` 上 G70 直接端点 headless 15/0、真窗口 15/0、工具层 headless/headful 各 10/0，同构建 G67 直接 43/43 + 工具 17/0、G68 36/43/30、G69 7/9/7、G4 PASS 全绿。G71 增量构建 `%TEMP%\g71-build-5.log` 上 G71 直接端点 headless 32/0、真窗口 33/0、工具层 headless/headful 各 13/0（工具层连跑 3 次全绿，修掉超时日志回包串到下一次调用的请求关联问题），同构建 G69 7/9/7、G70 15/15/10、G68 36/43/30、G67 43/43/17、G4 PASS 全绿。 G95 增量构建 `%TEMP%\g95-build.log` 上 G1 L2 32、G1 L3 83、G3 188、G64 53、G65 75、G76 167、G94 43、G95 15 全绿；`template_debug` 模板构建 `%TEMP%\g95-template.log` EXIT=0。G96 增量构建 `%TEMP%\g96-build-final.log` EXIT=0，同构建 G1 83/0、G64 53/0、G76 167/0、G96 24/0；`template_debug` 模板构建 `%TEMP%\g96-template.log` EXIT=0。G97 增量构建 `%TEMP%\g97-build-2.log` EXIT=0，G97 headless/真窗口各 21/0、G55 22/0、G56 20/0、G57 22/0、G64 53/0、G76 167/0、G1 83/0；`template_debug` 模板构建 `%TEMP%\g97-template-2.log` EXIT=0。 |
| 推送 | `origin/v2` 停在 `f8c7c5c201c3706f7c9c5153d3f531dca98d47e6`；本地已提交 G4 `a7da491`、G5 `512f335`、G6 `bfec72a`、G7 `482738e`、G11 `db93928`/`8a11635`/`ff5dc9f`、G12 `acaee18`、G13 `832aae2`、G14 `1f94c87`、G15 `39d81c6`、G16 `f0e235a`/`ea7f3b1`、G17 `15fe847`、G18 `0f3220b`、G19 `040953a`、G20 `0116e08`/`633f1cd`/`6749bdb`、G21 `4819900`/`15f8b2c`；G28 `cd98a9c`；G29 `0c7c62e`；G30/G31 `e558f64`；G32 `0e5227d`；G33 `5e9e504`；G22 及之后本地提交见 `git log`；按用户要求暂停 GitHub 推送 |

## 2. 已定决策（不要反复推翻）

1. **核心用 C++**，编译进 Godot 4.8 编辑器；不转 GDExtension，不嵌 WebView。
2. **v2 不引入 Rust 控制面**：工具与 agent 全在引擎内 C++。G7 外部入口是引擎内的小适配器，只监听本机回环，不是 MCP transport，也不进入热路径。
3. **Python 只做工程工具**：生成器、检查器、打包、真机测试驱动。
4. **GDScript 只做用户项目脚本**：工具分发、场景操作、UI 不允许用 GDScript 写热路径。
5. **内部调用不走 JSON**：`ToolCall` / `ToolResult` 直接传 `Variant`；JSON-RPC 只做外部适配。
6. **工具面保持高层工具，当前 117 个**，不照搬 v1 的 114 个低层工具。G10 的 `task.verify` 是任务正确性补口；G14 的 `animation.query/mutate` 是动画域的高层读写，不做 11 个单动作工具；G15 的 `tilemap/gridmap.query/mutate` 是单元格批量读写，不做 6 个单格工具；G16 的 `audio.query/mutate/layout` 是总线/效果器批量读写与布局文件，不做 9 个单步工具；G17 的 `material.query/mutate` 是材质/着色器参数批量读写，不做 v1 的 3 个材质工具；G18 的 `logs.query` 是一条日志尾部查询，不做 v1 的 2 个日志小工具；G19 的 `script.run` 只做“实例化并调用一个方法”，脚本创建/检查仍走 workspace；`logs.file` 默认读固定一个日志文件，G64 增加 `paths`/`scan` 多文件聚合；G32 的 `logs.clear` 只清内存环并保留 `next_seq`，实时订阅由 G43 补、多进程聚合由 G64 补；G20 的 `engine.classdb/call` 只做 ClassDB 描述与一次性实例调用，不引入持久对象句柄，也不照搬 v1 的 create/set/get/release 五步模型；G21 的 `editor.ui_query/edit/act` 用三个高层入口覆盖 UI 查询、控件赋值/选择与按钮/菜单/对话框动作，不恢复 v1 的 28 个低层 editor_ui 工具；G22 的 `animation.playback` 用一个 `action` 入口覆盖 play/seek/stop/queue，不恢复 v1 的 5 个播放工具；G23 的 `engine.object` 用 create/get/set/call/release/list 覆盖持久对象，不恢复 v1 的 3 个低层工具；G24 不新增工具，在 `audio.query/mutate` 上补效果器参数与 send 路由；G25 新增 `animation.tree_query/tree`，做 AnimationTree 状态机查询/参数/播放控制；G26 新增 `animation.tree_graph`，补根状态机 state/transition 图编辑；G27 不新增工具，在 `animation.query/mutate` 补 audio 轨道与关键帧；G28 新增 `audio.playback`，用一个 `action` 入口补 play/seek/stop，播放器列表复用 `audio.query` 的 `include_players`，不恢复 v1 的 9 个低层音频工具；G64 只新增 `scene.batch`、`engine.render`、`engine.relaunch` 三个高层入口，其余能力扩展现有工具；G65 的 `engine.object` 扩展为统一对象层（attach 节点/资源/editor-only 单例 + inspect），仍是 62 工具；G66 新增 `runtime.object` 游戏进程对象层，并给 `runtime.command` 补 list/describe、给 `runtime.input` 补键鼠 kind，工具面到 63；G67 新增 `runtime.ui query/click` 与 `runtime.input kind=drag`，工具面到 64，仍不恢复 v1 的低层输入/对象/UI 工具；G68 新增 `runtime.capture/pick/wait` 并扩展 `runtime.input` 的组合键/手柄/`hold_ms`/路径拖拽，工具面到 67，截图/拾取/等待都是高层入口；G69 不新增工具，只给 `runtime.capture/pick` 增加 `viewport` 参数，支持指定 `Viewport`/`SubViewport`，工具面仍 67；G70 不新增工具，给 `runtime.input` 增加 `viewport`、让 `runtime.ui.click` 按 Control 所属视口注入，支持 SubViewport 鼠标与 UI 点击，工具面仍 67；G76 新增 27 个工具（project/export、asset、navigation/physics/world/particles、theme/localization、debug/test、runtime.stats、git、script.rename_symbol），工具面到 94；G77 再补 `debug.state/control`、`runtime.profile`、`script.format`，工具面到 98，仍按域合并，不恢复 v1 的 114 个单动作工具。
7. **场景改动必须 `UndoRedo`**；资源 `mutate` 只改内存、不写盘，落盘必须走确认门 + `dry_run`。
8. **不覆盖用户文件**：代码修改必须 `mtime + sha256` 冲突检测，危险修改前打 Git 检查点
   （当前由 agent 显式调用 `git.checkpoint`，patch 前自动触发尚未拍板）；
9. **不做运行中 C++ 热替换**：改 `agent` 模块自身源码必须外部编译、关旧编辑器、起新二进制。
10. **“操控一切” = 六个控制面 + 游戏命令桥**：场景 / 资源 / 编辑器 / 运行时 / 工作区 / 游戏注册命令；
    不做任意 shell、任意进程、任意内存写、凭据读取、反作弊绕过。

## 3. G0 已完成范围

目标：空项目里完成“生成 Player 场景 → 查询 → 运行 → 截图 → 收尸”，不接真模型，先手工触发。

- [x] `engine/modules/agent/` C++ 模块骨架（`config.py`、`SCsub`、`register_types`）。
- [x] 原生 `AgentDock`：模式、工程路径、可见工具、命令输入、最近调用、run 状态。
- [x] 5 个工具：
  - [x] `workspace.read`：4 MiB 上限，UTF-8 / BOM，sha256，分页；
  - [x] `workspace.apply_patch`：unified diff、`dry_run`、`base_hashes`、整批回滚、备份；
  - [x] `workspace.diagnostics`：`GDScriptParser` + `GDScriptAnalyzer`，不执行脚本；
  - [x] `scene.query`：`scene_path` 只读载荷 + 当前编辑场景；单场景缓存；
  - [x] `runtime.run`：`start/query`、随机端口 + token、ready marker、截图、停止/强杀。
- [x] 真实任务：创建 `Player` 场景 + 移动脚本 → 运行 → 截图。
- [x] dispatch、RTT、帧、patch、scene 原始数据写入 [docs/04-g0-acceptance.md](docs/04-g0-acceptance.md)。

> G0 的工具面是历史快照（5 个）；G2 增加 search、diagnostics、symbols 与 Git，G3a 增加 `scene.mutate` 与 `scene.open/save`、G3b 增加 `resource.*` 与 `resource.import/import_status`、G4 增加 `runtime.input/time/step/command`、G8 增加 `editor.open/selection/undo` 与 `task.plan/status`、G10 增加 `task.verify`、G14 增加 `animation.query/mutate`、G15 增加 `tilemap/gridmap.query/mutate`、G16 增加 `audio.query/mutate/layout`、G20 增加 `engine.classdb/call`、G23 增加 `engine.object`、G65 扩展 `engine.object attach/inspect`、G66 增加 `runtime.object` 并扩展 `runtime.command/input`，G67 增加 `runtime.ui` 并扩展 `runtime.input kind=drag`，G68 增加 `runtime.capture/pick/wait` 并扩展 `runtime.input` 后当前为 67 个产品工具；G69 只给 `runtime.capture/pick` 增加 `viewport` 参数，不新增工具，仍 67；G70 只给 `runtime.input` 增加 `viewport` 并扩展 `runtime.ui.click`，仍 67。

### 3.1 验收入口

```powershell
cd E:\GitHub\我的项目\godot-agent-v2-wt
D:\Dev\Python315\python.exe tests\g0_smoke.py --runs 3
```

### 3.2 构建

```powershell
cd D:\godot-master\godot-master
$env:PYTHONPATH="$env:TEMP\scons_pkg"
D:\Dev\Python315\python.exe -c "import sys; from SCons.Script import main; sys.exit(main())" `
  platform=windows target=editor accesskit=no d3d12=no `
  module_agenthost_enabled=no module_agent_enabled=yes -j6
```

必须显式关闭 v1 的 `agenthost`：v1 与 v2 都注册 `AgentHost`，同时编译会触发
`Class 'AgentHost' already exists` / `Can't register singleton 'AgentHost'`。

## 4. G1 已完成范围

G1 只做**协议与权限地基**，没有扩工具面、没有接模型：

- [x] 独立 `AgentSession`、默认会话、降档创建与 `capped`、最大 tier；
- [x] T1/T2/T3 + capability 双重可见性，`requires[]` 全满足才可见；
- [x] 确认门：`workspace.apply_patch` 非 dry-run 必须一次性 token，绑定 session/tool/args sha256，TTL 60 s；
- [x] 取消：`cancelled`，停止该会话启动的 runtime 子进程；
- [x] 软超时：`timeout` + `completed` + 已完成结果，不谎报已取消；
- [x] 同会话写串行：第二个写 `busy`；
- [x] 审计：`call_id` 可追到 session/tool/args_sha256/code/elapsed_ms/undo_seq/at_ms；
- [x] 稳定错误码补 `cancelled` / `timeout` / `busy` / `unknown_token`；
- [x] L1 原生单测 `engine/modules/agent/tests/test_agent.h`（5 组 / 108 断言，G3a 新增 `ARRAY` 与 `editor_only`）：参数收敛、能力位/可见性、token 参数摘要、tier 截断、patch 文本与解析；
- [x] L2 假服务端 `tests/g1_contract.py`（32 条）；
- [x] L3 真机探针 `tests/g1_smoke.py` + `tests/fixtures/g1-project`（79 条）。

G1 证据与已知边界见 [docs/05-g1-acceptance.md](docs/05-g1-acceptance.md)。**G1 未覆盖**：
执行中取消、60 s TTL 真实等待、legacy
`confirm=true` 去留。游戏模式 C6 已由 `tests/c6_game.py` 补齐（三档 × 20 断言，见 05 §5.1）。
`workspace.apply_patch` 的 update/delete、`base_hashes`、批量冲突与幂等重放
已由 G2 切片补上，见 [docs/06-g2-patch-acceptance.md](docs/06-g2-patch-acceptance.md)；W6 已用“第二个目标只读 → rename 失败 → 回滚第一个”真机覆盖。

## 4.1 历史清单：G2 收口（已完成）

1. ~~建 L1 原生单测入口（参数收敛、能力位、token 摘要、tier 截断）~~ → 已完成：`engine/modules/agent/tests/test_agent.h`，当前 5 组 / 108 断言；
2. ~~补 `workspace.apply_patch` 的 update/delete、`base_hashes`、批量冲突~~ → 已完成，证据在 06；
3. ~~建 `specs/` 与工具契约生成器，让 `ToolDef`/错误码/文档同源~~ → 已完成：`specs/README.md`、`tools/gen-tool-specs.py`、`tools/check.py`；
4. ~~补多文件“已替换后失败”的故障注入，证明 W6 回滚~~ → 已完成，103 项 G2（patch 44 + search 13 + diagnostics 10 + CodeService 19 + Git 17）连续 3 次通过；
5. ~~实现 `workspace.search`~~ → 已完成：text/regex/symbol、include/exclude、`max_results`、`context_lines`、`cursor`，真机 12 项 + 可见性 1 项；
6. ~~Git checkpoint/restore~~ → 已完成：临时 git dir + alternates、`hash-object --no-filters`、独立 `refs/agent/checkpoints/<id>`、冲突门与 force；17 项真机，W9 由驱动独立检查暂存区。
7. ~~CodeService~~ → 已完成：只读 GDScript AST 符号索引 `workspace.symbols`，19 项真机（含目录、分页、缓存命中/失效、错误路径）；不造第二条写路径。

G2 通过前不要做完整 Workbench、不要做场景批量 mutate、不要接 MCP。

## 4.2 G3a 已完成：场景批量修改、打开/保存与节点句柄

- `scene.mutate`：`capability=scene.write`、T2、`undo=true`、`dry_run=true`、`editor_only=true`；
  一个调用对应一个 `EditorUndoRedoManager` action。
- 操作：`create` / `delete` / `set` / `reparent` / `group` / `connect`；批量先校验（类型/场景、
  属性、路径重叠、父子环、重名、组名、删除根、组与 delete 冲突）再提交；失败整体不提交。
- `create` 的 `type` 与 `scene_path` **恰好一个**；`scene_path` 只接受 `res://` 下
  `.tscn/.scn`，加载为 `PackedScene` 后 `GEN_EDIT_STATE_INSTANCE` 实例化；实例根
  `set_owner(当前场景根)`，内部子节点保持原子场景 owner；可再应用 `properties` / `groups`。
- `group` 操作：`add` / `remove` 组名 strip 后非空、数组内不重复、不能同组既加又删；
  加已存在/删不存在是幂等 no-op + `group_exists`/`group_missing` warning；
  只对实际变化登记 Undo，remove 的 undo 恢复原 `persistent`。
- 批量 delete 动态确认门：`deletes.size() >= 2 || removed_subtree > 10` 时，非 dry-run
  且未确认返回 `confirmation_required` + `reason=bulk_delete` + 阈值 + `confirm_request`；
  host 按 session+tool+args 摘要签发一次性 token，携带 `confirm_token` 重试才提交；
  同一 token 再用 `unknown_token`，60 秒过期；dry-run 永不要求确认。
- `dry_run` 只返回计划，不改节点、`undo_seq=0`；100 节点批量创建一次 undo 全回退，
  redo 恢复；删除子树报告 `removed`/`removed_subtree`（含被删节点）。
- **Undo 引用方向**：delete 用 `add_undo_reference`，create 用 `add_do_reference`。
  放反会在下一次 action 提交、redo 历史被丢弃时 `memdelete` 已经恢复的节点；
  本轮真机抓到的 100→89 事故就是这个原因，回归在 `multi_delete_confirmed_ok` 后续链路。
- `scene.open`：`scene.read`/T1/`dry_run`/`editor_only`；`path` 必填、`reload` 默认 false；
  `reload=true` 遇到未保存修改返回 `conflict`；只提交打开请求，`loading` 后靠
  `scene.query` 的 `scene_path` 轮询。
- `scene.save`：`scene.write`/T2/`dry_run`/确认门/`editor_only`；`path?`、`overwrite` 默认 false、
  `with_preview` 默认 false；保存前快照目标字节并做可写探测，失败恢复原字节；
  `save_as` 后更新编辑路径，目标已存在且非当前路径必须 `overwrite=true`。
- `scene.query` 对当前编辑场景返回真实 `scene_path`、顶层 `scene_version` 与节点 `groups`；
  实例根返回 `scene_file_path`；`include_handles=true` 给返回节点发整数节点句柄；
  `SceneNodeStore` 只存 ObjectID + 场景根 ObjectID，不持 Node 强引用。
  PackedScene 查询不返回版本，组来自 `SceneState::get_node_groups`。
- `scene.mutate` 的 `node` / `parent` 可用 `handle` / `parent_handle`；路径与句柄同时给
  `invalid_params`；已失效句柄 `stale_handle`，从未签发/跨会话 `not_found` +
  `unknown_handle`；删子树、场景切换/重载后失效，reparent/undo 不失效。
- `scene.mutate` 顶层 `base_version?`：与当前 `scene_version` 不等返回 `conflict` +
  `scene_version_mismatch`（带 `base_version`/`current_version`/`scene_path`/`fix`），
  不进入操作校验、不改场景；`0`/负数 `invalid_params`；dry-run 返回当前版本，提交后返回新版本。
  版本由 `AgentHost` 按当前场景对应的 `UndoRedo` 历史对象隔离维护，监听该历史的
  `version_changed`；不是会回退的 `UndoRedo::get_version()`。切到别的场景再切回，
  原场景版本保持，其它场景编辑不会造成当前场景的保守冲突。
- `scene.mutate` 的 `connect`：`node`/`handle` 源、`target`/`target_handle` 目标、
  `signal`/`method` 必须存在；目标方法还必须能接收信号参数（参数个数落在
  `[必填, 总数]`、双方非 NIL 类型一致、Object 要求信号声明类是方法声明类的父类）；
  重复连接 `conflict` + `already_connected`；`persistent`
  默认 true，连接/断开进同一 Undo，保存后重开保留；`persistent=false` 只建立运行期连接，
  不进场景文件（断言读磁盘 `PackedScene.get_state()`，不读同会话 tab）；源/目标与同批 delete 冲突时整批拒绝。
- 动态确认门只在 `agent_host.cpp`：工具回包 `confirmation_required` 且带 `confirm_request`
  时才签发 token；`scene.mutate` 仍保持静态 `requires_confirmation=false`。
- 真机 187 项断言 0 失败；L1 `[Agent]*` 5 组/108 断言在 `tests=yes` 构建上重跑通过。
  同一普通构建上 G1 83、G2 103、G3b 102、C6 3/3、G1 L2 32 全部 0 失败。
- 4096 句柄上限：`tests/g3_smoke.py` 在临时项目生成 4200 节点 `g3_handle_limit.tscn`
  （A/B/C 各 1400 子节点），`scene.open` 后 A、B 各 1401 节点成功，C 返回
  `too_large` + `limit=4096`；不靠 42 次 `scene.mutate` 创建，避免触发 180 s 超时。
- 证据：[docs/07-g3-scene.md](docs/07-g3-scene.md)，驱动 `tests/g3_smoke.py`，夹具
  `tests/fixtures/g3-project`（新增 `g3_instance.tscn`；`g3_handle_limit.tscn` 运行期生成）。
  本轮日志（最终二进制）：G3 `%TEMP%\g3-final-2.out`（187/0）、G3b
  `%TEMP%\g3b-final-2.out`（102/0）、G1 `%TEMP%\g1-final-2.out`（83/0）、G2
  `%TEMP%\g2-final-2.out`（103/0）、C6 `%TEMP%\c6-final-2.out`（3/3）、契约门
  `%TEMP%\v2-check-final.out`（18/12/9）、G1 L2 `%TEMP%\l2-textbytes-1.out`
  （32）、L1 `%TEMP%\l1-remaining-1.out`（5/108）；最终构建
  `%TEMP%\agent-build-final.log`（BUILD_EXIT=0，29.54 s）。

G3a 明确未覆盖：没有独立的 `scene.release` 工具（句柄随会话关闭/场景失效自动清理）；
组名只校验 strip 后非空；
动态确认门不支持客户端预先 `request_confirmation`（必须先拿到首次工具回包的 token）。
4096 上限与 `too_large` 已由预生成 4200 节点场景覆盖，不再列为未覆盖。

## 4.3 G3b 已完成：资源生命周期与异步导入

- 新工具 `resource.query` / `resource.mutate` / `resource.save` / `resource.release` / `resource.import` / `resource.import_status`；
  `resource.read`/`resource.write` 能力位；`resource.save` 有确认门，`mutate` 只改内存。
- `ResourceStore` 持 `Ref<Resource>` 强引用，句柄按会话租约；同路径同实例、同句柄；
  释放后墓碑稳定返回 `stale_handle`；从未签发返回 `not_found` +
  `data.reason=unknown_handle`。
- `ResourceImportQueue` 主线程分帧：8 个活动任务、单任务最多 256 路径、每帧 2 ms；状态 `queued/running/done/failed` 由 `resource.import_status` 轮询。
- `resource.import` 单任务路径数达到 8 时走动态确认门（`reason=bulk_import`，
  `path_threshold=8`），未确认不建任务；携带 `confirm_token` 重试才受理。
- 导入失败恢复调用前 `.import` 字节，源文件 sha256 不变；成功走引擎 `.import` 刷新。
- `scene.mutate` 支持 `OBJECT` 属性 `{"handle":N}`，按 `PROPERTY_HINT_RESOURCE_TYPE` 校验；
  已用 `MeshInstance3D.material_override` 验证创建→挂载→保存场景→重开。
- 真机 `tests/g3b_smoke.py` 102 项 0 失败（资源 stale 改动后）；同一普通构建上 G1 83、
  G2 103、G3a 187、C6 3/3 全部 0 失败。
- 证据：[docs/07-g3-scene.md](docs/07-g3-scene.md) §6，夹具 `tests/fixtures/g3b-project`。

G3b 未覆盖：`resource.mutate` 不进 Undo，落盘只走确认后的 `resource.save`。

## 4.4 G14 已完成：高层动画读取与批量编辑

- 新工具 `animation.query` / `animation.mutate`，都只允许编辑器进程；`animation.query` 读 `scene.read`，`animation.mutate` 读 `scene.write`。
- `animation.query`：按 `AnimationPlayer` 节点读动画列表、当前播放状态、指定动画的轨道与关键帧；上限 256 动画 / 512 轨道 / 每轨道 512 关键帧 / 总关键帧 4096，超出置 `truncated`。
- `animation.mutate`：`create/set/track.add/track.update/track.remove/key.insert/key.update/key.remove/delete` 一次提交为一个 `UndoRedo` action；单次最多 256 个 operation、每 operation 最多 512 个 key；`dry_run` 完整校验但不写 live animation。
- 撤销实现是复制 before/after 两份 `Animation`，再用 `AnimationLibrary::add_animation` 替换；create 会在目标库不存在时先创建库，delete 用 remove 后 undo 加回。`animation` 支持 `library/name` 或裸 `name`。
- 真机 `tests/g14_animation.py` 66 项 0 失败，覆盖读取、dry-run、批量改轨道、undo/redo、创建/删除、新库与默认库、rotation/method/bezier 轨道、保存重开、错误码与逻辑节点路径；夹具 `tests/fixtures/g14-project`；见 [docs/19-g14-animation.md](docs/19-g14-animation.md)。
- 明确未做：`play/seek/stop/queue/blend` 等播放动作，audio 轨道的 key 插入，播放中编辑的播放位置保持，1000+ 关键帧/长会话压力。当前只覆盖动画数据编辑，不声称完整覆盖 v1 的 11 个动画工具。

## 4.5 G15 已完成：TileMap/GridMap 单元查询与批量编辑

- 新工具 `tilemap.query/mutate` 与 `gridmap.query/mutate`，全部 `editor_only`；query 是 `scene.read`/T1，mutate 是 `scene.write`/T2 + `undo` + `dry_run`。
- `tilemap.query` 覆盖 `TileMapLayer` 与 legacy `TileMap`：used cells、`source_id/atlas/alternative_tile`、层信息、TileSet 摘要（`tile_size/tile_shape/tile_layout/source_count/sources[].tiles`）；`TileMapLayer` 只接受 `layer=0`，legacy 校验层范围。
- `tilemap.mutate` 的 operation 是 `cell.set/cell.erase/cells.fill/layer.clear`；`source_id=-1` 清空，`source_id>=0` 必须带有效 `atlas`；单次最多 256 个 operation、4096 个变更格，`cells.fill` 面积 ≤4096，`layer.clear` used cells ≤4096。
- `gridmap.query` 覆盖 used cells、`item/orientation`、`cell_size`、`octant_size`、MeshLibrary 摘要，支持 `min/max` 与 `item` 过滤；`gridmap.mutate` 的 operation 是 `cell.set/cell.erase/cells.fill/cells.clear`，`item=-1` 清空，`orientation` 0..23，`cells.fill` 体积 ≤4096。
- 写入前校验 TileSet source/atlas 与 MeshLibrary item 存在；整批一个 `UndoRedo` action，do/undo 用旧值/新值成对注册；`base_version` 冲突返回 `conflict`，`dry_run` 完整校验但不建 action。
- 真机 `tests/g15_tilemap.py` 113 项 0 失败，覆盖两层类型、查询过滤/截断、dry-run、批量 set/erase/fill/clear、undo/redo、引用错误、base_version、保存重开与 legacy 层边界；夹具 `tests/fixtures/g15-project`；见 [docs/20-g15-tilemap.md](docs/20-g15-tilemap.md)。
- 明确未做：自动图块/地形、随机/规则填充、TileMap 多层跨层批量、超大 used cell 压力；只覆盖单元编辑，不声称完整覆盖 v1 的 6 个单格工具。


## 4.6 G16 已完成：音频总线、效果器与布局

- 新工具 `audio.query`（`runtime.read`/T1）、`audio.mutate`（`scene.write`/T2 + `dry_run`）、`audio.layout`（`resource.write`/T2 + `dry_run` + 确认门 + `editor_only`）。
- `audio.query` 返回总线 `index/name/volume_db/mute/solo/bypass/send/effect_count/effects[]` 与 `default_layout`；`include_effects=false` 省略效果器；每条总线最多 256 个效果器并截断 warning。
- `audio.mutate` 支持 `bus.set/create/delete` 与 `effect.add/remove/set`，单次最多 64 条；先在 `Vector<BusState>` 影子模型上按顺序校验，再写 `AudioServer`；真写前 `generate_bus_layout()` 快照，失败 `set_bus_layout(snapshot)` 回滚；`dry_run` 只改模型，`undo_recorded=false`。
- `bus.delete` 拒绝 Master；总线名 1..64 且唯一，总量上限 255；`effect.add` 只接受可实例化 `AudioEffect` 子类，每条总线上限 256。
- `audio.layout` 支持 `save/load`，路径限 `.tres/.res` 沙箱；`save` 用 `generate_bus_layout()` + `ResourceSaver::save`，`set_default=true` 写 `project.godot`；`load` 用 `ResourceLoader` + `set_bus_layout`，替换整个运行时总线表，未确认返回 `confirmation_required`。
- 真机 `tests/g16_audio.py` 106 项 0 失败，覆盖查询/dry-run/批量顺序/原子拒绝/错误码/布局保存加载/默认布局/确认门/路径边界；夹具 `tests/fixtures/g16-project`；见 [docs/21-g16-audio.md](docs/21-g16-audio.md)。
- 明确未做：效果器参数、总线 send 路由、播放控制、音频导入；回滚分支已实现但未构造出“模型通过、真写中途失败”的确定性真机用例。

## 4.7 G17 已完成：材质、ShaderMaterial 参数与保存

- 新工具 `material.query`（`resource.read`/T1）与 `material.mutate`（`resource.write`/T2 + `dry_run`，不记录 Undo）。
- `material.query` 支持 `path` / `handle` 二选一，返回 `handle/path/type/revision/handle_count/properties`；`ShaderMaterial` 额外返回 `shader` 与 `shader_parameters[]`（`name/type/hint/hint_string/value`）；`include_properties` / `include_shader_parameters` 可关闭；属性/参数上限 256。
- `material.mutate` 的 `create` 支持 `StandardMaterial3D` 等可实例化 Material 子类、`shader`、`properties`、`path/save_path`、`save/overwrite`；`apply` 支持 `set`（点号深层路径、ShaderMaterial 短 uniform 名）、`texture`（空串清除）、`shader`（空串清除），单批上限 64。
- `apply` 先在 `duplicate(true)` 影子材质上整批校验；`dry_run` 只改影子；真写用 journal 记录旧值，失败回滚；保存失败也回滚；成功 `bump_revision`，`undo_recorded=false`。
- 路径加载复用 `ResourceStore` 已租约实例，避免同路径二次 load 后改副本；create overwrite 用 `replace_resource` 替换同路径句柄；`resource_path` / `resource_scene_unique_id` 等身份属性禁止改写。
- 外部桥 `confirm=true` 遇到工具内部动态确认时，直接复用响应里的 `confirm_token`，不再误走 `request_confirmation()`（该入口只适用于 `requires_confirmation` 静态工具）。
- 真机 `tests/g17_material.py` 112 项 0 失败，覆盖查询/dry-run/批量 set/texture/shader/短 uniform/深层路径/类型错误/身份属性/原子拒绝/保存确认/同路径保存/save-as/失败回滚/create overwrite/路径边界；夹具 `tests/fixtures/g17-project`；见 [docs/22-g17-material.md](docs/22-g17-material.md)。
- 明确未做：材质导入参数、贴图导入设置、材质预览渲染、`resource.material.*` 等价单步工具；保存失败回滚只覆盖已进入 journal 的 live 改动。

## 4.8 G18 已完成：编辑器日志查询

- 新工具 `logs.query`（`editor.read` / T1 / editor-only），读当前进程内 `AgentLog` 的环形缓冲，不读日志文件、不进入游戏进程。
- `AgentLog : Logger` 在模块 `MODULE_INITIALIZATION_LEVEL_SCENE` 时 `OS::add_logger` 安装；环 2000 行、单行最多 8192 字节，`seq` 单调递增，溢出丢最旧并累加 `dropped`。
- 级别：`logv p_err=false` → info；`logv p_err=true` → error；`log_error` 的 `ERR_WARNING` → warning，其余 `ERR_ERROR|ERR_SCRIPT|ERR_SHADER` → error；错误消息拼成一行，避免默认 logger 再产生一条 `at:`。
- 参数 `lines` 1..2000（默认 200）、`level=all|info|warning|error`（默认 all）、`since_seq` 0..1e9（默认 0）；只返回 `seq > since_seq` 且级别匹配的最新 N 条，`truncated=true` 表示过滤后还有更早匹配项。
- 入环前 `_sanitize`：移除 ANSI CSI 序列，其余 C0 控制字符折叠为空格。否则 Godot 编辑器启动日志里的裸 ESC 会让外部 NDJSON 不是合法 JSON（Python 报 `Invalid control character`）。
- 真机 `tests/g18_logs.py` 31 项 0 失败，覆盖三 marker 采集、三级别过滤、大小写不敏感、`lines=1` 保留最新、`since_seq` 增量、非法参数、ANSI 可解析；夹具 `tests/fixtures/g18-project` 用 `EditorPlugin._enter_tree` 发 marker（autoload 在编辑器打开工程时不会实例化）。
- 明确未做：`user://logs/godot.log` 文件读取、清空/轮转、实时订阅、多进程聚合、结构化 error code/backtrace/线程/时间戳；环溢出未构造 2000+ 行真机用例。

## 5. 容易忘的坑

| 坑 | 处理 |
|---|---|
| 把 v1 的 114 个工具照搬进 v2 | 禁止；v2 当前 117 个高层工具 |
| 同时编译 v1 `agenthost` 与 v2 `agent` | 重复注册 `AgentHost`；必须 `module_agenthost_enabled=no module_agent_enabled=yes` |
| 在编辑器里直接 `scons` 重编译自身 | 不做；Windows 锁 `.exe`，外部构建 + 重启 |
| 用 `fs.write` 直接覆盖代码 | 禁止；走 `workspace.apply_patch`，带 hash/mtime 冲突检测 |
| 写场景不走 `UndoRedo` | 拒绝合并 |
| 把 GDScript 当工具热路径 | 拒绝；只在用户脚本执行工具里出现 |
| 用 `--script` + 自定义 `SceneTree` 验“当前场景” | 不成立；`EditorInterface.open_scene_from_path` 不生效，必须用真实编辑器插件 |
| 编辑器启动扫描期跑 1000 节点基准 | 会得到 40–57 ms 假尖峰；插件必须先等 `EditorFileSystem.is_scanning()` 结束 |
| 每 30 帧无条件刷新 Dock | 会制造 100 µs 级空闲帧尖峰；只在调用数变化时刷新 |
| 把 patch p99 当 G0 门槛 | G0 只约束 p50 ≤30 ms；p99 记录用于后续退化对比 |
| 只看工具数量，不看任务成功率 | v2 验收看 10 个真实任务 ≥9 成功，不看工具数 |
| 把 v1 的 4 条已知 WARN 当 PASS | 那是 v1 基线；v2 每个 WARN 必须重新解释 |

## 6. 关键路径

- v2 工作树：`E:\GitHub\我的项目\godot-agent-v2-wt`，分支 `v2`
- v1 冻结仓库：`E:\GitHub\我的项目\godot-agent-main`，tag `v1-final`
- 构建树：`D:\godot-master\godot-master`；模块 junction：
  `modules\agent` → `E:\GitHub\我的项目\godot-agent-v2-wt\engine\modules\agent`
- 构建参数必须带 `module_agenthost_enabled=no module_agent_enabled=yes`：构建树同时挂着 v1 `modules\agenthost`，不关会在同一进程注册两次 `AgentHost`（`Class 'AgentHost' already exists` 并崩溃）
- 引擎二进制：`bin\godot.windows.editor.x86_64.exe` 与 `.console.exe`
- G0 fixture：`tests/fixtures/g0-project`
- G0 驱动：`tests/g0_smoke.py`
- G100 夹具：`tests/fixtures/g100-project`；验收：`tests/g100_vertical_slice.py`；无作弊通关：`tests/g100_playthrough.py`；证据：`docs/105-g100-vertical-slice.md`
- G1 L2：`tests/g1_contract.py`
- G1 fixture：`tests/fixtures/g1-project`；驱动：`tests/g1_smoke.py`
- G1 证据：`docs/05-g1-acceptance.md`
- G2 驱动：`tests/g2_smoke.py`；夹具：`tests/fixtures/g2-project`；证据：`docs/06-g2-patch-acceptance.md`
- G3a 驱动：`tests/g3_smoke.py`；夹具：`tests/fixtures/g3-project`；证据：`docs/07-g3-scene.md`
- G3b 驱动：`tests/g3b_smoke.py`；夹具：`tests/fixtures/g3b-project`；证据：`docs/07-g3-scene.md` §6
- C6 驱动：`tests/c6_game.py`；夹具：`tests/fixtures/g1-project/c6_game.gd` / `c6_game.tscn`；证据：`docs/05-g1-acceptance.md` §5.1
- G9 驱动：`tests/g9_task_loop.py`；夹具：`tests/fixtures/g9-project`；证据：`docs/13-g9-task-loop.md`
- G10 驱动：`tests/g10_task_verify.py`；夹具：`tests/fixtures/g10-project`；证据：`docs/15-g10-task-verify.md`
- G11 驱动：`tests/g11_workflow.py`；基准：`benchmarks/g11_native.py`；夹具：`benchmarks/fixtures/g11-project`；结果：`benchmarks/g11_results.json`；证据：`docs/16-g11-native-bench.md`
- G12 驱动：`tests/g12_compact.py`；基准：`benchmarks/g11_native.py --v2-create-mode compact`；结果：`benchmarks/g12_results.json`（紧凑）/ `g12_objects_results.json`（对象对照）；证据：`docs/17-g12-performance.md`
- G13 驱动：`tests/g13_external_robust.py`；证据：`docs/18-g13-external-robustness.md`
- G14 驱动：`tests/g14_animation.py`；夹具：`tests/fixtures/g14-project`；证据：`docs/19-g14-animation.md`
- G15 驱动：`tests/g15_tilemap.py`；夹具：`tests/fixtures/g15-project`；证据：`docs/20-g15-tilemap.md`
- G16 驱动：`tests/g16_audio.py`；夹具：`tests/fixtures/g16-project`；证据：`docs/21-g16-audio.md`
- G17 驱动：`tests/g17_material.py`；夹具：`tests/fixtures/g17-project`；证据：`docs/22-g17-material.md`
- G18 驱动：`tests/g18_logs.py`；夹具：`tests/fixtures/g18-project`；证据：`docs/23-g18-logs.md`
- G19 驱动：`tests/g19_script.py`；夹具：`tests/fixtures/g19-project`；证据：`docs/24-g19-script-logfile.md`
- G20 驱动：`tests/g20_engine.py`；夹具：`tests/fixtures/g20-project`；证据：`docs/25-g20-engine.md`
- G21 驱动：`tests/g21_editor_ui.py`；夹具：`tests/fixtures/g21-project`；证据：`docs/26-g21-editor-ui.md`
- G22 驱动：`tests/g22_animation_playback.py`；夹具：`tests/fixtures/g14-project`；证据：`docs/27-g22-animation-playback.md`
- G23 驱动：`tests/g23_engine_object.py`；夹具：`tests/fixtures/g20-project`；证据：`docs/28-g23-engine-object.md`
- v1/v2 对比：`docs/14-v1-v2-compare.md`
- GitHub：`https://github.com/haijiawe/godot-agent`

## 7. 当前收口状态与维护规则

G0–G103 均已实现：G0 最终二进制连续 3 轮 10/10；G1 L1 5 组/108 断言、L2 32、L3 83；G2 103；G3a 187；G3b 102；C6 三档 3/3；G4 游戏端点 37 + 编辑器 15；G5 mock 52；G6 26；G7 外部 10 组 + 包内二进制复跑 PASS；G8 编辑器/任务 50 项；G9 任务面板/参数匹配 43 项；G10 任务验收 52 项；G11 同机基准 + 50 节点闭环 44 项；G12 IO 线程/紧凑 create/stats，`tests/g12_compact.py` 20 项 + 30 轮 p99 复测；G13 非阻塞写回/慢客户端/第二客户端/4 MiB 入站，`tests/g13_external_robust.py` 14 项 + 包内复跑；G14 高层动画读取/批量关键帧编辑，`tests/g14_animation.py` 66 项 0 失败；G15 TileMap/GridMap 单元查询/批量 cell，`tests/g15_tilemap.py` 113 项 0 失败；G16 音频总线/效果器/布局，`tests/g16_audio.py` 106 项 0 失败；G17 材质/ShaderMaterial 参数/保存，`tests/g17_material.py` 112 项 0 失败；G18 日志尾部/级别/游标，`tests/g18_logs.py` 31 项 0 失败；G19 进程内脚本/日志文件尾部，`tests/g19_script.py` 38 项 0 失败；G20 ClassDB 反射/一次性引擎调用，`tests/g20_engine.py` 50 项 0 失败；G21 编辑器 UI 查询/编辑/按钮菜单对话框，`tests/g21_editor_ui.py` 56 项 0 失败；G22 动画播放，`tests/g22_animation_playback.py` 33 项 0 失败；G23 持久引擎对象句柄，`tests/g23_engine_object.py` 57 项 0 失败，同构建 G20 复跑 51 项；G24 音频效果器参数/总线 send，`tests/g24_audio_effects.py` 79 项 0 失败；G25 AnimationTree 查询/状态机控制，`tests/g25_animation_tree.py` 55 项 0 失败；G26 AnimationTree 根状态机图编辑，`tests/g26_animation_tree_graph.py` 65 项 0 失败；G27 animation audio 轨道关键帧，`tests/g27_animation_audio.py` 36 项 0 失败；G28 音频播放查询/控制，`tests/g28_audio_playback.py` 51 项 0 失败；G29 音频效果器链重排，`tests/g29_audio_effect_order.py` 27 项 0 失败；G30 AnimationTree 过渡端点，`tests/g30_animation_transition_endpoints.py` 26 项 0 失败；G31 TileMap 随机填充，`tests/g31_tilemap_random_fill.py` 35 项 0 失败；G32 日志清空，`tests/g32_log_clear.py` 21 项 0 失败；G33 GridMap 随机填充，`tests/g33_gridmap_random_fill.py` 29 项 0 失败；G34 进程退出，`tests/g34_engine_quit.py` 16 项 0 失败；G35 legacy TileMap 多层批量，`tests/g35_tilemap_layers.py` 28 项 0 失败；G36 `engine.settings`，27 项 0 失败；G37 任务持久化，10 项 0 失败；G38 `editor.view`，28 项 0 失败；G39 嵌套 AnimationTree 与非 primitive 参数，17+9 项 0 失败；G40 导入设置 `resource.import_settings`，24 项 0 失败；G41 跨节点 TileMap/GridMap 批量，36 项 0 失败；G42 TileMap 地形自动铺设，34 项 0 失败；G43 外部事件订阅与实时日志推送，15 项 0 失败；G44 逐节点 TileMap/GridMap 批量，46 项 0 失败；G45 任务清理 `task.cleanup`，30 项 0 失败；G46 BlendTree 节点/连接编辑，47 项 0 失败；G47 任务归档，34 项 0 失败；G48 编辑器视口截图，headless 12 项 + 真窗口 22 项 0 失败；G49 2D 视口点击选择，headless 15 项 + 真窗口 15 项 0 失败；G50 3D 视口点击选择，headless 11 项 + 真窗口 11 项 0 失败；G51 2D/3D 视口框选，headless 16 项 + 真窗口 16 项 0 失败；G52 2D 视口拖拽，headless 13 项 + 真窗口 13 项 0 失败；G53 任务归档恢复，27 项 0 失败；G54 2D 视口缩放，headless 12 项 + 真窗口 12 项 0 失败；G55 3D 视口沿轴位移，headless 17 项 + 真窗口 17 项 0 失败；G56 3D 视口沿轴缩放，headless 20 项 + 真窗口 20 项 0 失败；G57 3D 沿轴旋转，headless 22 项 + 真窗口 22 项 0 失败；G58 3D 平面位移/缩放，headless 24 项 + 真窗口 24 项 0 失败；G59 多选 3D 位移/缩放/旋转，headless 26 项 + 真窗口 26 项 0 失败；G60 `editor.view click/select_box` 的 `additive` 追加选择，headless 36 项 + 真窗口 36 项 0 失败；G61 `editor.view lock/unlock/group/ungroup` 选择锁/组与 2D `edit_pivot/list_select`，headless 43 项 + 真窗口 43 项 0 失败；G62 `resource.import all=true` 全工程扫描，headless 23 项 + 真窗口 23 项 0 失败；G63 3D `list_select` 工具模式，headless 16 项 + 真窗口 16 项 0 失败；G64 十四项能力，headless 43 项 + 真窗口 44 项 0 失败；G65 统一引擎对象层（`engine.object attach/inspect` + 节点/资源/editor-only 单例借入），69 项 0 失败；G66 运行时操控层（`runtime.object` 游戏对象层、`runtime.command list/describe`、`runtime.input` key/mouse_button/mouse_motion/mouse_wheel），直接端点 60 项、工具层 26 项 0 失败；G67 游戏 UI 与拖拽（`runtime.ui query/click`、`runtime.input kind=drag`），直接端点 headless 43 项 + 真窗口 43 项、工具层 17 项 0 失败；G68 视觉与空间闭环（`runtime.capture` 每次刷新截图、`runtime.pick` 3D 物理拾取、`runtime.input` 组合键/手柄/`hold_ms`/路径拖拽、`runtime.wait` 条件轮询），直接端点 headless 36 项 + 真窗口 43 项、工具层 30 项 0 失败；G69 多视口（`runtime.capture/pick` 的 `viewport` 参数，指定 `SubViewport` 截图与 `find_world_3d()` 物理拾取），直接端点 headless 7 项 + 真窗口 9 项、工具层 7 项 0 失败；G70 多视口输入（`runtime.input` 的 `viewport` 参数与 `runtime.ui.click` 的 SubViewport Control，鼠标按目标视口归一化、子视口 `push_input`、每视口独立指针状态），直接端点 headless 15 项 + 真窗口 15 项、工具层 10 项 0 失败；G71 多视口输入补齐（`runtime.input/capture/pick` 接受 `SubViewportContainer`，容器坐标按 `stretch/shrink` 映射，key/keys/joypad 可定向注入，`action` 仍全局），直接端点 headless 32 项 + 真窗口 33 项、工具层 13 项 0 失败；G72–G82 已实现并验收：Workbench 写路径人工批准（20 项）、ChatStore 持久化（27 项）、上下文裁剪、计划-执行-验证、卡片化、G76 工具面 67→94（167 项）、G77 94→98、G78 98→100、G79 100→103、G80 103→105（network 21、export 11）、G81 外部桥与带 agent 导出（export-agent 14）、G82 单条读 7.02→0.85 ms 与 snapshot opt-in 去重（22 项，全量回归见 `docs/88`）；G83/G84 参数 enum/描述、snapshot 默认 compact、`scene.batch atomic` 与确定性拖拽；G85 引擎覆盖复核并补 `runtime.scene`（G4 37/0、工具层 26/0，见 `docs/90`）；v1/v2 对比见 `docs/14`，G11 性能结论见 `docs/16`，G12 性能结论见 `docs/17`，G13 稳健性结论见 `docs/18`，G14 动画结论见 `docs/19`，G15 tilemap/gridmap 结论见 `docs/20`，G16 音频结论见 `docs/21`，G17 材质结论见 `docs/22`，G18 日志结论见 `docs/23`，G19 脚本/日志文件结论见 `docs/24`，G20 engine 结论见 `docs/25`，G21 编辑器 UI 结论见 `docs/26`，G22 动画播放结论见 `docs/27`，G23 持久对象结论见 `docs/28`，G24 音频效果器参数/send 结论见 `docs/29`，G25 AnimationTree 结论见 `docs/30`，G26 AnimationTree 图编辑结论见 `docs/31`，G27 animation audio key 结论见 `docs/32`，G28 音频播放结论见 `docs/33`，G29 效果器链重排结论见 `docs/34`，G30/G31 过渡端点与随机填充结论见 `docs/35`，G32 日志清空结论见 `docs/36`，G33 GridMap 随机填充结论见 `docs/37`，G34 进程退出结论见 `docs/38`，G35 多层批量结论见 `docs/39`，G36 项目设置结论见 `docs/40`，G37 任务持久化结论见 `docs/41`，G38 编辑器视图结论见 `docs/42`，G39 嵌套动画结论见 `docs/43`，G40 导入设置结论见 `docs/44`，G41 跨节点批量结论见 `docs/45`，G42 地形铺设结论见 `docs/46`，G43 事件订阅结论见 `docs/47`，G44 逐节点批量结论见 `docs/48`，G45 任务清理结论见 `docs/49`，G46 BlendTree 编辑结论见 `docs/50`，G47 任务归档结论见 `docs/51`，G48 截图结论见 `docs/52`，G49 视口点击结论见 `docs/53`，G50 3D 点击结论见 `docs/54`，G51 框选结论见 `docs/55`，G52 拖拽结论见 `docs/56`，G53 归档恢复结论见 `docs/57`，G54 2D 缩放结论见 `docs/58`，G55 3D 位移结论见 `docs/59`，G56 3D 缩放结论见 `docs/60`，G57 3D 旋转结论见 `docs/61`，G58 3D 平面变换结论见 `docs/62`，G59 多选 3D 变换结论见 `docs/63`，G60 追加选择结论见 `docs/64`，G61 选择锁/组结论见 `docs/65`，G62 全工程导入结论见 `docs/66`，G63 3D list_select 结论见 `docs/67`，G64 十四项能力结论见 `docs/68`，G65 统一对象层结论见 `docs/69`；G94 场景创建/信号等待见 `docs/99`（43/0）；G95 资源压缩见 `docs/100`（15/0）。G96 跨场景场景图事务见 `docs/101`（24/0）；G97 旋转/缩放确定性拖拽见 `docs/102`（21/0）；G98 真模型端到端见 `docs/103`（`tests/real_model_e2e.py`，真实网关六任务 headless 连续 3 次 27/0 + headful 1 次 27/0，opt-in，不跑 CI）。G99 引擎内 LLM 视觉见 `docs/104`（截图时自动补 `include_image` + 请求级 `image_url` + 入队多图预算；`tests/g99_llm_vision.py` 三阶段 30/0，真实模型 `--headful --vision` 33/0；headless 截图仍拒绝）。G100 可玩垂直切片见 `docs/105`（`tests/fixtures/g100-project`，真游戏进程 headless 50/0、真窗口 53/0、无作弊机器人 10/0 连续通关；工具面仍 117/12，未新增产品工具；无导出模板、未做真人试玩）。G101 专业下限见 `docs/106`（`tests/fixtures/g101-project`，8 波/双 boss/5–8 分钟；headless 73/0、headful 79/0；**导出 release 包 421.8 s 真实通关：wave 8 / HP 90 / score 94,320 / TIME 07:01.8（`g101_autoplay.py` 12/0）**；导出 16/0 + 干净目录 selftest 24/0；editor 构建 kiter 423.4 s 为历史记录，最终证据改用发布包；背景音乐因 4.8.beta 长 WAV 原生崩溃默认关闭，只保留 SFX；真人试玩仍未完成，见 `docs/107`）。本轮构建产物已清理（E 盘构建树、对象缓存、临时测试目录与旧二进制备份已删除）；需要验收时重新构建，D 盘现有空间。

G102 Agent 判断层见 `docs/108`：项目根 `.agent/{design.md,style.md,assets.toml,decisions.log}` 由 `AgentHost::design_memory()` 读取并注入 `llm_context_ambient()`；G101 夹具已带真实约束。侧车 `tools/sim_sweep.py`（固定 seed/超时/结果 JSON 的批量仿真与 min/max/mean）、`tools/visual_diff.py`（纯标准库 PNG 解码、像素/bbox/红色 overlay）、`tools/gameplay_graph.py`（quest/dialogue/encounter/state 流程校验与 Mermaid）、`tools/qa_gate.py`（cmd/visual_diff/json_threshold/json_keys 四类检查）已落地；`tests/g102_judgment.py` 10/10、`tools/qa_gate.py --config tests/fixtures/g101-project/qa/g101-light.json` PASS、真机 headless 探针读到四份记忆。工具面仍 117/12，未新增产品工具。边界：像素 diff 不评价“好不好看”，sim 不改游戏参数，内容图不生成运行时系统，真人试玩仍为空。

G103 试玩证据与引擎知识见 `docs/109`：`tools/godot_docs.py` 从 833 个 `doc/classes/*.xml` 建索引并导出 59 类速查；`tools/input_trace.py` 做 bridge 级录制/回放（默认只比 assert，`--digests` 才比回包）；`tools/playtest.py` 把事件 JSON/JSONL 变成时长/胜率/DPS/命中/波次指标；`tools/ui_audit.py` 查字号/越界/溢出/重叠/HUD 覆盖，`runtime.ui` 已补 `font_size/font_color`；`tools/asset_audit.py` 与 `tools/project_graph.py` 查资产账本和场景/资源依赖；`qa_gate` 扩为八类检查。G103 真机证据：G101 `--g101-seed=42 --g101-difficulty=HARD` 自检 24/24 PASS；点 START 的 trace 两次独立进程回放 `COMPARE_OK=True`；G101 UI 16 控件 `issues=[]`；资产 `actual=36`、工程图 `missing=[] cycles=[]`；`tests/g103_tools.py` 7/7。工具面仍 117/12。

G86 补四类硬缺口：`runtime.object` add/remove/reparent、`workspace.read mode=bytes` + `workspace.batch write`、`engine.settings scope=editor`、`runtime.stats` 系统信息；工具面仍 106、T3 23；G66 直接 72/0、工具层 36/0，G82 36/0，G36 27/0，G64 53/0、G65 75/0、G76 167/0、G80 21/0，见 `docs/91-g86-engine-gap-closure.md`。G87 补 Image/Texture 像素编辑与 ArrayMesh 表面编辑：`image.mutate` 12 个 action、`mesh.mutate` 7 个 action，保存与 mesh.clear 走动态确认门；工具面 106→108、T3 23、能力位仍 12；`tests/g87_image_mesh.py` 34/0，G64 53/0、G65 75/0、G76 167/0、G80 21/0，见 `docs/92-g87-image-mesh.md`。G88 补 Skeleton/GI/Mesh surface/受限游戏脚本：`skeleton.mutate`（get/add_bone/set/reset/clear/skin_create，UndoRedo 全骨骼快照恢复）、`gi.bake`（LightmapGI .lmbake 质量与覆盖门、VoxelGI 64/128/256/512，节点属性撤销）、`mesh.mutate` 新增 remove_surface/set_material 与 `material_path`、`runtime.script`（debug build + `res://` `.gd` + T3 确认门，单方法调用）；工具面 108→111、T3 23→24、能力位仍 12；`tests/g88_engine_surface.py` 44/0、`tests/g88_runtime_script.py` 13/0，G64 53/0、G65 75/0、G76 167/0、G80 21/0、G87 34/0、G81 export-agent 14/0，见 `docs/93-g88-skeleton-gi-script.md`。G89 补运行时音频/动画：`runtime.audio`（总线 state/bus 与三种 AudioStreamPlayer 的 play/stop，T3、dry-run、确认门）与 `runtime.animation`（AnimationPlayer state/play/seek/stop/queue），工具面 111→113、T3 24→26、能力位仍 12；`tests/g89_runtime_audio_animation.py` 29/0，G64 53/0、G65 75/0、G76 167/0、G80 21/0、G88 44/0、G81 export-agent 14/0，见 `docs/94-g89-runtime-audio-animation.md`。G90 把 `runtime.animation` 扩到 AnimationTree：`tree_state/tree_set/tree_start/tree_travel/tree_next/tree_stop`，参数类型校验、dry-run、动态确认与根状态机控制；工具面仍 113、T3 26、能力位仍 12；`tests/g90_runtime_animation_tree.py` 32/0，G89 29/0，见 `docs/95-g90-runtime-animation-tree.md`。G91 补 MultiMesh 资源语义：`multimesh.mutate` 的 create/load/get/set/instances_set/clear/save，批量实例变换/颜色/自定义数据、格式前置检查、确认门与保存；工具面 113→114、T2 50、T3 26、能力位仍 12；窗口真机 35/0（headless 32/0，5 项渲染回读跳过），见 `docs/96-g91-multimesh.md`。G92 补 `scene.mutate` 的 `duplicate`：复制当前编辑场景任意非根子树（组/脚本/信号/子节点），支持显式父节点、根属性覆盖、重名自动后缀、dry-run 与单 action Undo/Redo；工具面仍 114、T2 50、T3 26、能力位 12；`tests/g92_scene_duplicate.py` headless/窗口各 27/0，G3 187/0、G64 53/0、G65 75/0、G76 167/0，见 `docs/97-g92-scene-duplicate.md`。G93 补 `curve.mutate` 与 `scene.signal`：Curve/Curve2D/Curve3D 创建、点批量替换/增删、采样、保存/清空确认门；编辑场景节点信号存在性/参数个数校验、dry-run 与实际发射；工具面 114→116、T2 51、T3 27、能力位 12；`tests/g93_curve_signal.py` headless/窗口各 54/0，G3 187/0、G64 53/0、G65 75/0、G76 167/0、G80 21/0、G88 44/0、G91 32/0、G92 27/0，见 `docs/98-g93-curve-signal.md`。当前工具面是 **123 个产品工具 / 12 个能力位（T1 40 / T2 55 / T3 28）**。后续维护规则：

1. 任何新工具先改 `specs/tools/*.toml`，跑 `tools/gen-tool-specs.py`，再改 C++；
2. 每次改动跑 `python tools/check.py` + 对应真机回归，附命令、通过数和原始日志路径；
3. G7 外部入口仍是本地 NDJSON，不是标准 MCP transport；要接标准 MCP 客户端时另写适配器，不改引擎内工具路径；
4. 发布包必须在**提交之后**用 `python tools/package.py --with-exe` 重建，manifest 的 commit 才是最终提交；包内 `tests/g7_external.py`、`tests/g8_editor_task.py`、`tests/g9_task_loop.py`、`tests/g10_task_verify.py`、`tests/g11_workflow.py`、`tests/g12_compact.py`、`tests/g13_external_robust.py`、`tests/g14_animation.py`、`tests/g15_tilemap.py`、`tests/g16_audio.py`、`tests/g17_material.py`、`tests/g18_logs.py`、`tests/g19_script.py` 、`tests/g20_engine.py`、`tests/g21_editor_ui.py`、`tests/g22_animation_playback.py`、`tests/g23_engine_object.py`、`tests/g24_audio_effects.py` 与 `tests/g25_animation_tree.py`、`tests/g26_animation_tree_graph.py`、`tests/g27_animation_audio.py`、`tests/g28_audio_playback.py`、`tests/g29_audio_effect_order.py`、`tests/g30_animation_transition_endpoints.py`、`tests/g31_tilemap_random_fill.py`、`tests/g63_editor_list_select_3d.py`、`tests/g64_fourteen_capabilities.py` 都要复跑。
