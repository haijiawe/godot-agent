# G127 停止卡重试上一条用户请求

> 状态：**完成（本机真机验收）**。G126 让预算/步数停止在 Workbench 里可见，但用户只能自己重新输入；本里程碑给错误卡加“重试”动作，并把失败轮从历史里截掉后重发最后一条 user 消息，避免重复 user/tool 消息污染上下文。

## 1. 问题

G126 的停止卡只有文字，没有恢复动作。直接让用户再发一次同样的 prompt 会得到两份 user 消息，并把上一轮失败的 assistant/tool_calls/tool 结果留在历史里，模型可能继续沿着失败轮往下走，而不是重新开始。

需要的是“消息级重试”而不是“再问一次”：从最后一条 user 消息重新开始，丢弃它之后已经失败的轮次，同时保留该 user 之前的有效上下文。

## 2. 实现

### 2.1 `LlmAgent::retry()`

`engine/modules/agent/llm/llm_agent.cpp` 新增：

1. busy 时返回 `code=busy`，不打断当前请求；
2. 从 `messages` 末尾向前找最后一条 `role=user` 且 `content` 为非空字符串的消息；
3. 找不到返回 `code=not_found`；
4. 备份完整 `messages`，截断到最后一条 user 之前（保留 system 与更早的 user/assistant 上下文）；
5. 调 `ask(prompt, session_id)` 重新追加同一条 user 并启动请求；
6. 如果 `ask` 失败，恢复备份并写回 ChatStore，避免“重试失败但历史被截掉”。

成功时 `ask` 会清零 `step_count/tool_call_count/retry_count/turn_trace/images_*`，并重置 `PlanRunner`，所以重试从第 0 步开始。

### 2.2 Host 与卡片

- `AgentHost::llm_retry()` 作用于 active `LlmAgent`，绑定给 GDScript/Workbench；
- `ChatPresentation::build()` 在“错误/任务已停止”卡上写 `retryable=true`，条件是：历史里存在非空 user 消息，且当前 `configured=true`；
- `AgentDock::_render_cards()` 对 `kind=error && retryable` 的卡片渲染 `CardRetry` 按钮，点击调 `_retry_chat()` → `llm_retry()`；
- 重试启动后 `ChatPresentation` 不再生成旧错误卡，聊天区只保留截断后的历史与新请求。

## 3. 验收

构建：

```text
EXIT=0  SECONDS=124.65
Linking Program bin\godot.windows.editor.x86_64.exe ...
Linking Program bin\godot.windows.editor.x86_64.console.exe ...
scons: done building targets.
INFO: Time elapsed: 00:01:39.18
```

`tests/g127_retry.py` 用 G126 的确定性 SSE 服务器跑真实引擎：

1. 先复现 `repair_budget_exhausted`；
2. 断言错误卡 `retryable=true`、Workbench 出现 `CardRetry`；
3. 按下按钮后断言 `phase=streaming`、`step_count=0`、`tool_call_count=0`；
4. 断言旧错误卡消失；
5. `llm_cancel()` 后断言 `phase=idle`。

结果：

```text
G127_PASS=error_card_retryable
G127_PASS=retry_button_present
G127_PASS=retry_streaming
G127_PASS=retry_step_reset
G127_PASS=retry_tools_reset
G127_PASS=retry_error_card_gone
G127_PASS=retry_cancelled
G127_PASS=retry_idle
G127_FAILURES=0
G127_RESULT=PASS
```

mock 日志显示重试后 `tool_count=0`，即服务端收到的是截断后的历史，不是重复的 user 消息。

回归：

| 检查 | 结果 |
|---|---|
| G126 计划修复/预算停止 | PASS |
| G74 计划 happy path | PASS |
| G75 Workbench 卡片 | PASS |
| G6 Workbench | PASS |
| `tools/check.py` | 117 tools / 12 capabilities / 135 Python files，OK |

日志：`docs/evidence/g127/`。

## 4. 边界

- 只重试最后一条 user 消息；不支持选任意历史消息分叉，也不支持编辑后重发。
- 重试是用户动作，没有自动重试/退避/次数上限；网络错误仍要先回到 `done/failed` 才能点。
- 截断只改对话历史，不撤销上一轮已经产生的工具副作用（写过的文件、改过的场景仍在）；重试不是事务回滚。
- 失败轮里的 task/plan 记录仍在 TaskStore；重新 `task_plan` 会创建新任务，旧任务不会自动删除。
- 卡片上的 `retryable` 依赖 `configured=true` 与历史里有 user 消息；未配置模型或空会话不显示重试按钮。
- 不是消息级“分支树”：重试会覆盖当前会话的尾部历史，不保留被丢弃轮次的副本。
