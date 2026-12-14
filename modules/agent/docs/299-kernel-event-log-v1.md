# G191 后续：C++ 内核事实层 v1

> 目标：把 `agent-evolution` 的事件日志内核语义搬进现有 Godot C++ Agent，而不是只保留一份 UI 时间线。
> 本阶段先落“事实层 + 历史投影 + 持久化插话队列”，主循环仍复用现有工具/流式/权限实现，避免一次性替换造成回归。

## 1. 事件信封

`TurnJournal` 每行现在写 v1：

```json
{"v":1,"seq":1,"id":"32 hex","ts":178... "session":"chat_1","turn":1,"step":2,"type":"tool/result","payload":{...}}
```

- `seq` 会话内单调递增，从 1 开始。
- `id` 32 位十六进制，按 `session:seq:ts:size` 哈希生成，不依赖随机源。
- `turn/step` 只在 1-based 有意义时出现；`agent/inbox`、`session/import` 等跨轮事件不带 turn。
- `payload` 是新字段；旧文件的 `data` 行在加载时规范化为 v1，不重写旧文件。

`events()` 仍返回 `seq/turn/step/type/at/data` 的旧视图，Dock 时间线不需要改；新增 `project_messages()` 从 `payload` 投影模型消息。

## 2. 完整消息与投影

当前写入的事件包括：

| 事件 | payload |
|---|---|
| `session/system` | `text`（新会话首次写入；旧会话由 `session/import` 携带） |
| `user/message` | `text`、`steering`、`plan`、`attachmentCount` |
| `assistant/message` | `text`、`reasoning`、`toolCalls`、`stopReason` |
| `tool/result` | `callId`、`tool`、`ok/code/message`、`output`、`recovered` |
| `tool/recovered` | `callId`、`reason` |

`project_messages()` 以最近的 `session/import` 为基线：导入前是旧 ChatStore 历史，导入后完全由事件投影。新会话首次 `ask()` 会把 system prompt 写成 `session/system`，投影时作为第一条 system 消息；`_start_request()` 仍会用当前 prompt 覆盖它，所以改提示词不会读到旧文本。这样新会话不需要同时维护“模型历史”和“UI 时间线”两份真值。

## 3. 崩溃恢复不再只靠 ChatStore

旧逻辑由 `ChatStore` 在加载时补 `outcome_unknown` 工具结果。现在：

- 如果投影缺少 `recovered`，从 ChatStore 缓存合并一次，并追加 `tool/recovered` 事件；
- 投影本身也能识别 `tool/recovered`，下次启动不再依赖缓存；
- `session/repair` 事件仍保留给时间线。

## 4. 插话队列持久化

`next-step` 队列改成事件拼接：

```json
{"type":"agent/inbox","payload":{"target":"next-step","start":1,"removed":0,"inserted":[{"id":"...","text":"...","source":"user","at":...}]}}
```

- 入队：`start = 当前长度`，`removed = 0`；
- 消费：`start = 0`，`removed = 1`；
- 删除：对应索引的 `removed = 1`；
- 启动/切换会话：按日志重放拼接，恢复未消费的插话。

这对应 Rust 内核的 inbox splice 语义：消息不直接改数组，而是追加一条可重放的操作。

## 5. 重复调用守卫

移植 `loop/repeat.rs`：

- 以 `tool#canonical(args)` 为键，Dictionary 递归按键排序后再比较，避免 `{"a":1,"b":2}` 与 `{"b":2,"a":1}` 被当成两次不同调用；
- 同一用户消息后的第 3、5、8 次相同调用只加 `[reminder]`，工具照常执行；
- 第 12 次直接返回 `repeat_refused`，不再执行；
- 新用户消息重置计数。

这与 Rust 内核的“计数请求而不是执行结果”一致：被计划模式或审批拦下的调用也会计数，重放日志时得到同样的提醒。

## 6. Token 预算口径

`ContextBuilder::estimate_tokens()` 从“4 ASCII 字节/token”改成 kernel `budget.rs` 的口径：

- ASCII：3 字节/token，向上取整；
- 非 ASCII：1 字符/token；
- 每条消息另加 4 token 的 role/分隔符开销。

这是故意偏高的上界，只用于判断是否该压缩，不替代 provider 返回的 usage。

## 7. 五段 hooks 与 dispatch

`AgentHost` 现在是 hook 注册表和只读事件分发面：

- `register_hook(name, phase, handler)` / `unregister_hook(name)` / `list_hooks()` / `has_hooks(phase)`；
- phase 只接受 `pre-step`、`request`、`request-error`、`pre-tool`、`post-tool`，最多 64 条；
- 每个 hook 收到一个 Dictionary，至少含 `phase/turn/step`，按 phase 追加 `messages/tools/call/result/attempt...`；
- 没有注册 hook 时，请求和工具路径不会构造 hook 上下文，行为与之前一致。

返回值按 phase 严格校验，错 phase 的键会以 `hook_failed` 拒绝，不做半应用：

- `pre-step`：`{"messages": Array}`，替换本轮请求消息；
- `request`：`{"messages": Array, "tools": Array}`，替换完整请求；
- `request-error`：`{"retry": true}`，在传输策略之外多买一次重试；
- `pre-tool`：`{"deny": true, "code": "...", "message": "..."}`，不执行工具，结果码默认 `hook_denied`；
- `post-tool`：`{"result": Dictionary}`，替换即将写入历史的工具结果。

每次真正改变请求、工具结果或重试决策都会追加 `hook/rewrite`，payload 含 `phase/hooks/action`，工具阶段还带 `tool/call_id`。hook 自身抛错或返回非对象时追加 `hook/failed`。

`TurnJournal` 追加成功后通过 `AgentHost::emit_kernel_event()` 发出 `kernel_event(event)` 信号。它只做观察，不能否决或改写事件；事件已经先落盘。这样 GDScript/插件能实时看到 `user/message`、`assistant/message`、`tool/result`，而内核不需要为 UI 维护第二套状态。

## 8. 事件序列

一次正常请求现在按以下顺序落盘：

`step/start` → `request/header` → `request/start` → `llm/call` → `assistant/attempt(status=completed)` → `step/end`，工具轮随后是 `tool/call` → `tool/decision` → `tool/result`。

