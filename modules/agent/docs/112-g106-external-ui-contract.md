# G106 外部 UI 契约：ui_state / ui_command

G106 补的是 Agent 产品层的后端缺口，不是新工具：外部前端（IDE、Web 控制台、自动化面板）此前只能读 `agent/snapshot` 和调用 `tools/*`，无法读取聊天卡片、会话列表、LLM 阶段，也无法发起或控制一轮对话。G106 在本地 NDJSON 桥上增加两个方法，把 Workbench 已有的产品状态和命令收成一个稳定入口。

## 1. 边界与安全

- 传输仍是 `127.0.0.1` 上的 NDJSON JSON-RPC，不声明 MCP transport。
- `agent/ui_state` / `agent/ui_command` 与 `tools/*` 一样受 `initialize` token 保护；未授权返回 `-32001`。
- 所有方法都在主线程 `ExternalServer::poll()` 中执行，不绕过 `AgentHost` 的 busy、能力和确认门。
- `ui_command` 的 `configure` 可以设置 LLM endpoint/key。调用方必须持有 bridge token；服务端不回显 key，也不写入日志。
- 这不是多用户远程 API。单连接、单活动会话的约束没有改变。

## 2. agent/ui_state

请求：

```json
{"jsonrpc":"2.0","id":1,"method":"agent/ui_state","params":{}}
```

结果顶层字段：

| 字段 | 含义 |
| --- | --- |
| `ok` | 恒为 `true`（方法本身成功；内部 LLM 未初始化时看 `llm.ok`） |
| `version` | 契约版本，当前 `1` |
| `session_id` / `mode` / `tier` / `project_root` | 当前 AgentHost 身份与工程 |
| `call_count` | 工具调用累计数 |
| `active_chat_id` / `active_chat_title` | 当前活动会话 |
| `chats` | `llm_chats` 的副本，去掉 `path`；含 `active_id`、`active_title`、`chats[]`（G108 起每个会话额外带 `approval_count`） |
| `llm` | `llm_state()`：`phase`、`status`、`assistant_text`、`step_count`、`tool_call_count`、`pending_approval`、`approvals`、`context`、`plan`、`chat_id`、`chat_title`、`capabilities`（G109）、`resources`（G133）等 |
| `cards` | `llm_cards()`：message/plan/tool 卡片，含 `call_id`、参数、结果、状态 |
| `task` | 当前任务台账快照 |
| `last_call` | 最近一次工具调用摘要 |
| `runtime` | 游戏运行时快照；未启动时为空对象 |

`ui_state` 每次调用都序列化当前状态，不复用 `agent/snapshot` 的 IO 线程缓存；会话多、卡片大时调用方应节流。它不修改任何状态。

## 3. agent/ui_command

请求：

```json
{"jsonrpc":"2.0","id":2,"method":"agent/ui_command","params":{"action":"rename_chat","chat_id":"chat-...","title":"新标题"}}
```

`params` 必须是对象；否则 JSON-RPC 层返回 `-32602`。`action` 必填，未知 action 在结果层返回 `ok=false, code=invalid_params`，并在 `data.supported` 列出全部动作。

| action | 参数 | 行为 |
| --- | --- | --- |
| `new_chat` | 可选 `title` | 新建会话并切换；LLM busy 时 `busy` |
| `select_chat` | `chat_id` | 切换活动会话；LLM busy 时 `busy` |
| `rename_chat` | `chat_id`、`title` | 只改标题；不要求 LLM 空闲 |
| `delete_chat` | `chat_id` | 删除会话；最后一个会话 `precondition_failed`，busy 时 `busy` |
| `ask` | `prompt`，可选 `session_id` | 启动一轮 LLM；立即返回接受/失败，不等待完成 |
| `cancel` | 无 | 取消当前 LLM 轮次 |
| `retry` | 可选 `call_id`、`chat_id` | G132：带 `call_id` 重跑该次失败工具；不带则重发最后一条 user。G134：带 `chat_id` 时作用于该会话，不切换 active |
| `approve` | 可选 `reason` | 批准待审批工具调用 |
| `reject` | 可选 `reason` | 拒绝待审批工具调用 |
| `set_tier` | `tier` | 切换能力档；busy 时 `busy` |
| `configure` | `options` 对象 | 配置 LLM endpoint/model/key/步数等，字段与 `llm_configure` 一致；G109 起可带 `capabilities` 覆盖工具/视觉/上下文声明 |

返回沿用 `ToolResult` 的形状：成功 `{ok:true, code:"ok", ...}`，失败 `{ok:false, code, message, data?}`。会话删除成功额外返回 `deleted_id`、`active_id`、`active_title`、`chats`。`configure` 底层返回 `llm_describe()` 状态，`ui_command` 会补 `ok/code`，保证命令信封一致。

`ask` 返回后，前端应轮询 `ui_state`，或使用已有的 `agent/subscribe` 事件流观察 `llm.*` 事件；G106 没有新增推送方法。

## 4. 验收

真机测试扩展了 `tests/g7_external.py`，在同一个编辑器进程和同一条 TCP 连接上验证：

- `ui_state` 版本、活动会话和会话列表；
- `new_chat` → `rename_chat` → `select_chat` → `delete_chat` 的完整状态迁移；
- `configure` 指向测试内 mock SSE，`ask` 启动一轮真实流式请求，轮询 `ui_state` 到 `phase=done`，`assistant_text` 含 `G7_UI_OK`，token 计数可读；
- 未知 action、空 prompt、非对象 `params` 分别返回 `invalid_params` / `-32602`；
- 既有 token、tools、snapshot、重连检查不回归。

证据：

- `docs/evidence/g106/build.log`：增量构建 up to date。
- `docs/evidence/g106/check.txt`：117 tools / 12 capabilities，128 个 Python 文件，checks OK。
- `docs/evidence/g106/g7-external.log`：`G7_EXTERNAL=PASS`、`G7_RESULT=PASS`。
- `docs/evidence/g106/g6-workbench.log`：Workbench 回归 `G6_RESULT=PASS`。
- `docs/evidence/g106/g6-probe.log`：48 项 `G6_PASS`、`G6_FAILURES=0`。

工具面仍是 **117 tools / 12 capabilities**；G106 没有新增工具，只新增产品控制面。

## 5. 仍未闭环

- 多会话并行：`AgentHost` 仍是一个 `LlmAgent`、一个活动会话；G106 只让外部 UI 能操作会话，不让两个会话同时跑。
- 审批策略持久化：G108 已把每个会话的审批历史存入 ChatStore，重启和切换会话可恢复；但 `pending_approval` 仍是进程内瞬态，重启后不会继续未完成的确认，审批偏好（按工具记忆）仍未做。
- 模型能力表：G109 已提供 `ui_state.llm.capabilities` 与 `agent/stats.llm.capabilities`；`tools=false` 仍不裁剪工具面，成本估算和真实探测未做。
- 统一 `agent/stats`：G107 已提供一次调用的轻量聚合；逐轮 trace、成本拆分和外部前端配额仍未做。
- 精确卡片定位：原生 Workbench 仍只到页级（plan→Tasks、tool→Activity），外部 UI 只能拿 `cards` 自行定位。
