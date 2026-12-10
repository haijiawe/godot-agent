# G166 Workbench 布局重构：从设置面板变成 Agent 工作台

G165 的团队队列已经能“长期干活”，但右 dock 只有约 420 px 宽，仍按设置面板的方式堆内容：8 个横向 Tab 点不开、聊天左侧固定 150 px 会话栏、团队角色卡 4 列压成小字、底部输入框和成员列表被裁到可视区外。G166 只改视图层，不动 `AgentHost` 协议，也不删测试依赖的节点名。

> 后续变更：G169 把 `WorkbenchFloat` 从“居中大窗”改成右侧 Agent 侧窗，`float_window_large` / `float_cards_four_columns` 已由 `float_window_sidecar` / `float_sidecar_visible` / `float_sidecar_above_composer` 替代；本文保留 G166 当时的实现与数字，当前行为见 [176-g169-agent-sidecar.md](176-g169-agent-sidecar.md)。

## 1. 布局目标与硬约束

- 窄 dock 里第一眼能看出“当前在哪个工作区、团队在干什么、下一步能输入什么”。
- 聊天输入框固定在底部可见；正文、状态条和审批条在上方滚动。
- 团队页角色卡至少双列可读；成员列表与日志可滚动到达。
- 既有探针依赖不变：`WorkbenchTabs` 仍是 `TabContainer`，8 个中文 Tab 标题和顺序不变；`ChatSidebar`、`ChatComposer`、`ChatPhase`、`AgentBrand`、`AgentsStatus`、`AgentsRoster`、`AgentsRosterCards`、`AgentsList`、`AgentsLog`、`ChatRoleSelect`、`ChatInput`、`ChatSend`、`ChatSearch`、`ChatRename`、`ChatDelete` 等节点保留；`ChatInput` 仍是 `LineEdit`。

## 2. 结构

| 区域 | 做法 |
|---|---|
| 品牌头 | 18 px“智能体”+ 9 px“工作台”同排，下一行状态；右侧只留“工具 123”胶囊；去掉 kicker 独占行和右侧长提示 |
| 工作区切换 | `TabContainer` 原生标签栏隐藏；`WorkbenchNav` 改为 **8 列 1 行**中文按钮，`WorkbenchNavButton0..7`，共享 `ButtonGroup`，与 `tab_changed` 双向同步 |
| 对话页 | `ChatSidebar` 保持顶部横向两行（会话/搜索/改名/删除；角色/多角色）；`ChatBodyScroll` 包住正文、空状态、卡片、状态条、审批与偏好；`ChatComposer` 留在 `ChatMain` 底部固定 |
| 空状态 | `ChatEmptyGrid` 2×2 能力卡“读代码/改场景/跑构建/开游戏”，在短窗口里由外层滚动承载 |
| 团队页 | `PageHeader_Team` 只保留标题、说明与一行紧凑状态；`AgentsRoster` 继续更新文本但不再占行，长名册转为 `AgentsStatus` 的 tooltip |
| 团队角色卡 | `AgentsRosterCards` 2 列，卡片 `170×52` 起、`SIZE_EXPAND_FILL`；第三行 `CardBody/RoleTask` 仅负责人和有实时状态的成员显示，空闲角色保持两行 |
| 团队滚动 | `TeamScroll` 包住角色卡、`AgentsList`、`AgentsLog`；`AgentsActions` 和 `TeamApprovalBar` 固定在滚动区上方 |
| 大窗模式 | 品牌头新增 `WorkbenchFloat`（“大窗”）：把同一个 Dock 转为独立窗口，按编辑器尺寸给 960×640 起步的大窗；已浮窗时再点直接最大化。宽窗下 `AgentsRosterCards` 自动切 4 列，中窗 3 列，窄 dock 仍 2 列 |

`ChatRoleStatus` 仍存在并继续写入当前角色文本，但视觉上隐藏：角色下拉已经显示选中角色，窄 dock 不再为它花一行。

## 3. 验收

夹具 `tests/fixtures/g166-workbench-layout/`，驱动 `tests/g166_workbench_layout.py`；探针在团队页与对话页之间真实切换，并检查几何而不是只看节点存在：

- `nav_single_row` / `nav_compact_height`：8 列、导航高度 < 40 px。
- `tabs_bar_hidden` + `tabs_chinese_titles`：仍是 8 个中文 Tab。
- `chat_sidebar_horizontal`：会话条宽 > 高且高 < 160 px。
- `chat_body_scrolls`：`ChatBodyScroll` 的垂直滚动范围大于视口。
- `chat_composer_visible`：`ChatComposer` 的全局矩形完整落在 `WorkbenchTabs` 可视矩形内。
- `team_cards_two_columns` / `team_card_task_line`：窄 dock 下 2 列、`CardBody/RoleTask` 有文本。
- `team_scrolls` / `team_log_reachable`：滚到底后 `AgentsLog` 与 `TeamScroll` 视口相交。
- `float_button_present` / `float_window_large`：真窗口下点“大窗”后进入独立窗口，窗口至少 960×640 且与主编辑器窗口不同。
- `float_cards_four_columns`：大窗宽度 ≥ 1000 px 时角色卡自动切 4 列，避免卡片被拉成空横条。

结果：

- headless：`G166_CHECKS=30`，`EXIT=0`。
- 真窗口：`G166_CHECKS=35`（多两张截图与大窗检查），`EXIT=0`。
- 截图：`docs/evidence/g166/workbench-chat.png`、`docs/evidence/g166/workbench-team.png`、`docs/evidence/g166/workbench-float.png`。
- 构建：`BUILD_EXIT=0`，`D:\godot-master\godot-master`。

回归（最终代码）：

| 套件 | 结果 |
|---|---|
| G157 团队 | 53 |
| G159 受控写入/人工审批 | 91 |
| G161 游戏团队 | 106 |
| G163 工作模式 | 61 |
| G164 持久团队 | 52 |
| G165 队列/续跑 | 54 |
| G6 Workbench | PASS |
| G149 多角色 | PASS |
| G155 引擎团队 | 45 |
| G162 全权档 | PASS |

G6 的 `LLMTier` 断言从 3 项改为 4 项：G162 已加入“全权”第四档，旧断言是 G75 时期的三档口径，属于测试过期而不是 G166 引入的回归。

## 4. 边界

- 只改 `engine/modules/agent/ui/agent_dock.{h,cpp}` 与测试，不新增工具、不改协议、不改能力位。
- 短窗口下空状态能力卡与团队历史仍需滚动；需要更大的工作面时用“大窗”，不再靠硬拉 dock 最小宽度挤压主视口。
- `AgentsRoster` 的完整名册文本仍在（tooltip 与探针可读），但不再默认占三行。
- `ChatRoleStatus` 隐藏是视觉选择，文本与节点契约保留；如果后续需要显式展示，可在设置里做“详细模式”。