失败尝试在 `assistant/attempt(status=failed)` 之后写 `retry/decision`、`error`，再进入 `retry/scheduled` / `retry/started` 或 `turn/end`。重试、分叉或改写工具结果时会写 `session/snapshot` 作为新的投影基线。

工具被拒绝时，`tool/result` 之前先写 `tool/denied`，覆盖 `*_denied`、`unknown_tool`、`policy_denied`、`rejected_by_preference`、`repeat_refused`、`rejected_by_user`、`rejected_by_parent` 与 `approval_expired`。审批路径已有 `approval/asked`、`approval/decided`，超时补 `approval/expired`。

## 9. 附件 blob 存储

附件正文不再塞进 JSONL：

- `TurnJournal` 在日志目录旁维护 `blobs/`，`put_blob(bytes)` 用 SHA-256 前 32 位十六进制命名，先写临时文件再 rename，避免读到半截文件；
- `get_blob(name)` 只接受 32 位十六进制名，越界路径在拼路径前就被拒绝；
- `user/message` 的 `attachments` 写 `{blobId, mediaType, bytes, ...}`，不写 `base64`；
- `agent/inbox` 的插话附件同样只写引用；
- `project_messages()` 和插话恢复调用 `resolve_attachments()`，把 `blobId` 还原成 `base64` 给模型/UI；blob 丢失时保留引用，不伪造空图。

## 10. ChatStore 退为缓存

消息的第一写入方现在是事件日志，ChatStore 只保存界面快照：

- `_append_message()` 不再直接写 ChatStore；没有 journal 的极少数会话才回退到旧路径；
- `retry`、`fork`、编辑后重跑单个工具结果这类会改写历史的动作，先写一条 `session/snapshot`（消息正文 + 原因），投影以最新的 `session/import` 或 `session/snapshot` 为基线；
- `chat_active_messages()` / `chat_messages(当前会话)` 在 live agent 存在时直接返回事件投影，不再读可能落后的缓存；
- 切换会话、新建会话和编辑器退出时调用 `persist_cache()`，把当前投影一次性物化进 ChatStore；
- 切回同一会话时投影条数稳定，不会把重试前的旧消息再叠一遍。

## 11. 失败决策矩阵

pre-content 失败统一走 `_retry_decision()`：

- 分类：`transport`、`timeout`、`rate_limit`、`server`、`stream`、`auth`、`not_found`、`request`、`client`；
- `default` 只重试前五类瞬时错误；`always` 重试全部；`never` 不重试；`request-error` hook 可额外买一次，但不会无限扩预算；
- 预算与 fallback 链绑定：无 fallback 时同模型重试一次，有 fallback 时按链切换；
- 每次失败写 `retry/decision`（包含 `class/retry/policy/budget/fallback_model/http_status/hook`），真正排期时再写 `retry/scheduled`；
- 401/403 等鉴权失败在 `default` 下只请求一次，不会拿同一个坏 key 反复烧配额。

## 12. 工具生命周期统一

串行和并行共用同一个前置分类器 `_classify_tool_call()`：

- 先解析函数名，再查团队策略、用户偏好；拒绝原因统一为 `unknown_tool`、`policy_denied`、`rejected_by_preference`；
- 每次调用在 `tool/call` 之后写 `tool/decision`（`action=run|deny`、`source`、`code`），拒绝随后仍写 `tool/denied` 与 `tool/result`；
- 并行批次改为调用同一分类器；重复守卫新增 `peek()`，批次开始前若同参数调用已到提醒/拒绝阈值，就退回串行路径，避免并行绕过 `RepeatGuard`；
- 并行路径没有 pre-tool hook 时才启用，保持 `tool/call -> hook -> tool/result` 的单条顺序。

## 13. 验证

- `build.ps1 -Jobs 8`：EXIT=0，`4.8.stable.custom_build.6a4c1b342`
- `tests/g400_agent_kernel.py`：三阶段 `kernel/store/compact` 全部 `G400_FAILURES=0`
- v1 信封逐行校验：`seq` 连续、`id` 32 位、`session` 非空、`user/message`/`assistant/message`/`agent/inbox` 存在、assistant `toolCalls` 与 tool `output` 有正文
- 重复守卫：12 次相同调用，3 次提醒、1 次 `repeat_refused`，历史里能看到拒绝文本
- 事件分发：插件连接 `kernel_event` 后能收到 `user/message`、`assistant/message`、`tool/result`
- 五段 hook：pre-step/request 重写消息、pre-tool 拒绝 `task.status`、post-tool 改写结果、request-error 在 `retry_policy=never` 下强制重试一次，全部 `G400_PASS`
- 事件序列：`step/start`、`request/header`、`llm/call`、`assistant/attempt` 与永久失败时的 `error` 均可见，失败探针 `phase=failed`
- 拒绝事件：pre-tool 拒绝与 repeat guard 拒绝都写 `tool/denied`，随后仍有 `tool/result`
- 附件 blob：`agent/inbox` 只写 `blobId`、不写 `base64`，`blobs/` 下能读到原始字节；投影/恢复能把引用还原成 base64
- 历史回写：`llm_retry` 写 `session/snapshot`，切到新会话再切回原会话时历史条数不变
- 失败决策：`FAIL_PROBE` 500 写 `retry/decision` 并重试；`AUTH_PROBE` 401 只请求一次，`retry/decision.class=auth` 且 `retry=false`
- 工具决策：`DENY_PROBE` 调用不存在的函数名，`tool/decision.action=deny`、`code=unknown_tool`，同时写 `tool/denied`

## 14. 内核补齐：持久性、分叉、压缩、预算、投影、工具检索

这一轮把与参考内核的六个实质差距补齐，仍然保持旧工具/权限/流式路径不变。

### 14.1 日志锁、fsync 与损坏计数

