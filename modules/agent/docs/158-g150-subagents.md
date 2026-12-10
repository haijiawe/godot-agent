# G150 父/子代理：只读子任务与独立上下文

> 目标：在 G148/G149 团队角色之上，让父会话把只读子任务交给临时子代理，子代理拥有独立消息上下文、受限工具面和有界预算，写操作仍由父会话承担。

## 1. 产品口径

G149 解决的是“一个会话能同时用哪些角色的工具”，底层仍是一个 `LlmAgent`、一个对话循环。G150 新增的是**父/子代理**：

- 父会话调用 `agent.spawn` 创建子代理，拿到 `child_id`；
- 父会话反复调用 `agent.wait`，直到 `done=true`，再读取子代理的最终文本与工具证据；
- 子代理使用独立的临时 `LlmAgent`，有独立消息上下文，不写入 `ChatStore`，不出现在 Workbench 会话列表；
- 子代理是**只读**的：工具面只保留 capability 以 `.read` 结尾的工具，执行入口再硬拦截一次；
- 子代理角色默认继承父会话角色；显式传 `roles` 时必须是父角色子集；
- 子代理不能递归创建子代理，因为 `agent.spawn` 自身不是 `.read` 工具。

这不是“多 Agent 自治团队”，而是一个可审计的父/子任务分解原语：子代理只收集信息，父会话负责写、审批、撤销和最终答复。

## 2. 工具与契约

新增 4 个工具，契约在 `specs/tools/agent.toml`：

| 工具 | 能力位/层级 | 作用 |
|---|---|---|
| `agent.spawn` | `editor.control` / T2，`dry_run` | 创建子代理，返回 `child_id`、继承角色、预算与 `read_only=true` |
| `agent.wait` | `editor.read` / T1 | 轮询一个子代理；运行中 `done=false`，结束后返回 `status/text/steps/tool_call_count/phase/error` |
| `agent.cancel` | `editor.control` / T2，`dry_run` | 取消当前父会话拥有的一个子代理，可带 `reason` |
| `agent.list` | `editor.read` / T1 | 列出当前父会话的子代理：状态、角色、步数、工具调用数、预算与结果文本 |

`agent.spawn` 参数：

| 参数 | 约束 |
|---|---|
| `task` | 必填，trim 后非空，最多 8192 字符 |
| `roles` | 可选字符串数组；空数组表示继承父角色 |
| `max_steps` | 1..12，默认 4 |
| `timeout_ms` | 5000..120000，默认 60000 |

`agent.spawn` 返回：

```json
{
  "ok": true,
  "code": "ok",
  "child_id": "sub-1",
  "parent_chat_id": "chat_1",
  "roles": ["admin"],
  "read_only": true,
  "max_steps": 3,
  "timeout_ms": 30000,
  "status": "running",
  "message": "subagent started; call agent.wait with this child_id until done is true"
}
```

`agent.wait` 是**非阻塞轮询**，不是父模型挂起等待；父模型需要在同一轮里反复调用，直到 `done=true`。

## 3. 独立上下文与不落盘

| 层 | 行为 |
|---|---|
| `LlmAgent::prepare_subagent(child_id)` | 清空状态，设置 `ephemeral=true`、`read_only_tools=true`、专用只读 system prompt，`chat_id` 使用 `sub-<n>` |
| `LlmAgent::ask(..., allow_non_active=true)` | 子代理不要求 `chat_id` 等于 active Workbench 会话；消息只留在子代理内存 |
| `LlmAgent::_append_message()` | `ephemeral` 时跳过 `ChatStore`，不写会话消息、不写审批历史 |
| `AgentHost::chat_team_roles(child_id)` | 优先查 `subagent_roles` 映射；子代理的工具面与执行权限都走这份角色 |
| `AgentHost::llm_chats()` | 只列 `ChatStore` 会话；`sub-<n>` 不在其中 |

因此子代理可以并行读取工程，但不会污染 Workbench 的会话列表、历史消息或上下文面板。

## 4. 权限与只读边界

角色解析顺序：

1. 没有策略文件：不做角色限制；显式 `roles` 也不会被伪装成“已校验”，子代理仍是只读。
2. 有策略文件：父角色必须允许 `agent.spawn`，否则返回 `policy_denied`。
3. `roles` 为空：继承父会话解析后的角色集合。
4. `roles` 非空：逐项去空白、查角色存在、检查是否在父角色集合内、去重。
   - 未知角色 → `invalid_params`，data 带 `available`；
   - 非子集 → `policy_denied`，data 带 `role/parent_roles`；
   - 过滤后为空 → `policy_denied`，不会静默放权。

只读是两道门：

- **工具面**：`list_tools_for_roles(session_id, roles, read_only=true)` 只保留 `capability.ends_with(".read")` 的工具，并按角色 `allow/deny` 过滤；
- **执行入口**：`_call_tool_in_session()` 检测到 `chat_id` 是子代理时，非 `.read` 工具直接返回 `policy_denied`，message 为 `subagent cannot call a non-read-only tool`，fix 明确要求父会话自己执行写工具。

G150 夹具（viewer/editor/admin 三角色）中，admin 父会话的只读子代理工具面为 36 个；父会话完整工具面为 121 个。viewer 看不到 `agent.spawn`，因为它的策略没有 `editor.control`。

