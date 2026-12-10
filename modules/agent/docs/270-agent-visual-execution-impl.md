# 270 — 执行舞台：内联可视化落地

> 状态：**P1–P4 主体完成（本机真窗口验收），P3 的浮动剧场三栏、Dock ≥640px 内嵌执行/画面/轨道三列、8fps 实时画面、2D/3D 节点级空间叠加（2D 自定义几何精确多边形、3D `MeshInstance3D` 顶点凸包、普通父节点递归合并子级可视范围、Sprite/AnimatedSprite/CollisionShape2D 覆盖、角点手柄与悬停高亮）、Dock 内联预览节点框、模型可见节点框、节点点选与镜头定位、跨重启历史索引已落地**。把 `docs/269` 的“执行舞台”落到 Godot 右栏：固定在对话上方、不随聊天滚动，默认展开、可收起；只读投影，不增加模型调用，不新增工具面。

![真窗口执行舞台：场景舞台、目标、效果、改前/改后、撤销号与最近调用](evidence/g273/g273-execution-stage.png)

![右栏放大：舞台、效果 pill 与聊天工具卡](evidence/g273/g273-execution-stage-dock.png)

## 1. 做了什么

| 层 | 实现 |
|---|---|
| 布局 | `chat_main` 中 `gameContextBar` 之后、`ChatBodyScroll` 之前插入 `ExecutionStage`；不放进滚动体，聊天滚到底时舞台仍在 |
| Dock 三列 | `ExecutionStage` 内预建 `ExecutionStageColumns`（执行 / 画面 / 轨道）与紧凑 `ExecutionStageContent`；宽度 ≥640px 时把同一批控件重父化到三列，窄栏仍在原单列布局，历史选择、预览纹理和测试探针在切换中保持 |
| 投影 | `engine/modules/agent/visual/execution_presentation.{h,cpp}`，输入 `LlmAgent::state()` + `task` + `ChatPresentation` 卡片 + 子代理/队列 + `AgentHost` 的 `execution` 证据，输出 `visible/status/stage_kind/tool/target/effects/nodes/preview/before/after/compare/evidence/timeline/team/lanes/approval` |
| 舞台类型 | 按 `actor.role + tool` 选 8 类标签：场景 / 动画 / 音频 / 界面 / 代码 / 运行 / 团队 / 文本；当前只换标签和证据重点，不复制 8 套控件 |
| UI | `ExecutionStage` + 状态徽标 + 岗位舞台标签 + 步骤/角色/团队元信息 + 目标 + 效果 pill（`+新增 / ~修改 / -删除`）+ 改前/改后缩略图 + 证据行 + 最近调用 + 团队泳道 + 收起/展开 |
| 预览 | 复用工具卡 `image_path` 与 `_load_preview_texture_cached()`；点击缩略图走原有 `CardDetailsDialog`；图片不可读时显示缺失原因，不伪造画面 |
| 自动前后帧 | 新增 `visual/preview_service.{h,cpp}`；`scene.open` 后抓基线，scene/resource 写前取 `before`，写后延迟 2 帧抓 `after`；按编辑器当前主屏选 2D/3D 视口；不嵌套 `Main::iteration()`，不抢输入 |
| 画面有效性 | 480px 宽、PNG；纯色/黑屏帧标记 `uniform_frame` 不当作证据；headless 直接 `unavailable`，不抓帧 |
| 对比 | “看改前 / 看改后”即时换纹理；只换图，不撤销、不调用工具；改前/改后各有独立文件 |
| 审批 | 当前工具优先取 `pending_approval`，状态“等待批准”，显示“将写入 …”，预览冻结在改前帧；批准仍走原确认门，不在舞台里造第二套令牌 |
| 团队泳道 | 头部显示人数/步骤；舞台底部按 `parent_id` 深度列出主代理 + 子代理/队列，状态用 `● ✓ ✗ ⏳ ‖`，带角色、步数、最近工具与任务摘要 |
| 证据带 | 显示 `改前 / 改后 / 撤销 #N`；失败保留最后一帧好画面并显示错误徽标 |
| 证据包 | “证据包”按钮把 `before.png` / `after.png` / `evidence.json`（执行状态、卡片、任务、泳道、舞台投影）写到 `user://agent/visual/<project-key>/<chat>/evidence-<ts>/`；同时把最多 12 条历史前后帧复制到 `history/`，JSON 带 `history` 数组；只读，不调工具 |
| 浮动剧场 | 舞台底部“打开执行剧场”弹出独立 `Window`（1180×720，可缩放）；三栏布局：左侧执行信息/证据、中间大画面、右侧最近调用/团队泳道；岗位/状态/步数、对比与证据包与内联舞台同源；隐藏时停止实时抓帧，打开时同步一次 |
| 实时画面 | 剧场可见且未进入历史回放/审批冻结/“看改前”时，按 125ms（约 8fps）抓当前编辑器视口，直接更新 `ImageTexture`，不写盘、不调工具；可“暂停实时/恢复实时”，切到历史、冻结或改前对比时自动暂停；抓帧失败只在徽标显示原因，不覆盖最后一张好画面 |
| 2D/3D 节点叠加 | `ExecutionPresentation` 从最后一条写工具参数提取 `node_paths`（最多 16 条）；`PreviewService::project_editor_nodes()` 统一输出归一化 `points`（保留 `rect` 兼容）。3D：`MeshInstance3D` 优先读各 surface 顶点（最多 2048 点）做世界变换、投影和屏幕空间凸包；无网格时用 `VisualInstance3D::get_aabb()` 的世界 AABB；普通 `Node3D` 递归合并深度 ≤16、最多 256 个后代的可视 AABB，只有整棵子树都没有可视物时才画 0.16m 原点标记。2D：`Polygon2D` / `CollisionPolygon2D` 保留点序，`Line2D` / `Path2D` 取点后凸包（两点线补 2.5px 厚度），`Control` 用 `size`，`Sprite2D` / `AnimatedSprite2D` 用 `get_anchorable_rect()` 的当前帧矩形；`CollisionShape2D` 圆/胶囊/线段/凸多边形按真实轮廓，凹多边形取线段点后凸包，矩形/世界边界/射线回退引擎矩形；`TileMapLayer` / 旧 `TileMap` 用 `get_used_rect()` 首末单元格中心加半格；普通 `Node2D` 递归合并子 `CanvasItem` 轮廓（深度 ≤16、最多 256 个后代）；全部乘 `global_canvas_transform * item global_transform`。`AgentExecutionOverlay` 的 `NodeBoxView` 按真实多边形绘制蓝框+节点名，≤12 个角点画角点手柄，悬停加粗描边/提亮填充；剧场按 `KEEP_ASPECT_COVERED`、Dock 内联按 `fit_contain` 映射，小于 26×16 放大到可读；暂停/历史/冻结/改前/抓帧失败时清空 |
| Dock 内联节点框 | `_build_execution_stage()` 在 `ExecutionStagePreview` 上创建 `ExecutionStageOverlay`（`fit_contain=true`）；`_render_execution_stage()` 在预览来自 `editor.view` 截图或与自动 `after` 帧一致、且无历史/冻结/看改前时调用 `project_editor_nodes()` 并 `set_boxes()`，否则清空；预览控件尺寸变化通过 `resized` 信号重排 |
| Agent 可见节点框 | `LlmAgent::_call_tool()` 记录最近一次成功 `scene.*` 写操作的 `node_paths`；之后模型调用 `editor.view screenshot` 时自动补 `agent_stage=true` 与这些路径。`editor.view` 在相机仍处于截图状态时调用 `PreviewService::decorate_image_with_nodes()`，把同一套蓝框/半透明填充/角点手柄画到内存副本，仅用于 `data.base64`；`save_to` 的原图保持干净。工具新增 `agent_stage` / `node_paths` 参数，固定视角不投影并返回 `agent_stage_reason`；`data.agent_box_rects` 返回 `{label,path,rect,points}` 便于验收和排障。`llm_state.visual_node_paths` 暴露当前跟踪路径供验收 |
| 2D 精确命中 | `NodeBoxView::has_point()` 与 `gui_input` 都用点在多边形内判断；旋转/斜切或 `Polygon2D` 自定义几何只有点在真实轮廓内才触发选择，外接矩形角上的点击不再误选 |
| 节点点选 | 左栏“选中改动”按钮与实时画面蓝框都调用 `PreviewService::select_editor_nodes()`：路径相对 edited scene root 解析，`EditorSelection::clear()` 后逐个 `add_node()`；只改变编辑器选择，不改场景、不进撤销栈、不移动节点。蓝框路径写成 `Main/AgentStage2D` 形式，不暴露 `@EditorNode` 内部容器路径 |
| 镜头定位 | “定位改动”按钮和蓝框双击调用 `PreviewService::focus_editor_nodes()`：先选中节点，再按当前主屏调用 `Node3DEditorViewport::focus_selection()` 或 `CanvasItemEditor::focus_selection()`；只改选择和镜头，不改场景、不进撤销栈。主屏不是 2D/3D 时返回 `viewport_unavailable`，选择仍保留 |
| 跨重启历史 | `PreviewService::save_execution_history()` / `load_execution_history()` 把每个会话的 `state` 与最多 12 条 before/after 元数据写入 `user://agent/visual/<project-key>/<chat>/execution.json`；`project-key` 是工程根路径的 SHA-256 前 12 位，避免不同工程都叫 `chat_1` 时互相读取/覆盖证据；原子写临时文件再重命名，不存图片字节；`AgentHost` 在初始化、新建/切换会话、视觉写入和工具状态更新时保存/加载，读取时过滤已删除的预览图并标记缺失 after |
| 历史回放 | 每次视觉写入保留一条 `before/after` 记录（会话内最多 12 条）；舞台和剧场各有一个“历史”下拉，切到旧调用只换画面、证据和对比，不重跑工具、不撤销；新写入到达时自动回到“最新画面” |
| 清理 | `PreviewService::cleanup_old_previews(7)` 懒清理当前工程 `user://agent/visual/<project-key>/` 下超过 7 天的预览/证据文件，只在目录变空时删目录；首次抓帧触发一次，失败静默 |
| 刷新 | 纳入现有 dock 刷新节奏（约 0.5 秒）；用投影 JSON + 图片 mtime/size 做签名，避免每帧重建控件；对比按钮单独即时更新纹理 |