- 每个 journal 旁边有 `<journal 路径>.lock` 侧车文件：Windows 用 `CreateFileW` 共享模式 0，POSIX 用 `flock(LOCK_EX|LOCK_NB)`；拿不到锁时 `lock_conflict=true`，写入被拒绝，不会两个 Agent 同时写一份日志。
- 数据文件另开原生同步句柄：Windows `FlushFileBuffers`，POSIX `fsync`；`fsync_every=1` 表示每条事件都落盘，`set_fsync_every(0)` 可关闭。
- 编辑器默认开启 safe save，`FileAccess` 会以 `_SH_DENYRW` 打开文件，导致同步句柄 `ERROR_SHARING_VIOLATION`。`_ensure_open()` 和 `clear()` 在打开 journal 前后临时关闭/恢复 `FileAccess::set_backup_save()`，让日志文件以共享方式打开；fsync 句柄与写入句柄指向同一文件。
- 计数：`bad_lines/invalid_records/duplicate_seqs/unknown_types/lock_failures/sync_failures` 由 `summary()` 和 `integrity()` 暴露；重复 seq 在加载时跳过，坏行不阻塞后续事件。
- `close()` 先 flush、fsync，再关同步句柄，最后释放锁；析构函数调用 `close()`，避免 Agent 销毁后锁泄漏。

### 14.2 真分叉

`AgentHost::llm_fork()` 不再复制内存消息：

1. 校验 `message_index` 指向源会话可见的 user 消息；
2. 取该消息之前的可见 prefix；
3. `ChatStore::create_chat()` 新建 chat，复制 provider/model/reasoning/roles/approvals/tool_preferences/plan_mode/team_state；
4. 新 `LlmAgent` 初始化**新的 session 日志**，写 `session/fork` provenance（父 chat、父消息索引、父 session）；
5. 在新 chat 上 `ask(prompt)`，返回 `chat_id/parent_chat_id/forked=true`。

父 chat 和父 journal 完全不变；不是截断原日志，也不是在父日志里插一条“分叉”再继续。

### 14.3 压缩事件化

`ContextBuilder` 仍为当前请求生成确定性摘要，但摘要同时写进 `compaction/summary`：

```json
{"type":"compaction/summary","payload":{"summary":"...","keepTurns":1,"replaces":{"from":1,"to":<cut_seq>}}}
```

- `TurnJournal::compact_to(summary, keep_turns)` 从最新 turn 往前找 `latest_turn - keep_turns` 之前最后一个 `turn/end`，只在这个完整边界切；
- 旧日志不重写、不截断；`compacted_through_seq` 防止同一范围重复压缩；
- `project_messages()` 按 `replaces.from/to` 跳过旧事件并插入 `<compacted-history>` system 消息，无论当前是否存在 `session/import`/`session/snapshot` 基线；
- 每次 `compact_to()` 切出新边界后追加一个 `session/snapshot` 压缩检查点：基线 payload 带 `compacted.through/summary`，消息列表从摘要边界开始，并重新保留原始 user 请求，避免快照把已压缩的整段历史又塞回上下文。

### 14.4 预算计入工具 schema 与图片

- `ContextBuilder::build(messages, system, budget, tools)` 新增可选 `tools` 参数；
- `estimate_tool_tokens()` 把工具 schema 的 JSON 计入预算；
- 图片固定按 2048 token/张估算，`images` 数组和 content 里的 `image_url/input_image/image` 都计入；
- `history_budget = max(256, budget - tool_tokens)`，系统截断、保留比例、工具结果修剪、最终裁剪都改用 `history_budget`；
- `info` 增加 `tool_tokens/history_budget_tokens/history_tokens/tools/compaction_summary`，`used_tokens/over_budget` 改为含工具的总量。

### 14.5 完整投影

`TurnJournal::project_state()` 一次返回：

- `messages`：复用 `project_messages()`；
- `turns`：`turn/start`/`turn/end` 组成 `running/complete/done:*`；
- `calls`：`tool/call`、`tool/decision`、`tool/denied`、`tool/result` 组成 `pending/denied/ok/error`；
- `approvals`：`approval/asked`、`approval/decided`、`approval/expired` 组成 `pending/approved/rejected/expired`；
- `counters`：user/assistant/tool/error/denied/turns/approvals/records/dropped_records。

`LlmAgent::journal_projection()` 和 `AgentHost::llm_journal_projection(chat_id)` 把这份状态暴露给 GDScript/插件，不需要再靠 UI 自己拼时间线。

### 14.6 `tool_search` 按需加载

模型默认只看到常驻 core 工具，长尾工具通过一个虚拟 `tool_search` 进入请求：

- core：`workspace.read/write/apply_patch/search/batch/diagnostics`、`scene.*`、`resource.*`、`task.*`、`agent.spawn/wait/cancel/team`；
- `tool_search` 参数 `query` 必填、`limit` 1..5，对工具 name/summary/capability 做大小写不敏感子串匹配，跳过 core 和已加载项；
- 命中项写入 `loaded_tool_names`，返回紧凑 `{name,summary,capability}`，下一次请求 `_build_tools()` 才把完整 schema 加上；
- `tool_search` 自身走 `source=kernel`，不受 team/偏好拦截；`loaded_tool_names` 在 `_clear_state()` 清空。

### 14.7 验证

`g400_agent_kernel.py` 新增探针：

- `journal_lock`：`lock_held=true`、`lock_failures=0`；
- `journal_projection_messages/counters`：投影有消息和 user 计数；
- `tool_search_ask/done/loaded/result`：mock 让模型调用 `tool_search`，下一次请求确实多出 `engine.info`；
- `fork_base_* / fork_created/new_chat/chat_count/active/child_journal/provenance`：子 chat 新建、父 chat 不变、子日志有 `session/fork`；
- `compact_base_* / compact_summary_event/compact_boundary/compact_fsync`：两条 turn 后压缩写入 `compaction/summary`，`compacted_through>0`，`sync_failures=0`。

### 14.8 模型摘要器

确定性 digest 仍是压缩的第一层；模型摘要只做同范围升级：