首次请求前必须先写入 `subagent_roles[child_id]` 再调用 `LlmAgent::ask()`：`_build_tools()` 会用合成 chat id 查这份映射，落库晚一步就会退回 `default_role`，导致子代理拿到 viewer 的 6 个只读工具而不是父角色的只读子集。该顺序在验收时已修正，修正后 admin 子代理为 36 个只读工具。

## 5. 并发、预算与取消

| 边界 | 实现 |
|---|---|
| 每父会话并发 | 最多 4 个 `running` 子代理；第 5 个返回 `busy` |
| 全局记录 | 最多 16 个子代理记录；超过返回 `busy` |
| 步数 | 每个子代理独立 `max_steps`，1..12 |
| 超时 | 每个子代理独立 `timeout_ms`；`_poll_subagents()` 每帧检查，超时 `cancel()` 并置 `status=timeout` |
| 取消 | `agent.cancel` 只能取消当前父会话的子代理；父取消/删除/重置会传播到 running 子代理 |
| 销毁 | 删除父会话时销毁其全部子代理；shutdown 销毁全部；`llm_reset` 只取消 running，不删除已结束记录 |

取消传播点：

- `llm_cancel()`：取消 active chat 的 running 子代理；
- `llm_cancel_chat(chat_id)`：取消指定父会话的 running 子代理；
- `llm_reset()`：取消 active chat 的 running 子代理；
- `llm_delete_chat(chat_id)`：先取消，再销毁该父会话的所有子代理记录。

子代理预算约束它自己的步数和超时；**G150 当时不与父会话共享 USD/token 预算池**，G152 已补上父会话吸收子代理累计用量、spawn 时按父剩余收紧子上限（仍不是原子共享池）。

## 6. Workbench 与外部入口

- 子代理不显示在 Workbench 会话列表，也不会成为可切换的聊天会话；G151 起由 `Agents` 页以只读投影展示当前会话的子代理，详见 `docs/159`。
- 新增宿主 API：`llm_subagent_spawn`、`llm_subagent_wait`、`llm_subagent_cancel`、`llm_subagents`，供 GDScript 探针和后续 UI 接入。
- 外部 NDJSON 入口仍可通过 `tools/call` 调 `agent.*`；但纯 viewer 的外部会话没有 `editor.control`，看不到 `agent.spawn`。

## 7. 验收

新增 `tests/g150_subagents.py` + `tests/fixtures/g150-project`：

- mock OpenAI SSE 端点，15 个请求；
- 父工具面 **121** 个，子只读工具面 **36** 个；
- probe 输出 45 条 `G150_PASS`（含 4 次同名 `child_cancel_status`），`G150_FAILURES=0`，`G150_RESULT=PASS`；
- 覆盖：父/子工具面、只读 capability、`workspace.apply_patch` 隐藏与强行调用被拒、角色继承/子集/未知角色、4 并发与第 5 个 busy、宿主取消、父取消传播、父 LLM 真实走 `agent.spawn → agent.wait`、子结果可见、子代理不落 ChatStore。

回归：

- G149 72/0，工具列表已包含 4 个 `agent_*` 工具；
- G5 / G6 / G7 / G72 全 PASS；G7 含 `G136_TOOL_GATE`、`G137_MODEL_FALLBACK`、`G138_RATE_LIMIT`、`G77_MODEL_ROUTING`、`G77_BUDGET_POLICY`；
- 构建 EXIT=0，`Time elapsed: 00:00:16.09`（角色预注册修复后的增量构建）；
- `tools/check.py`：121 tools / 12 capabilities / 153 Python files，OK；
- `tools/gen-tool-specs.py`：121 tools。

## 8. 已知边界

- 子代理不成为独立聊天会话；G151 的 `Agents` 页只展示状态、结果与取消，不提供独立输入框/多轮对话。
- 子代理与父会话的预算在 G152 后改为“父实时吸收子累计用量 + spawn 时按父剩余收紧子上限”，仍不是原子共享池。
- 只读判定是 capability 后缀 `.read`，不是独立 `read_only` 工具标志；新增只读工具必须使用 `.read` 能力位。
- 纯 viewer 不能 spawn；这是当前产品选择，尚未放宽。
- 子代理不能递归 spawn 的旧边界已由 G233 放开一层：只有 `orchestrator` 子代理在 depth 1 可以再派只读子代理，depth 2 不再获得 `agent.spawn`；见 [242-g233-subagent-tree.md](242-g233-subagent-tree.md)。
- 团队策略的角色级路径/参数规则由 G234 补上；见 [243-g234-team-path-rules.md](243-g234-team-path-rules.md)。
- `agent.cancel` 工具入口与 `status=timeout` 分支在 G150 探针中最初未直接覆盖；G153 已补这两条（见 [161-g153-subagent-cancel-timeout.md](161-g153-subagent-cancel-timeout.md)）。

## 9. 复现

```powershell
D:\Dev\Python315\python.exe tests\g150_subagents.py `
  --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe --keep
```

构建必须带 `module_agenthost_enabled=no`，否则旧 `modules/agenthost` 与产品模块重复注册 `AgentHost`，启动报 `Class 'AgentHost' already exists`。
