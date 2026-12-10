# G208 工作台单页

G198 设计稿的 `04-work.png` 要求工作台是一条纵向工作线，不再把团队 / 任务 / 活动拆成多个一级页签。G207 之后的实现仍然停在 8 个隐藏 TabContainer 上，`ChatTeamBadge` 和团队条都落到旧团队页。

G208 只改 `AgentDock` 的展示层，不改 `AgentHost`：

- 在 `WorkbenchTabs` 之外新增 `WorkbenchSurface`，占满右栏可用高度；打开时隐藏 `WorkbenchTabs` 与 `WorkbenchContextBar`，关闭时恢复对话页。
- 顶栏为 `← 对话`、`工作台`、当前团队摘要和 `自动续跑` 开关；开关直接调用 `llm_team_auto_resume(chat_id, enabled)`。
- 单列卡片依次为当前任务、当前班组、任务队列、最近活动。数据来自现有的 `task` 快照、`llm_team_roster()`、`llm_subagents()`、`get_recent_calls()`，不为工作台新增协议字段。
- `ChatTeamBadge` 与团队条 `工作台 ›` 改为打开该视图；顶栏 `⋯` 菜单新增 `工作台`（id 9）。
- `WorkbenchTabs` 的 8 个旧页仍然保留，避免破坏 G6 的节点契约；工作台不是第 9 个 tab。

验收：

- `python tests/g166_workbench_layout.py --exe ... --headful`：G166 91 项 PASS，包含 `g208_workbench_surface_present`、`g208_workbench_auto_resume`、`g208_workbench_opens_context_view`、`g208_workbench_back_present`、`g208_workbench_back_returns_to_chat`。
- 截图 `docs/evidence/g208/workbench.png` 显示空态下的单列工作台与顶栏自动续跑开关。
- 工作台仍是 `WorkbenchTabs` 外的覆盖层，不是新页签；`WorkbenchContextBar` 在打开时隐藏，避免出现两层上下文条。