- `LlmConfig.model_summarizer` 默认 true，可通过 `llm_configure` 关闭；
- `TurnJournal::replace_compaction(summary)` 不重写旧日志，只追加一条相同 `replaces.from/to` 的 `compaction/summary`，投影取最新一条；
- 摘要请求由一个 detached、ephemeral 子 `LlmAgent` 发起：复制父配置、`max_steps=1`、`summary_only=true`、`model_summarizer=false` 防递归、host 为空，不写 ChatStore/journal；摘要器使用独立的最小 system prompt，不继承主 Agent 的工具与收尾规则；
- `summary_only` 必须在 `ask()` 之后再置位，因为 `ask()` 会重置单轮状态；否则推理模型会退回普通 Agent 回合，在 `max_tokens` 内输出预算提示而不是摘要；
- 摘要子 Agent 的 `max_tokens = CLAMP(parent.max_tokens * 4, 2048, 4096)`：真实推理模型会先消耗隐藏 reasoning token，512 的上限会把摘要正文挤空；ephemeral 摘要器也不追加面向用户的步数预算行；
- 父 Agent 空闲 800ms 后才启动摘要，避免和主请求抢 provider 配额；失败或超时写 `compaction/model_failed`，保留 digest，不影响主流程；
- 只有 `compact_to()` 真正切出边界后才启动；若目标范围在完成前变化，摘要被丢弃，不会覆盖新范围；
- 压缩检查点用 `ContextBuilder` 报告的 `dropped_messages` 截断快照基线，跳过 runtime 快照，并把第一条原始 user 请求重新钉在基线里；重启后 `load_messages()` 从该基线恢复摘要和边界后的消息，不再恢复压缩前整段。

### 14.9 MCP 客户端

`modules/agent/mcp/mcp_client.*` 把外部 MCP server 的工具接进同一 `ToolRegistry`：

- 两种传输：stdio（`OS.execute_with_pipe`，换行分隔 JSON-RPC）和 Streamable HTTP（`HTTPClient` POST，兼容普通 JSON 与 SSE `data:` 帧，记录 `Mcp-Session-Id`）；
- 配置：项目根 `.agent/mcp.json`，回退 `user://agent_mcp.json`；支持 `servers` 数组和 Claude Desktop 风格 `mcpServers` 字典；
- 启动时依次 `initialize`、`notifications/initialized`、`tools/list`；工具注册名 `mcp.<server>.<tool>`；
- `inputSchema` 原样作为工具 `parameters`，`passthrough_args=true`，不经过 `ParamSpec` 扁平化；
- `annotations.readOnlyHint=true` 映射 `mcp.read/T1/parallel_safe`，否则 `mcp.write/T2/requires_confirmation`；写工具在只读会话不可见；
- `CapabilitySet` 新增 `mcp.read/mcp.write`（bit 12/13），`read_only/write/full` 已授予；
- server 在 `initialize` 声明 `resources` 时注册 `mcp.<server>.list_resources/read_resource`，声明 `prompts` 时注册 `mcp.<server>.list_prompts/get_prompt`；四个都是 `mcp.read/T1` 只读工具，内部仍调用真实 `resources/list`、`resources/read`、`prompts/list`、`prompts/get`，模型因此能通过同一条工具通道读资源和渲染提示词；
- `AgentHost` 延迟加载，`mcp_status()` 返回 `loaded/servers`，`mcp_reload()` 移除旧 `mcp.*` 工具、重启 server 并失效工具缓存；停止的旧 client 保留到管理器析构，避免旧 ToolDef 闭包悬空；
- 设置窗口新增 `MCP` 页：显示已加载 server 数、远程工具数，以及每个 server 的传输、工具数和运行/错误状态；`Edit config` 打开 JSON 编辑器，`McpConfigSaveButton`（Save & Reload）先做结构校验再原子写盘、备份旧文件（`.bak`）并调用 `mcp_reload()`；非法 JSON、缺失名称、无 `command` 的 stdio server、无 `url` 的 HTTP server、重复名称都在写盘前拒绝，错误显示在 `McpConfigError`；
- 配置读写走 `AgentHost::mcp_config_text/mcp_save_config`：路径解析与客户端一致（项目 `.agent/mcp.json` 优先，回退 `user://agent_mcp.json`），支持 `servers` 数组和 Claude Desktop `mcpServers` 对象；项目无配置时从 UI 保存会创建项目文件，不会静默写入用户级回退；
- HTTP 响应体按 `Content-Length` 轮询读完，SSE 帧先按 `data:` 提取，避免把 `event:` 行直接喂给 JSON 解析。

### 14.10 验证补充

`g400_agent_kernel.py` 新增：

- `compact_model_summary/compact_model_no_failure`：等待摘要子 Agent 完成后，`compaction/model` 至少一条且无 `model_failed`；
- `compact_projection_summary/compact_snapshot_checkpoint`：投影里有 `<compacted-history>`，且日志新增 `session/snapshot` 检查点；
- 新增 `compact_reload` 阶段：压缩阶段把 chat id 写到 fixture，另起一个编辑器进程重新 `llm_select_chat`，断言恢复出的历史里仍有 `<compacted-history>`，证明不是同进程缓存而是日志投影恢复；
- 新增 `compact_real` 阶段：指向真实 OpenAI 兼容 provider（`127.0.0.1:3425/v1`，模型 `workbuddy-ai/hy4flash-free`），新建 chat 后发起两轮真实对话并强制压缩，断言 `compacted_through>0`、存在 `compaction/model`、无 `model_failed`、最新摘要 `model=true`、摘要包含两轮事实（`OK`/`DONE`）且不含预算/截断提示、投影的 `<compacted-history>` 使用该摘要；网关不可达时阶段自动跳过并明确打印 `G400_REAL=SKIPPED`。
- 第四个 `mcp` 阶段：真实启动 Python stdio server、普通 HTTP server、SSE HTTP server，断言 `servers=3/tools=8`、read/write 能力位、stdio/HTTP/SSE 三次真实 `tools/call`、写工具在只读会话不可见、`resources/list`/`resources/read`/`prompts/list`/`prompts/get` 四条真实调用，以及 `mcp_reload` 后工具数不变。
- 第五个 `mcp_llm` 阶段：走完整模型路径，模型先 `tool_search("mcp.g400")` 发现 MCP 工具，下一轮直接调用 `mcp.g400.echo`，断言工具结果 `echo:mcp-llm` 与最终回答 `MCP_LLM_OK`，证明 MCP 工具能经函数名映射被模型真实调用。

`g401_mcp_real.py` 用官方 `@modelcontextprotocol/server-filesystem` 做第三方兼容验收：项目根 `.agent/mcp.json` 指向本地 Node 与官方 server，14 项断言覆盖 `initialize`、`tools/list`、`read_text_file` 真实读文件、`list_directory`、read/write 能力位与 `inputSchema` 原样保留。

