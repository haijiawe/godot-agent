# 269 — Agent 可视化执行：边聊边看的执行舞台

> 状态：**P1–P4 主体已实现**，含浮动剧场三栏、8fps 实时画面、2D/3D 节点级空间叠加（2D 旋转/斜切与 `Polygon2D`/`Line2D`/`Path2D`/`CollisionPolygon2D` 自定义几何、`Sprite2D`/`AnimatedSprite2D`/`CollisionShape2D` 覆盖、3D `MeshInstance3D` 顶点凸包、普通 3D/2D 父节点递归合并子级可视范围、角点手柄与悬停高亮）、节点点选与镜头定位、12 条会话内/跨重启历史回放、证据包与 7 天清理；Dock 宽度 ≥640px 时切换为执行/画面/轨道三列，窄栏保持紧凑布局且内联预览也能叠加节点框。实现记录见 [270-agent-visual-execution-impl.md](270-agent-visual-execution-impl.md)。
> 本文定产品形态、数据契约和落地顺序；执行舞台已落到 `agent_dock.cpp`，已包含审批冻结、自动前后对比、团队泳道、岗位舞台标签、浮动执行剧场、历史回放、节点点选/定位与证据包。
> 目标不是再做一个“Agent 聊天皮肤”，而是让用户在 Godot 编辑器里**一边对话，一边看到世界发生了什么**：谁在执行、改了什么、为什么改、结果是否通过。

![执行舞台线框：固定在对话上方，审批时冻结在当前帧](evidence/g273/agent-visual-wireframe.png)

> 线框只表达信息层级与交互位置，不代表最终像素；真正的控件仍用 Godot `Control` 实现。

## 1. 结论

把可视化拆成**一个舞台、三条轨道**：

| 层 | 回答的问题 | 默认位置 |
|---|---|---|
| 执行舞台 | 现在改的是哪个场景/节点/资源，改前改后长什么样 | 对话上方，固定可见，可折叠 |
| 执行轨道 | 这一步是谁、用什么工具、花了多久、是否被批准 | 舞台下方，横向时间线 |
| 团队轨道 | 主代理派了哪些岗位、谁在跑、谁在等、谁失败 | 舞台右侧或时间线泳道 |
| 证据轨道 | 截图、Diff、运行帧、FPS、验收项、撤销序号 | 舞台底部，按需展开 |

五条不可丢的设计约束：

1. **聊天不消失**：舞台内联在对话页，不再要求“回到工作台”才能看执行。
2. **舞台不伪造**：只显示有事件、截图、Diff 或工具结果支撑的内容；没有证据就显示“未捕获”，不放装饰动画。
3. **回放不执行**：时间线回放只读历史，不重跑工具，不重放写操作。
4. **预览不上传**：截图只落 `user://agent/visual/`，模型要看图必须显式调用 `editor.view` / `runtime.capture`。
5. **不增加模型调用**：所有状态文案由确定性投影生成，不为可视化多花一次 token。

## 2. 现状与缺口

| 现状 | 证据 | 缺口 |
|---|---|---|
| 聊天卡片已经能显示消息、工具、计划、审批、错误 | `llm/chat_presentation.cpp` | 卡片是“文本结果”，看不到场景里的空间变化 |
| 工作台是任务 → 班组 → 队列 → 活动的纵向页 | `ui/agent_dock.cpp` 的 `workbench_surface` | 打开工作台会离开对话；不能边聊边看 |
| 最近调用只保留 64 条，逐轮 trace 只到 LLM 请求级 | `AgentHost::get_recent_calls`、`LlmAgent::state().trace` | 没有统一的 step/tool/subagent 因果时间线 |
| 已有截图和像素采样工具 | `editor.view action=screenshot`、`runtime.capture` | 只作为工具结果返回，没有成为持续的执行舞台 |
| 团队状态是文本行和队列行 | `_update_workbench_surface` | 看不出父子关系、泳道、当前岗位和并行冲突 |
| 审批卡在聊天流里 | `ChatApprovalAllow` / `ChatApprovalReject` | 审批与“将要改哪个节点/文件”没有空间对应 |

结论：底层“手”和“审批”已经够用，缺的是**把工具结果、场景状态和团队因果组织成可看的执行现场**。

## 3. 产品形态：一舞台三轨

### 3.1 窄栏（默认，右 Dock 约 520px）

