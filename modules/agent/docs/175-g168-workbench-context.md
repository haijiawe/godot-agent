# G168 Workbench 跨页上下文：团队页也要能看见对话

G166 把右侧 Dock 改成 8 个中文工作区，但团队页仍然只有角色卡：用户切到“团队”后，看不到刚才让智能体做什么、它得出了什么结论。用户拿 252×524 的编辑器截图指出“这对话上下文都看不到”，随后要求继续。G168 只改视图层，不动 `AgentHost` 协议、工具面和能力位。

## 1. 目标

- 窄 Dock 的团队页顶部常驻一条“最近对话”，至少能看到最近一条用户目标和最近一条智能体结论。
- 其他非对话页（审批/资源/任务/活动/问题/差异）复用同一条上下文，点“对话”即可回到完整正文。
- 品牌行显示团队状态徽标，窄 Dock 不用切页也能知道有没有成员在跑、有没有任务排队。
- 大窗模式下同一条上下文自然拉宽，不另做一套 UI。

## 2. 结构

| 节点 | 位置 | 行为 |
|---|---|---|
| `ChatTeamBadge` | 品牌行 `AgentKicker` 之后 | flat `Button`，显示“团队 N · 运行 N[ · 排队 N]”；无成员且无队列时隐藏；点击切到团队页 |
| `WorkbenchContextBar` | `WorkbenchNav` 与 `WorkbenchTabs` 之间，`box` 的 index 2 | `PanelContainer`；对话页隐藏，其余页显示；显示时强制父 `VBoxContainer` 重排，避免隐藏期间按最小宽度布局后不再拉伸 |
| `WorkbenchContextRow` | `WorkbenchContextBar` 内 | `HBoxContainer`，左侧文本 + 右侧“对话”按钮 |
| `WorkbenchContextText` | `WorkbenchContextRow` 内 | `Label`，font 9，`AUTOWRAP_WORD_SMART`，`max_lines_visible=3`，`clip_text=false`，`custom_minimum_size=(0,52)` |
| `WorkbenchContextAction` | `WorkbenchContextRow` 内 | “对话”按钮，切回 tab 0 |

摘要由 `_recent_chat_summary()` 从 `host->llm_history()` 反向取最近一条 `user` 和最近一条 `assistant`，各自 `_shorten` 到 32 / 90 字符，用换行分隔；空会话显示“当前会话还没有消息。”。`_render_workbench_context()` 同时写文本和 tooltip，并更新 `ChatTeamBadge`。

## 3. 本次修掉的布局 bug

第一版上下文条在团队页只有 `71×38`，`WorkbenchContextText` 只有 `21×30`，`visible_lines=1`。原因不是数据，也不是 `SIZE_EXPAND_FILL` 没设，而是：

1. 进度条创建时默认隐藏；`VBoxContainer` 布局会跳过隐藏子项，显示后不会自动重排，于是保留了最小宽度。
2. `Label` 同时开了 `clip_text=true` 和 `autowrap`，即使宽度够也只画一行。

修法：

- `_on_workbench_tab_changed()` 在显示上下文条时对父 `Container` 发一次 `NOTIFICATION_SORT_CHILDREN`，强制重排。
- `WorkbenchContextText` 改 `clip_text=false`，`max_lines_visible=3`，最小高度 52。
- 摘要长度从 36/48 提到 32/90，让窄 Dock 三行内能放下“用户目标 + 智能体结论”。

实测停靠态：`WorkbenchContextBar=(420,65)`、`WorkbenchContextText=(370,57)`、`visible_lines=3`；大窗 1420×792 下同一摘要两行显示完整。

## 4. 验收

夹具 `tests/fixtures/g168-chat-context/`，驱动 `tests/g168_chat_context.py`：

- 标准库 SSE mock 返回一条 assistant 结论；探针通过真实 `ChatInput` / `ChatSend` 发送“帮我看一下玩家移动脚本，哪里会导致卡顿？”，等 `llm_history().size() >= 2` 与 `phase=idle/done/completed`。
- 切到团队页后检查：`context_bar_visible_on_team`、`context_bar_full_width`（宽度 > 300）、`context_bar_multi_line`（可见行数 ≥ 2）、`context_bar_keeps_user_goal`、`context_bar_keeps_assistant_conclusion`。
- 截图：`docs/evidence/g168/workbench-team-context.png`（停靠态 420×294 Dock）与 `workbench-team-context-float.png`（大窗 1420×792）。
- 结果：`G168_FAILURES=0`、`G168_RESULT=PASS`、`G168_MESSAGES=3`。
- 构建：`BUILD_EXIT=0`（`D:\godot-master\godot-master`，`platform=windows target=editor accesskit=no d3d12=no module_agenthost_enabled=no module_agent_enabled=yes -j6`）。

G166 回归：`G166_CHECKS=35`，新增 `team_context_bar_visible`、`team_context_bar_full_width`、`team_context_text_present`、`team_context_text_width`、`team_badge_present` 全部 PASS；截图重写到 `docs/evidence/g168/workbench-{chat,team,float}.png`。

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

无引擎门 `python tools/check.py`：123 tools / 12 capabilities / 164 Python 文件，OK。

## 5. 边界

- 上下文条是“最近一轮摘要”，不是完整记录；完整正文仍在对话页，按钮“对话”一键返回。
- 窄 Dock 停靠态只显示 3 行；需要完整上下文用“大窗”。
- 自动大窗开关 `agent/workbench/auto_float` 默认 true；G166/G168 夹具显式写 false，保证截图尺寸可复现。252 px 右栏的实际自动大窗本轮未单独做像素级回归。
- 不改 `AgentHost`、协议、工具面、能力位；只改 `engine/modules/agent/ui/agent_dock.{h,cpp}`、夹具和探针。

> 后续变更：G169 起 `WorkbenchFloat` 打开的是 520 px 宽右侧侧窗，不再是 1420×792 居中大窗；同一份 `WorkbenchContextBar` 在停靠态保留，侧窗对话页在正文下方增加团队/审批/任务三页签。当前行为见 [176-g169-agent-sidecar.md](176-g169-agent-sidecar.md)。