`g402_mcp_ui.py` 复用同一份官方 server 配置，在 headless 编辑器里点开设置、切到 `MCP` 页，断言状态摘要为 `1 server(s) / 14 remote tool(s)`、server 行显示 `filesystem · stdio · 14 tool(s) · running`，再按 `Reload MCP servers` 后状态与行仍在；随后打开 `Edit config`，确认配置正文进入编辑器、非法 JSON 被拒绝且磁盘文件不变、把 server 改名为 `filesystem_ui` 后保存会真实重载并显示 14 个工具、`.bak` 存在、再用原文保存能恢复 `filesystem` 行。

`g403_mcp_external.py` 同时启动三个已发布的外部 stdio server：`@modelcontextprotocol/server-filesystem`（14 工具）、`server-memory`（9 工具 + `memory://knowledge-graph` 资源）、`server-everything`（18 工具 + 4 提示词 + 7 个静态文档资源）。断言 3/3 running、42 个远程工具、文件读取正文、memory `read_graph` 与资源读取、everything `echo`/`get_sum`（2+40=42）、`simple-prompt` 渲染、`resources/list` 取首条 URI 后真实 `resources/read`；不依赖 mock server。测试前安装命令写在脚本头部，`G403_MCP_DIR` 指向 `node_modules` 所在目录。

## 15. 能力包：skill 扫描器与 `skill.load`

上游 `crates/skill`（scanner + support）与 `crates/runtime/src/wiring/skills.rs` 在这里对应 `modules/agent/skill/`。

### 15.1 扫描契约

`scan_skills(roots)` 只扫描 `root/<name>/SKILL.md` 一层，从不递归进技能目录，扫描时不读正文：

- 目录里只有 `SKILL.md.disabled` 视为运维主动关停，既不入册也不报错；
- 没有 `SKILL.md`、`SKILL.md` 是目录、frontmatter 解析失败、名称非法、同名重复都进 `skipped`（带原因）；
- 正文读取上限 1 MiB，超出截断并记 warning；
- 名称取 frontmatter.name，缺失回退目录名；`/`、`\`、控制字符、`.`、`..` 一律拒绝，避免技能名变成路径；
- 两个 root 指向同一目录（符号链接环或重复配置）只收一次；
- 根目录不存在是正常状态（`skills/`、`user://agent_skills` 常常还没建），静默跳过，避免把真正的告警淹没。

默认 root 是 `<project>/.agent/skills`、`<project>/skills`、`user://agent_skills`，`user://` 在扫描前 globalize。

### 15.2 frontmatter 是标量子集，不是 YAML

`parse_skill_frontmatter()` 只接受：首行 `---`、`key: value` 行、闭合 `---`、其余为正文。

- 缩进续行、`- ` 列表、`|`/`>` 块标量都不支持：**丢弃该 key 并记 warning，绝不猜测**；
- `#` 注释行跳过；重复 key 保留第一个并告警；非法 key 名忽略并告警；
- 围栏未闭合是致命错误（该技能进 `skipped`）；
- 没有 frontmatter 时名称回退目录名并告警；
- 有 frontmatter 却没有 `description` 的技能直接拒绝：清单里无法展示，模型也就发现不了它。

### 15.3 工具与安全边界

只有一个工具 `skill.load`（`workspace.read` / T1 / 只读）：

- `list=true` 返回清单 + `skipped` + `warnings`；
- `name` 命中则返回正文，正文后追加 `Files in this skill's directory: …`；
- `name` 缺失返回 `bad_args`，未知名称返回 `skill_not_found`，两者都把已安装列表带回给模型，让它下一步能自我纠正；
- `file` 读技能目录内的辅助文件：绝对路径、`..` 越界、盘符一律 `skill_outside_dir`。技能是第三方内容，这一层包含性校验防的是 prompt injection 借 `../../config.json` 把项目外文件读出去；
- 正文与文件输出分别按 32000 字符 / 512 KiB 截断并标记 `truncated`。

### 15.4 让模型不用先问就知道有哪些技能

`AgentHost::skills_reload()` 在启动时执行一次，把 `Available skills: name (description); …` 折叠进 `skill.load` 的工具描述（`ToolRegistry::set_summary`）。这样清单随每次请求的 `tools` 一起到达模型，不需要先花一次调用探路；技能太多时只列前 24 个并附 `…and N more (call with list=true)`。

`skills_status()` / `skills_reload()` / `skill_roots()` 已绑定到 `AgentHost`，供 UI 与探针使用；`skills_reload()` 会失效工具缓存。

### 15.5 验证

`g404_skills.py`（41 项，0 失败）在真实 headless 编辑器里搭了 9 个技能目录，覆盖：清单与排序、禁用静默、未闭合/缺描述/空目录/重名进 `skipped`、无 frontmatter 回退名、嵌套值丢 key 告警、1 MiB 截断、正文不含 frontmatter、辅助文件读取、`../..` 与绝对路径越界拒绝、未知名称与缺参数带清单、启动日志 `AGENT_SKILLS_LOADED`。

`g404m_skills_model.py`（8 项，0 失败）用真实网关（`127.0.0.1:3425/v1`）验证发现链路：把内核真实 `tools/list` 原样交给模型，模型在 150+ 工具里自己选中 `skill.load`、要求清单、内核真实执行、模型再据结果答出技能名与描述。网关不可达时打印 `G404M_REAL=SKIPPED` 跳过。

## 16. 网络能力：`net.fetch` 与 `net.read`

上游 `crates/net`（http/tls/proxy/url/html）在这里收敛成一个只读工具，落点是 `modules/agent/net/net_fetch.*`。

### 16.1 为什么加第 15 个能力位

网络出口不是文件读取：一次 GET 就能把项目内容塞进查询串发出去。因此新增 `net.read`（bit 14），并**只在 `write()` 及以上授予**：严格只读运行里 `net.fetch` 既不出现在 `tools/list`，直接调用也被 `not_visible` 拒绝。`full()` 的位掩码同步改成 `(1u << 15) - 1`。

### 16.2 抓取行为

- 只接受 `http`/`https`，`file://`、无 scheme、缺 host、端口越界一律 `net_invalid_url`；
- 一次请求一个连接，3xx 由调用方解析 `Location` 后重发，最多 5 跳，超过返回 `net_redirect_limit`（重定向环不会被静默跟随）；
- `Location` 支持绝对地址、`/path` 与相对路径三种形态；
- 正文最多 4 MiB，超时按 `timeout_sec`（5–60 秒）在 connect / request / body 三个阶段都生效；
- HTTP ≥ 400 返回 `net_http_error`，`data` 里带 `status` 与 500 字节摘录，方便模型判断是路径错还是站点错；
- `format`：`text` 默认把 HTML 转纯文本，`json`/`raw` 原样返回；`max_chars`（500–60000）截断并写 warning，正文末尾带 `… [truncated]`。

