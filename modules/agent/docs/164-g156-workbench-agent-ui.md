# G156 Workbench：从表单面板改成 Agent 窗口

> 目标：原来的 Workbench 能用，但视觉上像“几排控件拼起来的面板”：没有品牌头、没有会话/角色侧栏、空状态和输入区不成整体。G156 不改变功能契约，只把 Chat 页重构成一个像 Agent 产品的工作区，并保留 G6 的 Tab 名、顺序与全部既有节点名。
>
> **G157 已把用户可见文案全部中文化，并把角色升级为父/子团队；本文件保留 G156 当时的设计与英文截图，作为历史记录。当前实现见 [165-g157-agent-team-chinese-ui.md](165-g157-agent-team-chinese-ui.md)。**

## 1. 改造前

- 顶部没有品牌与在线状态，工具数只是一个孤立标签；
- 会话切换、角色选择、搜索、重命名、删除都堆在聊天区上方，主次不分；
- 没有空状态，第一次打开只有一块空日志；
- 输入框和发送按钮像普通表单，缺少“对话输入区”的边界；
- 卡片是平面色块，没有状态色和左侧强调条；
- Tab 使用编辑器默认主题，和 Agent 的品牌感无关。

## 2. 视觉系统

全部用 Godot 原生 `Theme` / `StyleBoxFlat`，不引入第三方主题或图片资源。`_make_agent_theme()` 与 `_agent_stylebox()` 统一以下色板：

| 语义 | 颜色 |
|---|---|
| 背景 | `#0E1115` 附近的深蓝黑 |
| 面板 | `#151920` |
| 面板 2 / 按钮 | `#1B2029` |
| 边框 | `#292F3D` |
| 正文 | `#E0E8F2` |
| 次要文字 | `#8C99AD` |
| 强调 | `#6BA8FF` |

具体规则：

- 按钮：6 px 圆角、1 px 边框；悬停/按下时边框变强调蓝，禁用态降低对比；
- 输入框：7 px 圆角，聚焦时边框变强调蓝，光标同色；
- Tab：选中项底部 2 px 强调线，未选中项透明底、次要文字色；
- `ItemList`、`PopupPanel`、`AcceptDialog`、`RichTextLabel` 全部套同一套深色主题，避免局部还是编辑器浅色。

## 3. 布局

Chat 页现在是：

```text
AGENT 品牌头（在线状态 + 工具数）
└─ WorkbenchTabs
   └─ Chat
      └─ ChatShell
         ├─ ChatSidebar（150 px）
         │  ├─ ChatSelect（会话）
         │  ├─ ChatRoleSelect（角色）
         │  ├─ ChatRolesMenu（多角色）
         │  ├─ ChatRoleStatus
         │  ├─ ChatSearch
         │  └─ ChatRename / ChatDelete
         └─ ChatMain
            ├─ ChatHeader（ChatPhase + 当前会话 + 上下文/原文）
            ├─ ChatEmpty（空状态）
            ├─ ChatCardsScroll → ChatCards
            ├─ ChatLog（原文，兼容旧契约）
            ├─ ChatStatus
            ├─ ApprovalRow（批准/拒绝/总是允许/总是拒绝）
            ├─ PreferencePanel
            ├─ ApprovalBatchRow
            └─ ChatComposer
               ├─ ChatInput + ChatSend
               └─ ChatActions（提示、取消、新会话、设置）
```

关键点：

- 侧栏是 `PanelContainer`，右侧 1 px 分隔线，不再把会话操作平铺在主区；
- 主区顶部 `ChatHeader` 用 `ChatPhaseBadge` 包住 `ChatPhase`，阶段一眼可见；
- `ChatEmpty` 三段文案：“从一个目标开始”“Agent 会读代码、改场景、跑构建，并把每一步留成卡片。”“试试：读场景 / 修报错 / 跑一次引擎构建”；
- `ChatComposer` 是独立卡片，顶部 1 px 分隔线，输入框和发送按钮同排，下面一行是操作；
- 卡片为空时显示 `ChatEmpty` 并隐藏 `ChatCardsScroll`；有卡片时反过来。