## 2. 不做的事

- 不替换 Godot 3D 视口，不把编辑器相机嵌进停靠面板；舞台只看截图/证据。
- 不自动录视频，不自动上传画面；图片仍由 `editor.view` / `runtime.capture` 产生，只有模型主动截图且视觉开启时才把带框副本放进本轮视觉消息。
- 不重放工具副作用；时间线、证据包只读。
- Dock 内嵌三列只在宽度 ≥640px 时启用；普通右栏仍保持单列紧凑舞台，避免重排整个右侧 Dock、破坏聊天/输入节奏。内联舞台只在预览本身是 `editor.view` 截图（或与自动 `after` 帧同一路径）时叠加节点框，普通图片证据不叠加，避免把无关像素当视口坐标。
- 不做“回放时重跑工具”的伪时间旅行；历史回放只读内存里的前后帧，不重放写操作。

## 3. 验收

`tests/g273_visual_execution.py` 用确定性 SSE 驱动真实编辑器：

1. `scene.open` 打开夹具场景；
2. `scene.mutate` 创建 `AgentStageCrate`，紧接着第二次 `scene.mutate` 创建 `AgentStageCrate2`（验证快速连续写入时前一次 after 不丢、历史出现两条）；
3. `workspace.read` 读取 64×40 PNG（验证预览纹理）；
4. 断言舞台可见、父节点是 `ChatMain`、场景舞台标签、工具/目标/效果/时间线、缩略图、详情弹窗、收起/展开；默认窄栏断言 `ExecutionStageColumns` 隐藏，把 `ExecutionStage` 最小宽度抬到 720px 后断言三列可见、预览在 `ExecutionStageCenter`、左栏含执行文本、右栏含历史/剧场按钮；
5. 真窗口模式额外断言 `改前 / 改后 / 撤销`、对比按钮、点击后“看改后”、证据包 JSON 落盘与 `history/` 文件；
6. 真窗口模式断言剧场三栏（左执行 / 中画面 / 右轨道）、实时徽标为 `LIVE 8fps`，并验证暂停/恢复与“看改前/看改后”互斥；切换到历史调用后提示含“历史”，再切回“最新画面”恢复实时并截图；
7. 真窗口模式断言 `ExecutionTheaterOverlay` 存在、可见、至少一个节点框，且框尺寸 ≥26×16、标签为最后创建的 `AgentStageCrate2`，`polygon_points` 至少 4 个点；同一轮 `set` 预置的 `MeshInstance3D AgentMeshCrate`（SphereMesh）也应有节点框，且其投影凸包点数 >10，证明 3D 走的是 mesh 顶点而不是 AABB 八角；按“选中改动”、直接触发蓝框 `gui_input`、以及用 `Window::push_input()` 走真实 GUI 命中，三种路径都断言 `EditorSelection` 命中 `AgentStageCrate2`；再按“定位改动”和双击蓝框，断言选择保留且视图定位调用未报错；
8. 真窗口模式再开一个新会话切到 2D：mock 打开 `main_2d.tscn`、创建带 `rotation=0.42`、`pivot_offset=(180,100)` 的 `ColorRect AgentStage2D`，并对预置的 5 点 `Polygon2D AgentPolygon` 做一次 `scene.mutate set`；断言 2D 画面、`points` 为 4 个角点、顶边/左边在屏幕上有斜率、至少一个节点框有 5 个自定义点、外接矩形角点点击不选中、真实四边形中心点击选中，同样验证按钮、真实命中点选与镜头定位，保存 2D 剧场截图；
9. 真窗口模式再开一个 `g273-inline` 会话：mock 打开场景、创建 `AgentInlineCrate`、调用 `editor.view screenshot` 把真实 3D 视口存到 `user://agent/screenshots/g273-inline.png`；断言内联 `ExecutionStageOverlay` 可见、至少一个节点框、节点标签/多边形点集存在，并保存 `g273-execution-stage-inline.png`；同时断言 `llm_state.visual_node_paths` 已记录该节点，且历史里的工具结果文本含 `agent_stage=true`、`agent_boxes=1` 与该节点路径，证明自动注入生效；再以显式 `agent_stage=true, node_paths=[AgentInlineCrate]` 直接调用 `editor.view screenshot`，把 `data.base64` 解码成图片与磁盘原图逐像素比较，至少 5 个采样点不同，证明模型拿到的副本带蓝框而原图保持干净，另存 `g273-agent-stage.png`；再对夹具里隐藏的普通 `Node3D AgentPivot`（可视 BoxMesh 在子节点 `AgentPivotMesh`）截图，断言 `agent_box_rects` 中该路径的归一化框宽 >0.05、高 >0.04，证明父节点合并了子级可视范围而不是画 0.16m 原点标记；2D 会话同法对隐藏的 `Node2D Agent2DPivot`（子节点多边形）截图，断言框宽/高 >0.08，证明 `Node2D` 递归合并子级轮廓；两处同时断言 `handle_count` 与多边形点数一致，证明角点手柄已布局。
10. `tests/g274_visual_persistence.py` 用隔离的 `APPDATA` 和固定项目路径跑两次编辑器：第一次写入 `execution.json`，第二次只选旧会话重启，断言 `history`、`stage.history`、`after_call_id`、`tool` 和旧画面都能恢复，且第二次不执行工具。