### 16.3 HTML 转文本

`html_to_text()` 先整段剔除 `<script>`/`<style>`/注释（脚本源码进上下文既浪费 token 又容易被当成指令），再把块级标签和 `<br>` 映射成换行、行内标签直接丢弃，然后解码实体（`&amp;` `&lt;` `&gt;` `&quot;` `&apos;` `&nbsp;` `&mdash;` `&ndash;` `&hellip;` `&copy;` 与 `&#NN;`/`&#xHH;`），最后折叠空白与连续空行。未知实体原样保留，不猜。

### 16.4 验证

`g405_net_fetch.py`（31 项，0 失败）起一个真实 `http.server`：`/doc` 的 HTML 带 script/style/注释/实体/列表/代码块，断言正文保留、脚本与样式不出现、实体解码正确；`/redirect` 断言跟随并回报 `final_url` 与 `redirects=1`；`/loop` 断言 `net_redirect_limit`；`/json` 断言 JSON 原样与 `content_type`；`/missing` 断言 404 走 `net_http_error` 且保留 `status`；`/big` 断言 `max_chars` 与截断标记；另用 `https://example.com/` 走真实 TLS 断言语义提取。第二次以 `--agent-read-only` 启动，断言 `net.fetch` 不可见、`workspace.read` 仍可见、直接调用返回 `not_visible`。

## 17. 命令能力：`exec.run`

上游 `crates/exec`（shell、超时、kill、输出分离）在这里落成 `modules/agent/exec/exec_tools.*`：唯一工具 `exec.run`，能力位 `exec.run`（bit 15，**只在 `danger()` 及以上授予**），tier T3，`requires_confirmation = true`。

### 17.1 参数与边界

- `command`：整条命令行，原样交给嵌套解释器，字符串里的引号不会被我们改写；
- `cwd`：相对项目根，必须落在工作区内（绝对路径、`..` 越界 → `exec_outside_workspace`；不存在 → `exec_bad_cwd`）；
- `timeout_sec`：1–600 秒，默认 60；到点 `kill()` 整个作业对象，返回 `timeout`；
- 非零退出码**仍返回 `ok=true`**（模型需要看到 stderr 自我修正），退出码原样放在 `data.exit_code`；
- 取消（用户中断）返回 `cancelled`；`data.launch` 保留真实命令行，便于排查。

### 17.2 为什么是嵌套解释器

第一版把命令写成临时目录里的 `run.cmd` 再 `cmd /c "脚本"`，在受限令牌下**永远**只得到 `exit_code=1`、三个捕获文件全空。逐个实验后确认两件事：

1. 容器的 AppContainer 令牌**不能执行批处理**：`cmd /c 某个.cmd` 直接返回 `Access is denied`；
2. 把 `> out 2> err` 追加在复合命令行尾部，只会作用在最后一段，`echo a & echo b 1>&2` 会被并进同一条流。

现在的形态是 `cmd /c cmd /c "<command>" > out 2> err`（POSIX 用 `sh -c '…'` 一层）：内层解释器重新解析整条命令，外层只负责把两个流各写一个文件，内层的退出码自然成为外层退出码，因此**不需要 status 文件**。

### 17.3 沙箱环境的两个修正

`_build_environment()` 现在显式构造子进程环境块（`CREATE_UNICODE_ENVIRONMENT`）：

- 丢掉名字里带 `KEY`/`TOKEN`/`SECRET`/`PASSWORD`/`AUTH`/`SESSION`/`COOKIE`/`PRIVATE`/`CREDENTIAL` 的变量。之前 `exec.run` 的子进程能读到编辑器继承的全部环境（含网关 key），等于把密钥交给模型；
- 补上隐藏的 `=<盘符>:` 当前目录项。缺了它，`cmd` 在 D: 上的相对路径解析会错位（实测 `attrib` 报 `Path not found`、`dir` 报 `Access is denied`）。

### 17.4 容器里做不到的事（已知限制，写进工具描述）

- **没有网络**：AppContainer 未授予 `internetClient`，`ping` 直接返回 `Unable to contact IP driver`，`npm install`/`git clone` 这类需要出网的命令会失败；读网页走 `net.fetch`。
- **盘符级查询被拒**：`dir`、`vol`、`attrib`、`xcopy`、`robocopy` 会因为枚举/卷信息被拒而失败；目录枚举本身是好的（`for %f in (*) do @echo %f`、`PowerShell` 的 `[IO.Directory]::GetFiles()`、以及语言自带的 file API 都正常），`Godot`/`SCons`/`Python` 构建脚本受影响不大。

### 17.5 验证

`g406_exec_run.py` 29 项 0 失败：注册与描述、`echo` 正常输出与退出码、真实工作目录、`sandbox enforced`、stdout/stderr 分离（`echo out & echo err 1>&2`）、非零退出码（`exit /b 7`）与 stderr 保留、`cwd` 生效与三种越界拒绝、超时被 kill（`Start-Sleep 8` + `timeout_sec=1`，`duration_ms<6000`）、1 MiB 输出截断与 warning、子进程能读到 `project.godot`；另起 `--agent-allow-danger` 断言不带 `confirm` 返回 `confirmation_required`、带 `confirm` 能跑；再起 `--agent-write` 断言 `exec.run` 不可见、直调 `not_visible`。同轮回归：`g285_sandbox` 16/16（环境块改动没有打断探针与插件路径）、`g404` 41/0、`g405` 31/0。


## 18. 目标能力：`goal.start` / `goal.status` / `goal.end`

上游 `crates/goal`（domain / fold / runtime 三层）在 C++ 侧落成 `modules/agent/goal/goal_model.*`，工具是 `goal.start`、`goal.status`、`goal.end`。新增能力位 `goal.write`（bit 16，`write()` 及以上授予，所以严格只读运行里起目标会被隐藏）；`goal.status` 只读，走 `workspace.read`。

### 18.1 状态在日志里，不在内存里

