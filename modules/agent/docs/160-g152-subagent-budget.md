# G152 父/子代理共享预算账本

> G150/G151 的子代理是独立的 `LlmAgent`，父会话看不到它们的 token/USD 消耗，子代理也不受父会话会话预算约束。G152 把子代理用量并回父会话账本，并在 spawn 时按父会话剩余额度收紧子代理上限。

## 1. 行为

### 1.1 父会话吸收子代理用量

`LlmAgent` 新增 `absorb_external_usage(prompt, completion, cost)`：

- 累加到父会话的 `session_prompt_tokens` / `session_completion_tokens` / `session_cost_usd`；
- 同时单独累加 `subagent_prompt_tokens` / `subagent_completion_tokens` / `subagent_cost_usd`，便于区分父自己的消耗；
- `state()` / `_cost_summary()` 暴露 `subagent_total_tokens`、`subagent_cost_usd`，`reset()` 清零。

`AgentHost::_absorb_subagent_usage()` 读取子代理 `state()` 的累计 `session_*`，与 `Subagent.reported_*` 求差后吸收，避免每帧重复计费：

- `_poll_subagents()`：running 子代理每帧 `poll()` 后吸收；已结束/已取消的子代理也继续 drain，接住在途响应；
- `_destroy_subagent()`、`_cancel_subagents_for_chat()`、`llm_subagent_cancel()`：取消/销毁前先吸收；
- 子代理 `reset()` 后 `reported_*` 直接同步到新账本，不反向从父账本扣减。

### 1.2 spawn 时按父剩余预算收紧

`LlmAgent::remaining_budget()` 返回：

| 字段 | 含义 |
|---|---|
| `session_tokens_used` / `session_tokens_remaining` | 已用 / 剩余 token；未设上限时 remaining 为 -1 |
| `session_cost_used_usd` / `session_cost_remaining_usd` | 已用 / 剩余 USD；未设上限时 remaining 为 -1 |
| `exhausted` | 当前是否已触达任一会话预算 |

`llm_subagent_spawn()` 在真正创建子代理前：

1. 父会话 token 或 USD 剩余量**恰为 0** → 返回 `precondition_failed`，message `parent session budget is exhausted`，`data.reason="budget_exhausted"`，并带父 `budget`；
2. 否则把子代理 `max_session_tokens` / `max_session_cost_usd` 收紧为 `min(原配置, 父剩余)`；父没有上限时保持原配置；
3. 成功回包增加 `budget`（父 spawn 时的剩余额度快照）。

### 1.3 可观测字段

`llm_subagents(chat_id)` 的每个子代理现在返回：

```text
session_prompt_tokens / session_completion_tokens / session_cost_usd
```

父会话 `llm_state()` 返回：

```text
subagent_prompt_tokens / subagent_completion_tokens / subagent_total_tokens / subagent_cost_usd
```

## 2. 验收

G150 新增 2 条断言：

```text
parent_absorbs_child_tokens
parent_budget_blocks_spawn
```

结果：

| 项 | 结果 |
|---|---|
| G150 | 15 请求、父工具面 121、子只读工具面 36、**53 PASS / 0 FAIL** |
| G6 | **69 PASS / 0 FAIL**（8 Tab 不变） |
| G149 | 72/0 PASS |
| G5 / G7 / G72 | PASS |
| 构建 | EXIT=0，`Time elapsed: 00:00:16.47` |
| `tools/check.py` | 121 tools / 12 capabilities / 153 Python files，OK |

G153 又给 G150 增加 4 条 cancel/timeout 断言，当前 G150 为 **57 PASS / 0 FAIL**；见 [161-g153-subagent-cancel-timeout.md](161-g153-subagent-cancel-timeout.md)。

证据在 `docs/evidence/g152/`。

## 3. 已知边界

- 这不是一个可变共享池：父会话实时吸收子代理已上报的累计值，spawn 时按当时剩余收紧；父子并发在途请求仍可能让实际总消耗略微超过上限。
- 父会话已有多个子代理同时运行时，每个子代理都按 spawn 时的父剩余额度设置自己的上限，不做跨子代理的原子预留。
- 子代理仍只读；G233 只放开一层 `orchestrator` 递归，预算仍逐层吸收，不是原子共享池。见 [242-g233-subagent-tree.md](242-g233-subagent-tree.md)。
- `llm_subagents` 只返回当前父会话的子代理；`llm_reset` 后旧子代理记录仍保留用于历史查看，重置前已上报的用量不会重复计入父账本，但旧子代理若在重置后产生迟到响应，仍会被 drain 到新账本。
- G150 探针只精确断言**已完成**子代理的 token 求和；取消路径的 drain 由实现覆盖，尚未单独做“取消后迟到响应”的计数断言。

## 4. 复现

```powershell
D:\Dev\Python315\python.exe tests\g150_subagents.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe --keep
D:\Dev\Python315\python.exe tests\g6_workbench.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe --keep
```
