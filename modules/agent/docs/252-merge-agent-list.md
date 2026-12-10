# 252 · 合并 agent.list

> `agent.list` 并入 `agent.team action=status`。工具面 128 → 127；T1 42 → 41；`orchestrator` 28 → 27；其他 22 岗不变。

## 1. 为什么删

`agent.list` 和 `agent.team status` 读的是同一张子代理表：

- `llm_subagents(chat_id)` 返回 `children`；
- `llm_team_roster(chat_id)` 也返回 `children`，并多了 `members/queue/history/summary`；
- 原 `agent.list` 只是把 `children` 包一层，再算一个 `read_only`。

保留两个入口只会让父代理多带一份 schema，还可能选错。G249 已把它列为第一组同效入口，G252 执行合并。

## 2. 合并方式

- 删除 `agent.list` 的 spec、声明、实现与注册。
- `agent.team action=status` 的 `summary` 增加 `read_only = write_children == 0`，保留原 `agent.list` 的只读判断。
- `team_policy.cpp` 的 `exclusive.agent` 从 6 个工具降为 5 个：`agent.cancel`、`agent.spawn`、`agent.team`、`agent.wait`、`task.cleanup`。
- `is_subagent_orchestration_tool` / `list_subagent_orchestration_tools` 不再放行 `agent.list`。
- G250 快照重写：只有 `orchestrator` 少一个工具，其余 22 岗逐项不变。

调用变化：

```text
旧：agent.list
新：agent.team { "action": "status" }
```

返回的 `children`、`count`、`write_enabled` 不变；只读判断改读 `summary.read_only`。

## 3. 影响面

| 项 | 旧 | 新 |
|---|---:|---:|
| 工具总数 | 128 | 127 |
| T1 / T2 / T3 | 42 / 57 / 29 | 41 / 57 / 29 |
| 默认只读 | 42 | 41 |
| `orchestrator` 有效工具 | 28 | 27 |
| `exclusive.agent` | 6 | 5 |
| 团队包数 | 60 | 60（包还在，少一个工具） |

`agent.spawn/wait/cancel` 保留：它们是临时单子代理的细粒度入口，`agent.team` 的 `spawn/enqueue` 是团队派工入口，两者职责不同。

## 4. 验证

- 构建：`BUILD_EXIT=0`，1:16。
- `g150_subagents.py`：PASS；父工具面 127、子只读子集 37、23 次 mock 请求。
- `g161_game_team.py`：250 项 PASS，23 次 mock 请求。
- `g167_team_writes.py`：190 项 PASS，47 次 mock 请求。
- `g168_tool_gaps.py`：63 项 PASS。
- `tools/check.py`：四步 OK；`23 roles, 127 tools, 127 reachable, 60 bundles (54 shared / 6 exclusive)`，快照一致。
- 证据：`docs/evidence/g252/merge-agent-list.txt`。

## 5. 测试基线修正

`g150` 原来断言子代理只读子集是 36 个。G242 加了 `shader.query/validate` 后实际已是 38 个（含当时的 `agent.list`），这条断言一直没跟着改。G252 删掉 `agent.list` 后是 37 个，本次把基线改为 37，并在断言失败时打印完整工具名，避免下次再只看到一个数字。

## 6. 还剩

同效入口还剩 6 组：`resource.import`、`scene.batch`、`project.create`、`runtime.stats`/`runtime.profile`、`logs.query`/`logs.file`、`audio.layout`。G253 已把 `logs.file` 并入 `logs.query`，当前剩 5 组。