结果：G273 真窗口 **99/99 PASS、0 FAIL**，headless PASS；含实时暂停/恢复、改前静态对比、历史回放互斥、Dock 宽栏三列、3D `MeshInstance3D` 顶点凸包与 `CSGBox3D` AABB 回退、普通 3D/2D 父节点递归合并子级、2D 旋转四边形与 5 点自定义多边形、圆/胶囊/线段/凸/凹 `CollisionShape2D` 真实轮廓、`TileMapLayer` used rect、9 条节点路径同屏、角点拒绝/中心命中、角点手柄、按钮/点击/真实命中点选、镜头定位、内联 Dock 节点框、模型可见节点框与 2D/3D 剧场断言。G274 跨重启 **9/9 marker PASS**（`chat_3`，1 条历史恢复）。7 天清理用“10 天前 mtime 的临时预览目录”在真窗口首帧后验证为已删除。真窗口截图 `docs/evidence/g273/g273-execution-stage.png`（宽栏三列）、`g273-execution-stage-inline.png`（内联预览叠加 `AgentInlineCrate`）、`g273-agent-stage.png`（模型收到的带框副本）、`g273-execution-theater.png`（3D 蓝框 `AgentStageCrate2` / `AgentMeshCrate`）与 `g274-execution-theater-2d.png`（旋转 2D 四边形 `AgentStage2D` + 5 点 `AgentPolygon`）。`tools/check.py` 仍为 122 工具 / 12 能力位 / 23 岗位 / 57 包 / 196 Python 文件全 OK；G269 45/0、G270 56/0。