三条事件就是状态：`goal/created`（goalId / text / maxRounds / revision）、`goal/continued`（round / revision）、`goal/ended`（reason / revision）。`goal_fold()` 是状态机，`goal_next_action()` 是决策，两者都只吃一个事件数组，没有锁、没有定时器、没有成员变量，因此整条生命周期可以在一段日志上推演，也可以在重启后从同一个文件恢复。

折叠规则和上游一致：**最近一个 `goal/created` 胜出**；名字对不上的行一律忽略（旧目标的尾行不能结束新目标）；无法解析的载荷跳过而不是报错；`revision` 缺失读作 0 且只增不减（`max`），所以老日志能直接续上。

### 18.2 预算按“回合”算

`rounds` 记的是日志里已开的续轮数，所以已花回合是 `rounds + 1`（第一回合随 `goal/created` 就花了）。`max_rounds` 是回合预算而不是续轮预算：`max_rounds = 3` 一共 3 个回合，第 3 个回合结束后 `rounds + 1 = 3 >= 3` → `exhausted`。默认 10 回合，工具上限 50。

### 18.3 驱动点在回合结束

`LlmAgent::_finish_stream()` 收尾（写完 `turn/end`）之后调用 `_goal_after_turn()`：

- 目标不活跃 / 子代理 / 只读代理 / 关闭 `auto_continue` / 命中缓存 → 不驱动；
- 还有预算 → 追加 `goal/continued`（round = rounds + 1，revision + 1），把续轮提示词塞进 next-step 队列、领取成一条 user 消息、`_start_request()` 立刻开下一回合；
- 预算用完 → 追加 `goal/ended{reason:"exhausted"}`，不留一个永远没人继续的活跃目标。

续轮提示词是常量（`继续推进目标：{goal}…`），不是拼计数器的字符串：同一段日志跑两次必须得到逐字节相同的提示词，否则日志不足以解释自己。

### 18.4 验证

`g407_goal.py` 两阶段 33 项 0 失败，真实编辑器 + 真实回合循环 + mock provider：

- `main`：初始无目标；空文本 / 0 预算被拒；`goal.start{text,max_rounds:3}` 后 rounds=0、revision=0、next_round=1、提示词带目标文本；`goal.status` 立刻读回同样数字；配好 mock 后 `llm_ask` 一个回合，驱动自己续了两轮（mock 恰好收到 3 次请求），状态变 `exhausted`、rounds=2、turns_used=3、decision=`stop: exhausted`；日志里 1 条 `goal/created`、2 条 `goal/continued`、`goal/ended{reason:"exhausted"}`；随后起第二个目标，`goal.end{reason:"exhausted"}` 被拒（那是驱动器写的词），`goal.end{reason:"blocked"}` 生效。
- `resume`：**同一个项目、新进程、不配模型、不跑回合**，`goal.status` 仍报 `blocked` 与 `second goal` —— 状态确实只从磁盘日志折叠出来。

同轮回归：`g162` 全权模式（工具面 158、能力位 17，全权下角色策略被绕过、子代理无需批准即可写文件）。


## 19. 定时能力：`schedule.*` 与交付 tick

上游 `crates/schedule`（rule / registry 两层）落成 `modules/agent/schedule/`：`schedule_rule.*` 是规则引擎，`schedule_store.*` 是磁盘注册表，`schedule_tools.*` 是七个工具。三者的分工照抄上游：**没有任何一个函数读时钟**，需要“现在”的地方都由调用方把 `now_ms` 传进来。

### 19.1 支持的是 RFC 5545 的一个子集，而且拒绝时说明理由

支持 `FREQ`（SECONDLY 到 YEARLY）、`INTERVAL`、`BYDAY`（仅 `MO..SU`）、`BYHOUR`、`BYMINUTE`、`COUNT`、`UNTIL`。明确不支持的写法直接报错而不是近似执行：

- `BYMONTH`、`BYSETPOS` 等未实现的部分 → `not part of this subset`；
- `BYDAY=1MO` / `-1FR` 这类序数 → 拒绝，因为"接受文本但不实现含义"会在错误的日期触发；
- `COUNT` 与 `UNTIL` 同时出现 → 拒绝，因为偏好其中一个是把一个文本变成两张日程表；
- 同一个 part 出现两次 → 拒绝，理由同上；
- `BYHOUR=25`、`FREQ` 缺失、`BYMINUTE=60` → 拒绝。

`RRULE:` 前缀被容忍（运营者常从日历文件整行粘贴）。

### 19.2 走法有上限，锚点不是第一次交付

日粒度的频率按日历推进（DAILY 加天、WEEKLY 对齐周一后加 7×INTERVAL、MONTHLY 加月并把 31 号夹到短月、YEARLY 加年），秒/分/时按算术推进。每个走法都有周期上限（秒级 50 万，日 3700，周 1000，月 1200，年 500），所以"这个规则其实产生不了任何实例"会返回空而不是挂住。

`DTSTART` 是起始线，**它自己不作为一次交付**：`due_at(START)` 恒为空，第一次交付是它之后的第一个实例。`next_after_ms()` 从最后一次交付开始找，所以同一分钟内问两次 `due` 只会得到一次。

`COUNT` 计的是"已产出的实例数"（按匹配后的顺序），`UNTIL` 是闭区间上界。

### 19.3 注册表就是一张 JSON

`user://agent_schedules.json`，`{"schema":1,"tasks":[...]}`，字段 camelCase 与上游一致。几个刻意的选择：

- 文件不存在 = 空注册表（首次使用的正常状态）；**文件存在但内容为空 = 错误**，因为那是一次被截断的写入，读成"没有任务"会让下一次保存静默擦掉全部日程；
- 保存先写同目录 `.tmp` 再改名覆盖，读侧看不到半份列表；
- 规则文本原样保存，不存解析结果：以后支持更多 part 时不需要迁移；
- 缺少 `sandbox` 字段的老文件读成 `workspace-write` —— 无人值守的任务不该因为全局默认被改宽而放宽。

### 19.4 交付是宿主的活，不是库的活

库只回答"现在欠什么"。`AgentHost::schedule_tick(now_ms)` 做剩下的事，一个 tick 只交付最老的一条：