## 4. 阶段徽标与卡片

`_render_chat()` 读取 `llm_state.phase`：

| phase | 文案 | 颜色 |
|---|---|---|
| `idle` | `IDLE` | 次要文字 |
| `streaming` | `STREAMING` | 强调蓝 |
| `done` / `completed` | `DONE` / `COMPLETED` | 绿色 |
| `failed` / `error` | `FAILED` / `ERROR` | 红色 |
| `waiting_approval` | `WAITING_APPROVAL` | 琥珀色 |

流式中的 assistant 增量不在已提交历史里，`_render_chat()` 会临时补一张 `message` 卡，标题“Agent · 流式”；提交后由正式消息卡替换。

卡片：

- 8 px 圆角、1 px 边框、左侧 3 px 强调条；
- 失败/拒绝/过期/错误是红色强调，成功/批准/完成是绿色，审批是琥珀色，其余是蓝色；
- 保留 `kind/status/tool/call_id/collapsed` meta，`CardDetails*`、`CardLocate*`、`CardToolRetry`、`CardRetry` 全部保留；
- 工具卡仍显示参数摘要，计划卡仍能跳到 Tasks 当前步，活动卡仍能定位到 Activity 行。

## 5. 契约没有变

G6 依赖的 Tab 名和顺序没有动：

```text
Chat, Agents, Approvals, Resources, Tasks, Activity, Problems, Diff
```

以下节点名全部保留，测试仍可按名查找：

`WorkbenchTabs`、`ChatLog`、`ChatInput`、`ChatSend`、`ChatCards`、`ChatSearch`、`ChatRename`、`ChatDelete`、`ContextToggle`、`ChatRawToggle`、`ChatCancel`、`ChatReset`、`ChatSettings`、`ChatSelect`、`ChatRoleSelect`、`ChatRolesMenu`、`ChatRoleStatus`、`ApprovalRow`、`ApprovalText`、`ApprovalAllow`、`ApprovalReject`、`ApprovalAllowAlways`、`ApprovalRejectAlways`、`ApprovalPreferences`、`PreferencePanel`、`PreferenceList`、`PreferenceRemove`、`PreferenceClear`、`ApprovalBatchRow`、`ApprovalBatchText`、`ApprovalAllowAll`、`ApprovalRejectAll`。

新增的布局节点也都有稳定名字：`ChatShell`、`ChatSidebar`、`ChatSidebarBox`、`ChatMain`、`ChatHeader`、`ChatPhaseBadge`、`ChatPhase`、`ChatEmpty`、`ChatComposer`、`ChatActions`、`ChatRoleRow`、`ChatSessionTools`。

## 6. 验收与截图

- G155 真机断言：`workbench_role_select_present`、`workbench_role_count`、`workbench_phase_present`、`workbench_sidebar_present`、`workbench_composer_present` 全 PASS；G155 45 项 REQUIRED 全在，`G155_RESULT=PASS`。
- G6 回归：`G6_RESULT=PASS`，8 个 Tab 名/顺序不变。
- headful 截图由 G155 探针的 `--g156-shot=<absolute png>` 生成，`G156_SCREENSHOT=... ERROR=0`；同一次启动里 G155 也 `G155_FAILURES=0`。

![Workbench Agent UI](evidence/g156/workbench.png)

截图里可以看到：深色 `AGENT` 品牌头、右上“工具 122”、左侧会话/角色栏、`IDLE` 徽标、空状态、卡片化 composer，以及 `build · allow 16` 的角色状态。

## 7. 边界

- 这是原生 Godot Control，不是 Web UI；没有 CSS、没有图标字体、没有图片背景。
- 没有做移动端/窄宽度重排；侧栏固定 150 px，Dock 很窄时主区会被压缩。
- 没有新增主题设置或用户自定义配色；深色是唯一主题。
- 视觉改造不改变任何工具行为、审批逻辑、会话持久化或 LLM 请求路径。