真实模型 opt-in（本机网关 `auto/deepseek-v4.1-flash`）：

- `g236_real_image.py --headless`：**10/10 PASS**，真实模型收到图片并回答红色，历史不保留 base64。
- `real_model_e2e.py --headful --vision`：**PASS**，模型主动截图、`images_sent>=1`、无丢弃、截图存在、回答红色。
- `real_model_e2e.py --headful --overlay`：**PASS**，探针先放左右两个灰盒子，模型只对右侧盒子做一次 `scene.mutate set`，再截图；工具结果含 `agent_boxes=1` 与 `AgentOverlayRight`，模型回答“右”，证明自动叠加不仅画在 UI 上，也真实进入模型视觉上下文。

## 4. 边界

- 本轮模型是 mock，只证明 UI/投影/工具结果/带框副本闭环，不证明真实 LLM 会主动调用截图工具或正确理解框；真实视觉链路仍需 `llm_vision` 复验。
- 自动前后帧只覆盖 `scene.write` / `resource.write`，不覆盖纯文本 `workspace.write`（文本差异仍由工具卡承担）。
- 基线帧在 `scene.open` 后抓取；如果编辑器窗口尚未完成首帧绘制，该次 before 标记 `uniform_frame`，舞台隐藏对比而不是显示黑图。
- 团队泳道有数据与 UI，但本轮 G273 未造 orchestrator + 2 子代理场景；完整团队回归仍用 G269/G270。
- 舞台刷新跟随 dock 的 30 帧节拍，最坏约 0.5 秒延迟；对比按钮是即时的；实时画面只在浮动剧场打开时运行，约 125ms 一帧，未做独立 benchmarks 的 p95 预算。
- 实时画面抓的是编辑器当前 2D/3D 视口，不是再嵌一个视口；不抢输入。3D 框优先来自 `MeshInstance3D` 顶点投影凸包，无顶点时回退 `VisualInstance3D::get_aabb()`；普通 `Node3D` 递归合并后代 AABB（深度 ≤16、最多 256 个后代），没有可视后代才画原点标记。2D 框来自 `Polygon2D` / `CollisionPolygon2D` 原多边形、`Line2D` / `Path2D` 点集凸包、`Sprite2D` / `AnimatedSprite2D` 的当前帧矩形、`Control` 的 `size`、`CollisionShape2D` 的真实形状轮廓（圆/胶囊/线段/凸多边形；凹多边形用线段点凸包）、`TileMapLayer` / 旧 `TileMap` 的 used rect，普通 `Node2D` 递归合并子 `CanvasItem` 轮廓（深度 ≤16、最多 256 个后代）。凹多边形与 TileMap 是外层轮廓/轴对齐 used rect，不保证逐 tile 几何；世界边界和 `SeparationRayShape2D` 仍用引擎矩形。已删除、相机后或完全出屏的节点可能不画。Dock 内联只在 `editor.view` 截图或自动 `after` 帧上叠加，普通图片证据不画。蓝框单击只改变 `EditorSelection`；双击或“定位改动”才移动当前 2D/3D 编辑器镜头，不打开场景、不改节点。模型副本的框只在 `view=current` 时投影；固定 top/front/right/back 视角为避免相机恢复后坐标错位，不叠框并返回 `agent_stage_reason`；`save_to` 原图始终不带框。
- 历史回放持久化到 `user://agent/visual/<project-key>/<chat>/execution.json`，只含元数据和相对预览图路径，不含图片字节；最多 12 条，编辑器重启、新建/切换会话都会重新加载，缺失的预览图会被过滤或标记缺失 after。工程键来自工程根路径哈希，因此不同工程即使都有 `chat_1` 也不会互相读/写；索引只在本机用户目录，不跨机器同步；7 天清理仍按预览文件 mtime 懒执行，不清理仍被索引引用且未超期的文件。
- 7 天清理是首帧懒执行，不在编辑器启动时扫盘；会话删除时主动删预览目录仍未接入。
