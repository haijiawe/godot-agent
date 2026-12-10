# G151 子代理 Workbench：状态、结果与取消

> G150 把父/子代理做进了 AgentHost，但子代理只存在于工具和宿主 API 里。G151 补上 Workbench 的可见面：新增 Agents 页，展示当前会话的子代理、任务、角色、步数、工具调用、耗时、结果与错误，并允许取消运行中的子代理。

## 1. 产品面

Workbench Tab 从 7 个变为 8 个：

```text
Chat / Agents / Approvals / Resources / Tasks / Activity / Problems / Diff
```

Agents 页是 AgentHost 子代理注册表的**只读投影**，不新建会话、不写 ChatStore：

| 控件 | 作用 |
|---|---|
| `AgentsStatus` | `N 个子代理 · M 个运行中`，空态为“当前会话没有子代理。” |
| `AgentsList` | 每行 `sub-1 · running · admin · 2/3 步 · 1 工具` |
| `AgentsLog` | 选中子代理的任务、角色、状态、步数、工具调用、耗时、结果与错误 |
| `AgentsCancel` | 取消选中的 running 子代理；已结束/已取消时禁用 |

取消走 `AgentHost::llm_subagent_cancel(active_chat, child_id, "cancelled from Workbench")`，与 `agent.cancel` 工具共用宿主逻辑，但 UI 不经过 LLM 工具面。

## 2. 宿主可观测字段

`llm_subagents(chat_id)` 与 `llm_subagent_wait` 新增：

| 字段 | 含义 |
|---|---|
| `task` | 父模型交给子代理的原始任务（最多 8192 字符） |
| `elapsed_ms` | 从 spawn 到当前/结束的毫秒数；结束后固定 |
| `steps` / `max_steps` | 已用步数 / 预算 |
| `tool_call_count` | 子代理实际工具调用数 |
| `text` | 子代理最终文本 |
| `error` | 失败、超时或取消原因 |

`agent/ui_state` 新增 `subagents` 数组，外部 UI 不再需要单独调 `llm_subagents`。

刷新链路：

- `Subagent` 增加 `ended_ms`、`last_steps`、`last_tool_calls`；
- `_poll_subagents()` 在步数/工具数变化、done/failed/timeout 时递增 `subagent_revision`；
- `_llm_revision_sum()` 把它计入 Workbench 的刷新 revision；
- AgentDock 仍然每 30 帧检查一次 revision，变化时渲染 Agents 页。

这样不需要每帧轮询 UI，也不会让已结束的子代理持续刷新。

## 3. 验收

G150 扩展 6 条 Workbench 断言：

```text
workbench_agents_tabs
workbench_agents_controls
workbench_agents_listed
workbench_agents_detail
workbench_agents_status
workbench_agents_ui_state
```

G150 仍然是 15 个 mock 请求、父工具面 121、子只读工具面 36；G151 当时是 **51 条 PASS / 0 FAIL**，G152 增加 2 条共享预算断言后为 **53 条 PASS / 0 FAIL**。

G6 增加 Agents 页静态断言：

```text
tabs_eight
agents_controls
agents_empty
```

G6 现在 **69 条 PASS / 0 FAIL**。回归 G149 / G5 / G7 / G72 全 PASS；构建 EXIT=0，`Time elapsed: 00:00:47.10`；`tools/check.py` 为 121 tools / 12 capabilities / 153 Python files。

## 4. 已知边界

- Agents 页只展示当前活动会话的子代理；切换会话后显示该会话自己的列表。
- UI 的取消按钮直接调宿主 cancel，不经过 dispatcher 的 T2 能力位检查；这是编辑器内受信 UI 路径，外部入口仍必须走 `agent.cancel` 工具。
- 父子预算已由 G152 补上：父会话实时吸收子代理累计 token/USD，spawn 时按父剩余收紧子代理上限；仍不是原子共享池。
- 递归 spawn 已由 G233 放开一层：`orchestrator` 子代理在 depth 1 可再派只读子代理；`agent.spawn` 不在普通 specialist 的只读工具面。见 [242-g233-subagent-tree.md](242-g233-subagent-tree.md)。
- `agent.cancel` 工具本身和 `status=timeout` 分支在 G151 时未直接覆盖；G153 已补工具入口与超时断言（见 [161-g153-subagent-cancel-timeout.md](161-g153-subagent-cancel-timeout.md)）。

## 5. 复现

```powershell
D:\Dev\Python315\python.exe tests\g150_subagents.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe --keep
D:\Dev\Python315\python.exe tests\g6_workbench.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe --keep
```