```
┌ 智能体 · 对话 ─────────────────────────────┐
│ 会话头 / 场景 · 选中 · 脚本 上下文条          │
│ ┌ 执行舞台 ─────────────────────────────┐ │
│ │  [3D/2D 预览，16:9 裁切]               │ │
│ │  ● 运行中 2/4 · godot · scene.mutate   │ │
│ │  +2 节点  ~1 属性  undo #12            │ │
│ │  [跟随] [前后] [定位] [展开]            │ │
│ ├ 执行轨道 ─────────────────────────────┤ │
│ │ ● LLM 第2轮 → scene.mutate ✓ 84ms      │ │
│ │ ○ 等待批准：写入 3 个节点               │ │
│ └────────────────────────────────────────┘ │
│ 聊天卡片：用户 / 智能体 / 工具 / 审批         │
│ 输入框：描述要做的玩法…                       │
└─────────────────────────────────────────────┘
```

- 舞台默认高度 150–220px，按 Dock 宽度自适应；16:9 预览用 `TextureRect` 的 `expand` + `keep_aspect_covered` 裁切，不挤压聊天。
- 舞台可折叠成 42px 状态条：`● godot · scene.mutate · 2/4`，点击展开。
- 聊天滚动位置不因舞台刷新而跳动；舞台是独立 `PanelContainer`，不塞进 `RichTextLabel`。

### 3.2 宽栏 / 浮动（Dock ≥ 640px 或独立窗口）

```
┌ 对话 360px ─┬─ 执行舞台 flex ─────────┬─ 轨道 300px ─┐
│ 消息流      │  3D/2D 预览 + 叠加      │ 时间线       │
│ 工具卡      │  前后对比 / 节点树差异  │ 团队泳道     │
│ 输入框      │  审批 / 运行帧          │ 证据/成本    │
└─────────────┴─────────────────────────┴──────────────┘
```

- 宽栏不是“把窄栏拉宽”，而是把**聊天、舞台、轨道**拆成三列；聊天仍可滚动，舞台始终可见。Dock 自身宽度 ≥640px 时，`ExecutionStage` 内部的“执行 / 画面 / 轨道”三列直接切换，不新开窗口；聊天列仍保持原右栏输入节奏。
- 浮动“执行剧场”用 Godot `Window`，不重父化编辑器 3D 视口；内部仍使用截图纹理，避免输入被舞台抢走。

### 3.4 实时画面上的 2D/3D 节点叠加

剧场中栏的实时画面不仅是截图，还会在截图之上画出**当前最后一步写操作涉及的节点框**：

