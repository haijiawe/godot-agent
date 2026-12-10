# G158 团队实时状态与汇总报告

> 目标：G157 的团队页只能看到“成员是谁”，看不到“成员现在怎么样”；成员完成后，负责人还得逐个点开列表抄结论。G158 把成员卡片改成实时状态，并增加一份可直接阅读、可返回成员列表的团队汇总报告。

## 1. 实时成员卡片

团队页仍保留 4×2 卡片，但卡片副标题不再固定为“只读”，而是按该角色最近的子代理状态更新：

| 状态 | 卡片副标题 | 颜色 |
|---|---|---|
| 未派出 | 待命 | 灰 |
| 运行中 | 运行中 · 2/4 | 强调蓝 |
| 完成 | 完成；耗时 ≥0.1 秒时显示 `完成 · 1.2 秒` | 绿 |
| 失败 / 超时 | 失败 / 超时 | 红 |
| 已取消 | 已取消 | 灰 |

- 状态来自 `llm_team_roster(chat_id).children`，不再只读静态策略。
- 同一角色多次派出时，卡片主状态优先显示 running；否则显示最近一次子代理。tooltip 保留派出次数、步数、工具次数、耗时和任务摘要。
- 卡片结构只在团队/成员结构变化时重建，状态变化原地更新，轮询时不会闪动。
- 团队头四行同步显示：`团队 / 负责人 / 成员 / 状态：待命 N · 运行中 N · 完成 N · 失败 N`。
- 没有运行中成员时隐藏“取消选中”；避免底部长期摆一个不可用按钮。

## 2. 团队汇总报告

### Host

新增：

```cpp
Dictionary AgentHost::llm_team_report(const String &p_chat_id) const;
```

返回：

| 字段 | 内容 |
|---|---|
| `team_name` / `lead_role` / `lead` | 团队名、负责人角色与摘要 |
| `members` | 每个子代理的 `child_id`、`role`、`role_label`、`status`、`status_label`、`steps/max_steps`、`tool_call_count`、`elapsed_ms`、`task`（≤600 字）、`text`（≤4000 字）、`error` |
| `member_count` | 子代理数 |
| `summary` | `running/done/failed/cancelled` 计数 |
| `report` | 中文汇总文本 |
| `note` | “这是只读成员的汇总报告；负责人负责最终修改、落盘和验收。” |

报告文本结构：

```text
团队汇总报告
团队：引擎研发团队
负责人：编排者
成员：2 人 · 运行中 0 · 完成 2 · 失败 0 · 已取消 0

【引擎核心】完成 · 0/2 步 · 0 次工具 · <0.1 秒
任务：…
结论与证据：engine_core_report
```

无成员时输出：“团队尚未派出成员。让负责人（编排者）用 agent.team action=spawn 组队。”

### 工具

`agent.team` 的 `action` 增加 `report`：

```text
roster | spawn | status | report | cancel
```

`report` 只读，`dry_run` 也返回真实报告；参数仍只有 `tasks / max_steps / timeout_ms / child_id`。工具面仍 123 个，因为这是新 action，不是新工具。

## 3. Workbench 阅读模式

团队页新增“汇总报告”按钮（节点名 `AgentsReport`）：

1. 点击后进入报告模式：隐藏 4×2 卡片与成员列表，报告占满团队页；按钮变为“返回成员”。
2. 报告从第一行开始显示，不跟随滚动到底部；`AgentsLog` 关闭 `scroll_follow`，每次渲染后 `scroll_to_line(0)`。
3. 报告模式隐藏“取消选中”，避免和“返回成员”并排造成误操作。
4. 点击“返回成员”恢复卡片、成员列表和第一个成员的详情；点击任意成员也会退出报告模式，切回该成员详情。
5. 空团队仍隐藏报告按钮与列表，只显示组队提示。

## 4. 验收

```powershell
D:\Dev\Python315\python.exe tests\g157_team_agents.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe --keep
```

结果：

- `G157_CHECKS=53`，`G157_RESULT=PASS`；`G157_MOCK_REQUESTS=2`；
- 新增 8 项：`team_report_ok`、`team_report_member_count`、`team_report_contains_member_reports`、`team_tool_report`、`workbench_roster_live_status`、`workbench_report_button`、`workbench_report_rendered`、`workbench_report_member_text`；
- 实时卡片断言：mock 模型下 `engine-core` 卡片副标题包含“完成”；
- 报告断言：点击“汇总报告”后 `AgentsLog` 的解析文本包含“团队汇总报告”、`engine_core_report`、`renderer_report`；
- 回归：G6 PASS；G148 PASS；G149 PASS；G150 17 请求 / 父 123 / 子 36 PASS；G154 pack 83 + merge 88 PASS；G155 45 PASS；
- `tools/check.py`：123 tools / 12 capabilities / 156 Python 文件，`checks: OK`；
- `tools/gen-tool-specs.py --check`：`tool-contracts: OK`；
- 构建 `BUILD_EXIT=0`。

headful 截图（真编辑器窗口）：

![实时团队卡片](evidence/g158/workbench-team.png)

![团队汇总报告](evidence/g158/workbench-report.png)

![中文对话页](evidence/g158/workbench-chat.png)

## 5. 边界

- 成员仍然只读；报告只汇总成员结论、证据与错误，不替负责人落盘。
- 报告是当前父会话内全部子代理的快照，不跨会话、不跨项目。
- 卡片按角色聚合，同一角色并发多个成员时卡片主状态只显示 running 优先的一个；精确实例在成员列表与报告里。
- `member_count` 是子代理数（不是策略成员数）；策略成员数仍在 `roster.member_count` / `summary.members`。
- `report` 的文本截断为每成员 4000 字，任务是 600 字；完整内容仍在 `members` 数组里，但同样受 Host 上限约束。
