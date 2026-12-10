# G160：团队写入的人工接管

> G159 的受控写入只有父代理能批准：子代理暂停后，负责人必须再发一次 `agent.team action=approve`。如果负责人正卡在 `agent.wait`，或用户就在编辑器前，团队页只能显示“等待批准”，没有可点的入口。G160 在 Workbench 团队页补上“批准写入 / 拒绝写入”，让人类可以不经过聊天直接接管一次子代理写入。

## 1. 行为

团队页在成员卡片下方增加一条写入待批条：

```text
写入待批：引擎核心 · workspace.batch（调用 call_g159_write_1）
[批准写入] [拒绝写入]
```

- 有待批写入时显示；没有时整条隐藏。
- 同时有多条时显示第一条和“另有 N 个”；每点一次处理当前第一条，处理完下一条自动出现。
- 批准后仍然走 G159 的延后一帧执行，避开 `agent.team` 自己的会话写事务。
- 拒绝写入会带中文原因 `用户在团队页拒绝了成员写入`，子代理继续完成任务，但不会落盘。
- 团队页顶部状态仍保留“N 个写入等待批准”，卡片仍显示“等待批准 · 工具名”。

按钮只调用现有 `AgentHost::llm_team_approve`，不新增产品工具，也不绕过任何校验：

1. 父会话必须包含 `orchestrator`；
2. 子代理必须属于当前父会话且状态 `running`；
3. 子代理的 `pending_approval.parent_approval` 必须为 true；
4. 一次只批准/拒绝一条调用。

## 2. 接口变化

`llm_team_approve` 增加可选的 `actor`：

```text
llm_team_approve(chat_id, child_id, approve, reason = "", actor = "team_lead")
```

- 父代理工具调用仍用 `actor="team_lead"`，行为不变；
- Workbench 按钮用 `actor="user"`；
- 子代理记录新增 `last_approval_actor`，`llm_subagents()` 返回该字段，便于审计“这次写是谁批的”；
- 拒绝时 `LlmAgent` 会按 actor 返回 `rejected_by_parent` 或 `rejected_by_user`。

工具面不变：`agent.team` 的 action 和参数没有新增，仍是 123 个产品工具 / 12 个能力位。

## 3. UI

新增节点：

| 节点 | 作用 |
|---|---|
| `TeamApprovalBar` | 待批条容器，无待批时隐藏 |
| `TeamApprovalStatus` | `写入待批：角色 · 工具（调用 id）`，多条时带“另有 N 个” |
| `TeamWriteApprove` | 以 `user` 身份批准当前第一条待批写入 |
| `TeamWriteReject` | 以 `user` 身份拒绝当前第一条待批写入 |

按钮是普通 `Button`，可用键盘聚焦，也可被真机探针用 `pressed` 信号触发。

## 4. 验收

测试驱动仍是 `tests/g159_write_team.py`，G160 在同一套夹具上增加两条真实链路：

- `G159_TEAM_HUMAN`：子代理请求写 `res://g159_out/human.txt`；等团队页出现待批条后，真机触发 `TeamWriteApprove.pressed`；断言文件内容为 `g159-ok`、`writes_approved=1`、`last_approval_actor="user"`。
- `G159_TEAM_HUMAN_REJECT`：子代理请求写 `res://g159_out/human_reject.txt`；真机触发 `TeamWriteReject.pressed`；断言文件不存在、`writes_rejected=1`、`last_approval_actor="user"`。

结果：

```text
G159_CHECKS=91
G159_MOCK_REQUESTS=16
G159_FAILURES=0
G159_RESULT=PASS
```

原来 G159 的 74 项全部保留，包括父代理批准、父代理拒绝、路径越界、只读成员、工具越界、路径穿越和团队报告。

截图（真编辑器窗口，v2-only 构建）：

![团队页人工审批条](evidence/g160/workbench-human-approval.png)

![团队汇总报告](evidence/g160/workbench-team-report.png)

## 5. 边界

- 人工按钮只处理“成员写入待批”；普通工具调用仍走 `审批` 页的收件箱。
- 一次点击只处理一条；多条待批需要连续点击。
- 批准权限仍绑定父会话的 `orchestrator` 角色；没有该角色的会话不能通过按钮越权。
- UI 不做二次确认：按钮本身就是明确动作，拒绝原因固定为中文说明。
- 这一版没有做“记住此成员/此工具”的偏好；每次写入仍逐次批准。