- 数据源：`ExecutionPresentation::build()` 从最后一条写工具的参数里提取完整节点路径（`scene.mutate` 的 `operations[].parent + name`、`scene.node.*` 的 `node_path`），输出 `node_paths`，最多 16 条。
- 3D 投影：`PreviewService::project_editor_nodes()` 在主屏当前 tab 为 `3D` 时取当前 3D 视口、相机和 edited scene root。`MeshInstance3D` 优先读各 surface 的顶点（最多 2048 点），变换到世界后投影并做屏幕空间凸包；没有可用顶点时回退 `VisualInstance3D::get_aabb()` 世界 AABB；普通 `Node3D` 递归合并后代可视 AABB（深度 ≤16、最多 256 个后代），整棵子树都无可视物时才画原点标记。输出归一化 `points`，不再只是外接矩形。
- 2D 投影：主屏为 `2D` 时取当前 2D 视口。`Polygon2D` / `CollisionPolygon2D` 保留原多边形点序，`Line2D` / `Path2D` 取点后做凸包（两点线补 2.5px 厚度）；`Control` 用 `size`，`Sprite2D` / `AnimatedSprite2D` 用 `get_anchorable_rect()` 的当前帧矩形。`CollisionShape2D` 按真实形状取轮廓：圆 24 点、胶囊 26 点、线段 4 点、凸多边形按顶点、凹多边形取所有线段点后做屏幕凸包；`RectangleShape2D`、世界边界和射线等仍用引擎给出的矩形。`TileMapLayer` / 旧 `TileMap` 用 `get_used_rect()` 的首末单元格中心加半格得到 used rect。普通 `Node2D` 递归合并子 `CanvasItem` 轮廓（深度 ≤16、最多 256 个后代）。所有点都乘 `viewport->get_global_canvas_transform() * item->get_global_transform()`，把编辑器的平移/缩放/旋转/斜切算进去（同时保留 `rect` 兼容字段）。
- 绘制：`AgentExecutionOverlay` 的 `NodeBoxView` 按真实多边形绘制半透明蓝底、亮蓝边框、标签和最多 12 个角点手柄；鼠标悬停时描边加粗、填充提亮。剧场按 `STRETCH_KEEP_ASPECT_COVERED` 映射，Dock 内联舞台按 `fit_contain` 映射，小于 26×16 的框会放大到可读尺寸。
- 命中：`NodeBoxView::has_point()` 和 `gui_input` 都用点在多边形内判断，旋转/斜切或自定义几何节点只有点在真实轮廓内才触发选择，不再按外接矩形误命中。
- 点选/定位：左栏“选中改动”按钮和实时画面上的蓝框都可以把对应节点加入编辑器选择；蓝框双击或“定位改动”会让当前 2D/3D 编辑器镜头框住节点。只改变选择和镜头，不改场景、不撤销、不移动节点。蓝框路径相对 edited scene root（如 `Main/AgentStage2D`），不暴露 `@EditorNode` 内部容器路径。历史回放时这两个动作隐藏，避免把历史画面误当成当前节点。
- 生命周期：只在实时画面、剧场可见、无历史回放、无审批冻结、未切“看改前”时更新；暂停、历史、改前和抓帧失败都会清空，避免静态帧上残留实时节点框。Dock 内联舞台同一套规则，只在预览来自 `editor.view` 截图或与自动抓取的 `after` 帧一致时叠加。
- 边界：非 2D/3D 场景、节点已删除、节点在相机后或完全出屏时跳过；3D 只有 `MeshInstance3D` 走顶点凸包，其他 `VisualInstance3D` 用 AABB，普通 `Node3D` 合并后代；2D 凹多边形和 TileMap used rect 是外层轮廓/轴对齐 used rect，不是逐 tile 或逐凹边的精确几何。

### 3.3 舞台的四个固定区

| 区 | 内容 | 不做什么 |
|---|---|---|
| 头 | 岗位徽标、状态、当前 step/tool、耗时、token/成本 | 不放模型头像、不放无意义动效 |
| 体 | 预览、节点树差异、Diff、运行帧、空态说明 | 不把截图 base64 塞进快照 |
| 脚 | 暂停/继续/单步/定位/前后对比/展开 | 不在舞台里直接执行写操作 |
| 证据带 | before/after、undo seq、验收项、错误码 | 不隐藏失败，不只显示绿色成功 |

## 4. 岗位自适应舞台

不做 23 套 UI。做 **8 种舞台渲染器**，由 `actor.role + tool + effect.kind` 选择；模型不参与选择。

| 渲染器 | 覆盖岗位 | 主画面 | 关键证据 | 可用动作 |
|---|---|---|---|---|
| `WorldStage` | godot / level / environment / art / tech-art / model-3d / concept | 3D/2D 视口、场景树、资源缩略图 | 节点增删改、Transform、材质、贴图 | 选中改动、定位改动、前后对比、打开场景 |
| `MotionStage` | animation | 动画时间线、曲线、帧条、SpriteFrames | 关键帧、FPS、循环、轨道 | 拖动预览、前后帧、播放片段 |
| `AudioStage` | audio | 波形、总线图、响度表 | 峰值、总线、效果器参数 | 试听 A/B、独奏、静音 |
| `InterfaceStage` | ui | 2D/UI 视口、锚点/边距框、九宫格 | 布局矩形、主题、字号 | 切换安全区、对比前后布局 |
| `CodeStage` | engine-dev / program-lead / server / performance / release | Diff、构建/测试控制台、帧图 | 文件、行号、错误、p95 | 跳到行、重跑测试、看 profile |
| `RuntimeStage` | qa / combat / designer / numeric | 游戏运行帧、HUD、FPS/帧时间图 | 断言、日志、输入事件、崩溃 | 暂停、单步、重跑、抓帧 |
| `TeamStage` | orchestrator | 团队图 + 队列 + 预算 | 父子关系、岗位、工具范围、token | 选泳道、暂停/取消、看报告 |
| `TextStage` | narrative / localization | 对话/本地化表、源文与译文 | 缺失键、长度、占位符 | 并排对比、跳到资源 |

选择规则：