1. 有回合在跑（`is_busy`）或处于只读档 → 什么都不做，下个 tick 再来；
2. 按 `at_ms` 升序取最老的一条（睡过多次实例时先补最老的，而不是只交付最新的、静默丢掉其余）；
3. 交付到 `target` 指定的对话，未指定则当前对话；
4. `ask()` 成功才 `mark_run()` 记下这次实例 —— 没开出回合的交付仍然是欠着的，下个 tick 重试；
5. 发一条 `schedule_delivered` 宿主事件，UI 与外部桥都能看见。

帧回调里 10 秒节流调用一次（读文件 + 可能开回合，不能每帧做）。`schedule.run_now` 是手动实例：它压过暂停和规则，`mark_run` 时清掉，交付记录里 `manual: true`，这样"这轮没人打字"在记录里有解释。

### 19.5 验证

`g408_schedule.py` 一次运行、两半，63 项检查 0 失败，另外 runner 断言提示词确实到达了 provider（1 次请求）：

- 注册表半边：空注册表起步；六类非法规则被拒；`DAILY;BYHOUR=9` 的下一次是 09:00、锚点不交付、早 1 毫秒也不交付；`mark_run` 后计数 +1 且推进到次日；`WEEKLY;BYDAY=MO,WE,FR` 依次走 MO→WE→FR→下周一；`HOURLY;INTERVAL=2` 是锚点 +2h；`MONTHLY` 把 1 月 31 日夹到 2 月 28 日并在 3 月回到 31 日；`UNTIL` 两次后归零；`COUNT=2` 两次后归零且此后永不欠；暂停/恢复保留规则与历史；删除后再删报错。
- 交付半边：新建任务后 tick 不早交付；`run_now` 后立刻欠一次；`schedule_tick(now)` 交付 1 次、报出提示词与所在对话、`manual: true`；回合结束后 `runs=1`、`runRequestedMs` 已清、同一实例不再欠；再 tick 交付 0；转写里能读到提示词；删除后列表里没有它。

所有即时值都是手算的 UTC 常量（2026-12-14 是周一），断言的是日历而不是跑测试那天的钟。


## 20. 安装能力：`market.*`（只做安装侧）

上游 `crates/market` 是「索引 → 下载 → 校验 → 解包 → 记录」加「打包 → 发布」。这里只移植**安装侧**，理由是取舍而不是工程量：一个能把插件下载下来、核对哈希、放到引擎会去找的位置的 agent 有用；一个能打包并发布档案的 agent 是发布流水线，那不是一次回合该干的事。上游那 210 KB 里大半是手写 crc32/gzip/inflate/tar——那是为了让 Rust 二进制零依赖，而引擎自带 `ZIPReader`，在 C++ 里再写一遍 inflate 是重新做一个已有能力，还多一整类解包漏洞。

### 20.1 索引必须有哈希

```json
{"schema":1,"name":"...","packages":[
  {"id":"gd_extras","version":"1.2.0","url":"https://…/x.zip","sha256":"…","description":"…","kind":"addon"}
]}
```

`id` / `version` / `url` / `sha256` 缺一个就整份索引报错，`url` 必须是 http(s)，`sha256` 必须是 64 位十六进制。**一个装完不知道装了什么的东西，就是带额外步骤的 shell 脚本**，所以哈希不是可选项。`packages` 里同一个 `id` 可以有多行版本，比较是数字逐段比（`1.10.0` 胜 `1.9.0`），`market.search` 每个 id 只回一行最新版。

### 20.2 先校验再解释

`agent_http_get()`（`net/net_fetch.cpp` 里从 `net.fetch` 的 GET 抽出来的字节版）把响应体原样交回来，`market_sha256_hex()` 对它算摘要，**在任何一个字节被当作压缩包之前**比较。不匹配就是 `sha256_mismatch`，磁盘上不留任何东西。

### 20.3 解包是被攻击面，所以规则写死

- 条目名先规范化再判定：拒绝绝对路径、拒绝含 `:`（盘符或 NTFS 数据流）、拒绝任何 `..` 段、拒绝空名，长度上限 240；
- 文件数上限 2000，单文件 8 MB，解包总量 64 MB —— 上限针对**会落到磁盘上的字节**，不是压缩包自称的数字；
- 边写边累计，一旦越界就把这次已经写下的文件删掉（`_rollback`），所以被拒绝的档案不会留下半个包；
- `strip_root` 只在**所有条目共享同一个顶层目录**时剥掉它，这正是「从源码目录打的包」的形状；两个互不相同的顶层目录则两个都保留，不去猜哪一个才是包。

### 20.4 只能长在两个地方

默认目标是 `res://addons/<id>`（id 里非 `[A-Za-z0-9._-]` 的字符折成 `-`），显式目标必须落在 `res://addons/` 或 `user://agent/market/` 下，且不能有路径跳跃。**一个能往任意位置写的安装器是远程写原语，不是包管理器。**

安装记录写在 `user://agent_market.json`（同样先写 `.tmp` 再改名）：id、版本、哈希、来源、目标目录、**它写过的每一个文件的逻辑路径**。`market.uninstall` 只删记录里的这些文件（记录被手改过、路径跳出目标目录时拒绝并报错），然后由深到浅清空它留下的空目录——探针目录不会被碰。

### 20.5 验证

`g409_market.py` 起一个本地 HTTP 服务，现做五个档案（新版、旧版、哈希不符、含 `../escape.txt`、两个顶层目录），51 项检查 0 失败：

- 搜索：一行一个 id（尽管 `gd_extras` 有两个版本）、`query` 过滤、`limit`、缺失索引、缺 `sha256` 的索引都按预期；
- 拒绝：未知包、目标写在 `res://addons/` 之外（且确实没写盘）、哈希不符（且没留下目录）、`../escape.txt`（且 `res://escape.txt` 不存在）；
- 安装：默认取最新版、默认目标 `res://addons/gd_extras`、共享顶层目录被剥掉（`plugin.cfg` 就在 addons 下一层）、内容逐字节落盘、记录里的版本/目标/文件数/时间齐全；
- 重装旧版是**替换**而不是多一行；
- 卸载：删掉记录里的 3 个文件、目录消失、相邻探针的 addon 未被动、列表归零、再卸一次报 `market_not_found`。

同轮回归：`g405_net_fetch` 31 项 0 失败（`net.fetch` 的 GET 抽出字节版之后，文本路径行为不变）。