```
renderer =
  effect.kind == "scene"      -> WorldStage
  effect.kind == "animation"  -> MotionStage
  effect.kind == "audio"      -> AudioStage
  effect.kind == "ui"         -> InterfaceStage
  effect.kind == "code"       -> CodeStage
  effect.kind == "runtime"    -> RuntimeStage
  effect.kind == "team"       -> TeamStage
  effect.kind == "text"       -> TextStage
  otherwise                   -> 按 actor.role 的默认舞台；仍未知则显示“事件列表”
```

这条规则必须放在 `ExecutionPresentation` 里，不能写在 UI 的条件分支里；否则以后加岗位会变成 23 个 `if`。

## 5. 视觉语法

| 语义 | 表现 | 备注 |
|---|---|---|
| 运行中 | 蓝色脉冲点 + 当前步骤条 | 只让“正在发生”动，历史不动 |
| 成功 | 绿色勾 + 时长 | 不把成功写成大段散文 |
| 等待批准 | 琥珀色暂停图标 + 前后对比 | 舞台冻结在当前帧 |
| 失败/超时 | 红色 `!` + 错误码 | 保留最后一帧好画面 |
| 被拒绝 | 灰色 `⊘` + 原因 | 不显示“已执行” |
| 节点新增 | 绿色 `+` 轮廓 | 颜色之外必须有 `+` 符号 |
| 节点修改 | 琥珀 `~` 轮廓 | 属性名列表可展开 |
| 节点删除 | 红色 `-` 轮廓/幽灵框 | 删除后无法截图时用删除前帧 |
| 子代理 | 独立泳道 + 父线连接 | 不画拟人头像 |
| 审批/撤销 | 锁图标 + `undo #N` | 与场景变更同序号 |

可访问性：

- 状态不能只靠颜色，必须有图标/文字。
- 遵循“减少动态效果”：关闭脉冲后只留静态状态点。
- 字号下限 9px（Dock 内），关键结论 11px；不做低于 8px 的“装饰性小字”。

## 6. 核心交互

| 场景 | 行为 | 安全边界 |
|---|---|---|
| 开始执行 | 舞台自动展开，进入“跟随”模式，显示当前 step/tool | 不自动切走用户当前编辑器页面 |
| 点工具卡 | 舞台聚焦该 `call_id`，时间线高亮，聊天不跳走 | 只读定位，不改场景 |
| 拖动前后对比 | 左 before / 右 after，键盘 `[` `]` 微调 | 只切换纹理，不触发撤销 |
| 等待批准 | 舞台冻结，显示“将写入”的节点/文件、before/after、undo 序号 | 批准前绝不落盘；批准仍走原确认门 |
| 执行失败 | 显示最后一帧好画面 + 错误徽标 + “跳到日志”/“重试这一步” | 重试仍走原工具重试，不绕过审批 |
| 团队并行 | 泳道按 `parent_id` 缩进；点击泳道过滤舞台与工具卡 | 只显示同 chat / 同项目；子代理预览不跨会话 |
| 完成 | 最终帧 + 验收清单 + “运行游戏” + “导出证据包” | 导出只读文件，不改工程 |
| 运行中插话 | 默认进入“下一轮队列”；“中断并发送”需在安全边界暂停 | 不把用户消息注入正在执行的工具参数 |

“运行中插话”是边聊边看的关键，但必须明确：

- 默认**不打断**当前工具；消息进入 `steering_queue`，当前轮结束后作为下一条 user 消息。
- 用户点“中断并发送”时，调用现有 `llm_cancel` / pause 语义，等当前工具返回后停止，不硬杀进程。
- 输入框在等待批准时仍可输入，但发送按钮显示“本轮结束后发送”，避免用户以为消息已经影响当前写操作。

## 7. 数据契约

### 7.1 事件

新增 `agent.*` 事件，保留现有 `tool` / `scene` 事件做兼容。事件只追加，不修改历史。

```json
{
  "seq": 142,
  "ts_ms": 1765286400123,
  "chat_id": "chat-3",
  "turn_id": "turn-3",
  "step_id": "step-2",
  "parent_id": "step-1",
  "type": "agent.tool.finished",
  "actor": {
    "kind": "subagent",
    "id": "sub-1",
    "role": "godot",
    "label": "Godot 工程师"
  },
  "tool": "scene.mutate",
  "status": "ok",
  "duration_ms": 84,
  "undo_seq": 12,
  "target": {
    "kind": "scene",
    "path": "res://main.tscn",
    "nodes": ["/root/Main/Box"]
  },
  "effect": {
    "added": 2,
    "modified": 1,
    "removed": 0,
    "properties": ["position", "material_override"]
  },
  "preview": {
    "before": "visual/142-before.png",
    "after": "visual/142-after.png",
    "width": 480,
    "height": 270
  },
  "approval": {"required": false},
  "tokens": {"prompt": 812, "completion": 96}
}
```

字段规则：

- `seq` 全局单调；`parent_id` 指向父 step/tool，团队泳道靠它连线。
- `target.path` 只放逻辑路径（`res://`、`/root/...`）；绝对路径只在本机 UI 解析，不进外部事件。
- `effect` 只放已确认的变更；工具没有返回结构化 diff 时留空，UI 不猜。
- `preview` 只放相对 token/path，不放 base64；大图落盘，事件只带引用。
- `status` 统一 `pending|running|ok|failed|rejected|timeout|cancelled`。

事件类型：

| 事件 | 产生点 | 用途 |
|---|---|---|
| `agent.turn.started` | `LlmAgent` 开始一轮 | 时间线起点 |
| `agent.llm.round` | 每次 HTTP/SSE 请求前后 | 区分“想”和“做” |
| `agent.plan.updated` | `TaskStore` / `PlanRunner` | 计划步骤泳道 |
| `agent.tool.started` | `_call_tool` 之前 | 舞台提前进入 running |
| `agent.tool.finished` | `_finalize_tool_call` | 结果、耗时、undo |
| `agent.approval.requested` | `pending_approval` 设置 | 舞台冻结、审批卡 |
| `agent.approval.decided` | approve/reject | 结果与偏好 |
| `agent.subagent.updated` | spawn/wait/pause/resume/done | 团队泳道 |
| `agent.team.queue` | enqueue/dispatch/auto_resume | 排队与并行 |
| `agent.preview.ready` | `PreviewService` 捕获完成 | 截图引用 |
| `agent.run.finished` | 终止状态 | 最终帧、验收、证据包 |
| `agent.error` | 失败/超时/取消 | 错误轨道 |

### 7.2 投影

新增纯函数 `ExecutionPresentation::build(events, task, approvals, focus)`，输出 UI 只读模型：

```json
{
  "header": {
    "role": "godot",
    "status": "running",
    "step": "2/4",
    "tool": "scene.mutate",
    "elapsed_ms": 1240,
    "tokens": 908,
    "cost_usd": 0.0007,
    "follow": true
  },
  "stage": {
    "kind": "scene3d",
    "before": "visual/142-before.png",
    "after": "visual/142-after.png",
    "overlays": [
      {"node": "/root/Main/Box", "change": "modified", "color": "amber"},
      {"node": "/root/Main/Platform", "change": "added", "color": "green"}
    ],
    "empty_reason": ""
  },
  "timeline": {
    "lanes": [
      {"id": "root", "label": "主代理", "role": "orchestrator", "items": []},
      {"id": "sub-1", "label": "Godot 工程师", "role": "godot", "items": []}
    ]
  },
  "evidence": [
    {"kind": "screenshot", "path": "visual/142-after.png"},
    {"kind": "diff", "path": "res://main.tscn", "lines": 12},
    {"kind": "acceptance", "passed": 2, "total": 3}
  ],
  "actions": [
    {"id": "pause", "enabled": true},
    {"id": "focus", "enabled": true},
    {"id": "revert", "enabled": false}
  ]
}
```

这个投影同时供 `AgentDock` 和外部 `agent/ui_state` 使用；外部前端不自己拼事件。

### 7.3 预览存储

| 项 | 规则 |
|---|---|
| 目录 | `user://agent/visual/<project-key>/<chat_id>/<seq>-<kind>.png`；`project-key` 是工程根路径哈希前缀，防止跨工程同名会话互相覆盖 |
| 尺寸 | 舞台 480×270；缩略图 320×180；大图按用户展开时再抓 |
| 编码 | PNG；只在主线程抓帧，编码可放 `WorkerThreadPool`（若 Image 线程安全边界确认） |
| 缓存 | 每会话最多 64 张，LRU；总磁盘 ≤ 32MB |
| 清理 | 会话删除/清空时删目录；启动时清理 7 天前 |
| 失败 | `preview.status=unavailable` + `reason`，UI 显示节点差异，不显示破图 |

## 8. 架构与文件

```
LlmAgent / TaskStore / Team / Runtime
        │  emit
        ▼
ExecutionEventBus（ring 2048 + JSONL 追加）
        │
        ▼
ExecutionPresentation（纯投影，不碰 UI/工具）
        │
        ├── AgentDock：ExecutionStage / ExecutionTimeline / TeamGraph
        └── 外部：agent/ui_state 的 execution 字段（兼容旧字段）
```

| 文件 | 作用 | 约束 |
|---|---|---|
| `engine/modules/agent/visual/execution_event.h/.cpp` | 事件结构、序号、JSON 序列化 | 不 include UI/HTTP |
| `engine/modules/agent/visual/execution_presentation.h/.cpp` | 事件 → 舞台/轨道/证据模型 | 纯函数，可单测 |
| `engine/modules/agent/visual/preview_service.h/.cpp` | 截图/缩略图/LRU/清理 | 复用现有截图逻辑，不复制工具 |
| `engine/modules/agent/ui/execution_stage.h/.cpp` | 舞台控件：头/体/脚/前后对比 | 不直接调工具 |
| `engine/modules/agent/ui/execution_timeline.h/.cpp` | 泳道、节点、连线 | 只读投影 |
| `engine/modules/agent/ui/team_graph.h/.cpp` | 团队图/队列/预算 | 只读投影 |
| `engine/modules/agent/ui/agent_dock.*` | 内联舞台、焦点路由、折叠 | 不把业务判断写进控件 |
| `engine/modules/agent/agent_host.*` | 事件环、`get_execution` 读模型 | 不新增工具面 |
| `engine/modules/agent/llm/llm_agent.cpp` | 发 turn/tool/approval 事件 | 不改变工具语义 |
| `engine/modules/agent/core/task_store.*` | 发计划步骤事件 | 不改计划状态机 |

不在 `core/`、`scene/`、`servers/` 里加可视化代码；不引入 WebView、Rust 控制面或第三方 UI 库。

## 9. 性能预算

| 场景 | 预算 | 做法 |
|---|---|---|
| Dock 隐藏 | 0 截图、0 事件投影 | `is_visible_in_tree()` 直接跳过 |
| 空闲可见 | ≤ 0.5ms/帧，1Hz 元数据刷新 | 只更新状态文本，不抓帧 |
| 工具执行中 | 8fps 预览，≤ 8ms p95/次 | 480×270、跳帧、只抓变化工具 |
| 游戏运行 | 15fps 预览，≤ 16ms p95 | 480×270，必要时降到 320×180 |
| UI 重建 | ≤ 2ms/次，10Hz | 按 `seq`/签名的增量更新，不重建整页 |
| 事件环 | 2048 条/进程，128 条/会话快照 | 超出丢最旧，保留 `oldest_seq` |
| 预览缓存 | 64 张/会话，32MB | LRU + 7 天清理 |
| 空闲帧开销 | 不超过现有预算的 +10% | 加基准断言；超预算自动关预览 |

硬规则：

- 舞台不可见时**绝不抓帧**；headless 直接走文本空态。
- 同一 step 最多 1 张 before + 1 张 after；工具连续写同一场景时合并到事务边界。
- 抓帧前检查上一帧耗时；若 >20ms，跳过本帧并显示“预览降频”，不排队堆积。
- 不用 `ViewportTexture` 直接贴编辑器 3D 视口作为 MVP；先用截图纹理，避免抢输入/重父化。P3 已落地约 8fps 的内存截图纹理（仍然不直接挂视口），并在截图上用 2D/3D 投影多边形做节点叠加。

## 10. 安全与权限

| 风险 | 约束 |
|---|---|
| 截图泄露工程内容 | 只落本机 `user://agent/visual/`；不自动上传；外部事件只带逻辑引用 |
| 只读会话看到写操作 | 舞台可看历史，但隐藏/禁用回滚、批准、重试写工具 |
| 舞台绕过审批 | 舞台只读；应用写入必须走 `llm_approve` / dispatcher 确认门 |
| 回放误执行 | 回放只读 event + preview；不调用 `tools.call` |
| 子代理越权 | 预览按 `chat_id`/`project_root` 过滤；子代理只读舞台不显示父会话未授权资源 |
| 绝对路径外泄 | 外部 payload 只发 `res://` / `/root/...`；绝对路径由本地 UI 解析 |
| 旧客户端崩溃 | 新字段全部可选；旧 UI 忽略 `execution`；不删 `tool`/`scene` 旧事件 |

## 11. 里程碑与验收

| 阶段 | 交付 | 验收 |
|---|---|---|
| **P0 事件底座** | `ExecutionEvent`、ring、`get_execution`、`ExecutionPresentation`、无截图时间线 | G273：事件顺序、父子关系、未知类型忽略、快照 ≤64KB、122 工具不变、`check.py` OK |
| **P1 内联舞台** | 对话上方舞台、状态/step/tool、节点差异、空态；截图 before/after | G274：headless 控件存在/可折叠/焦点路由；headful 截图非空、前后切换、批准前不落盘 |
| **P2 团队与轨道** | 泳道、父子连线、审批冻结、运行帧、验收清单 | G275：orchestrator + 2 子代理 3 泳道、过滤、取消、token 汇总；G269/G270 回归 |
| **P3 剧场与岗位舞台** | 三栏/浮动窗口、8 种渲染器、6–10fps live、空间叠加 | G276：宽窄布局、8 岗位舞台选择、帧预算、无输入抢占；当前已实现浮动剧场三栏、约 8fps 实时画面、2D/3D 节点级空间叠加、2D 自定义几何与 3D 顶点凸包、蓝框点选与镜头定位，Dock ≥640px 时内嵌三列且内联预览可叠加节点框；模型主动截图时默认把同一套蓝框叠进它收到的 `base64` 副本，磁盘原图不带框 |
| **P4 回放与证据包** | 只读回放、导出 PNG/JSONL/报告 | G277：回放 0 工具调用、导出可复现、7 天清理；当前已实现会话内与跨重启的 12 条前后帧回放、`execution.json` 索引和 `history/` 证据导出 |

验收口径：

- 所有 UI 断言必须能读回控件/状态，不只截图“看起来有”。
- 写操作必须证明：批准前无副作用、拒绝后无副作用、批准后回读正确。
- 性能必须用 `benchmarks/` 前后对比，不能只说“应该很快”。
- 真实模型只作为补充，不用模型自述当判据。

## 12. 不做

- 不替换 Godot 编辑器 3D 视口，不把场景树/Inspector 重做一遍。
- 不做通用 Agent 的“虚拟人”或装饰性 3D 角色。
- 不默认录视频；需要时用现有 `runtime.run` 的 MovieWriter，不在舞台里常驻录制。
- 不跨引擎；本方案只服务 Godot 4.8 的 Agent。
- 不让模型生成 UI 布局或决定渲染器；布局是产品决策。
- 不做“回放时重跑工具”的伪时间旅行；只读历史证据。

## 13. 风险与对策

| 风险 | 对策 |
|---|---|
| 截帧拖慢编辑器 | 舞台不可见不抓；8/15fps 上限；>20ms 跳帧；headless 空态 |
| 预览与实际状态不一致 | 每个 preview 带 `seq`/`undo_seq`/`ts`；过期显示“旧帧”角标 |
| 12k 行 Dock 继续膨胀 | 新控件拆到 `ui/execution_*`；Dock 只做布局和路由 |
| 事件太多 | ring + 每会话 128 条 + 按 step 聚合；UI 默认只看当前 turn |
| 团队图变蜘蛛网 | 默认折叠空闲泳道；深度最多 2；只画父子，不画所有交叉调用 |
| 审批被舞台弱化 | 舞台冻结 + 原审批卡仍保留；批准按钮只有一个权威入口 |
| 测试不稳定 | mock SSE + 固定夹具 + 像素阈值/控件状态双判据；不依赖真实模型 |

## 14. 下一步

建议先做 **P0 + P1**，不要一上来做 8 种舞台：

1. 在 `LlmAgent` / `AgentHost` 补 `agent.tool.*` / `agent.turn.*` 事件和 ring，保持 122 工具不变。
2. 写 `ExecutionPresentation` 纯投影 + Python/单元测试，先把时间线和节点差异跑通。
3. 在 `AgentDock` 对话页顶部加 `ExecutionStage`，先显示状态/step/tool/节点差异，不抓图也能用。
4. 接 `PreviewService`，只对 `scene.mutate` / `scene.node.set` / `scene.batch` / `runtime.capture` 做 before/after，先跑 G274 headful。

P0/P1 的判据不是“好看”，而是：**用户不离开对话，就能回答“现在在干什么、改了哪里、能不能批准、失败在哪一步”。**
