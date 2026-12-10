# G132 失败工具调用重试

> 状态：**完成（本机真机验收）**。G127 只能重发上一条 user，失败的单个工具没有恢复动作。本里程碑让 Workbench 工具卡和外部 `ui_command` 都能按 `call_id` 重跑同一次失败调用：旧 tool 消息被替换，参数不变，写工具仍走批准/偏好，模型从新结果继续。
>
> **G142 后续**：参数不再只能原样复用。工具详情里有“编辑参数并重试”，`ui_command` 也接受 `args`；编辑时会同步改写 assistant `tool_calls` 的历史参数。见 [148-g142-tool-retry-args.md](148-g142-tool-retry-args.md)。

## 1. 问题

G127 的消息级重试解决的是“整轮失败后重新开始”，但常见故障是单个工具暂时失败：

- 文件还没创建、被占用或路径写错；
- 编辑器刚启动，目标节点/资源还没就绪；
- 工具返回 `not_found`、`busy`、`precondition_failed` 等可恢复错误。

此前用户只能重新发一条 prompt，模型可能重跑前面所有工具，旧失败结果还留在历史里；外部 UI 也没有 `retry` 命令。需要的是“同参数重跑这一次调用”，而不是“再问一遍”。

## 2. 实现

### 2.1 `LlmAgent::retry_tool(call_id)`

`engine/modules/agent/llm/llm_agent.cpp`：

1. busy 时返回 `busy`，空 `call_id` 返回 `invalid_params`；
2. 从 `messages` 末尾向前找 assistant 的 `tool_calls`，按 `id` 命中；
3. 找它后面的 `role=tool` 结果；结果必须是 `ok=false`，且 `code` 不是 `rejected_by_user`、`cancelled`、`confirmation_required`；
4. 删除旧 tool 消息并持久化 ChatStore；
5. 把 OpenAI 形状的 `{id, type, function:{name, arguments}}` 转回内部 `{id, name, arguments}`，`arguments` 解析为字典；
6. 只把这一个调用放进 `pending_tool_calls`，复用 `_run_pending_tool_calls()`：确认门、按工具 allow/deny 偏好、结果追加、`_finish_tool_round()` 自动继续请求都不变；
7. 返回 `call_id`、`phase`、`status`。

工具结果只保留一份，模型看到的是新结果；`step_count` 仍按一次工具轮递增，不伪造“没有发生”。

### 2.2 Host、Workbench、外部 UI

- `AgentHost::llm_retry_tool(call_id)` 绑定给 GDScript；
- `ChatPresentation` 给失败工具卡写 `retryable=true`（排除用户拒绝/取消/待确认）；
- `AgentDock` 在工具卡头渲染 `CardToolRetry`（“重试工具”），点击调 `_retry_tool(call_id)`；
- `agent/ui_command` 新增 `action=retry`：带 `call_id` 走工具重试，不带则保持消息级 `llm_retry()`。

## 3. 验收

`tests/g132_tool_retry.py` 起真实编辑器（headless）和确定性 SSE mock：

1. 模型调用 `workspace.read` 读不存在的 `res://g132-button.txt`，失败后结束；
2. 断言工具卡 `status=failed`、`retryable=true`，Workbench 出现 `CardToolRetry`；
3. 探针创建该文件，按下按钮；
4. 断言 `tool_call_count=2`、最终文本 `G132_RETRY_OK`、工具卡变 `ok`、历史里该 `call_id` 只有一条 tool 消息；
5. `llm_reset()` 后用 `ui_command {"action":"retry","call_id":"call_retry_ui"}` 重跑第二条会话；
6. 断言外部命令返回 `ok`、工具调用数 2、最终文本正确、卡片变 `ok`；
7. 不存在的 `call_id` 返回 `not_found`。

结果：

```text
G132_PASS=configured
G132_PASS=button_asked
G132_PASS=button_failed_done
G132_PASS=button_card_failed
G132_PASS=button_card_retryable
G132_PASS=button_present
G132_PASS=button_retry_done
G132_PASS=button_tool_count
G132_PASS=button_retry_text
G132_PASS=button_card_ok
G132_PASS=button_single_result
G132_PASS=ui_asked
G132_PASS=ui_failed_done
G132_PASS=ui_card_retryable
G132_PASS=ui_command_ok
G132_PASS=ui_retry_done
G132_PASS=ui_tool_count
G132_PASS=ui_retry_text
G132_PASS=ui_card_ok
G132_PASS=missing_not_found
G132_PASS=missing_code
G132_FAILURES=0
G132_RESULT=PASS
```

回归：G126 计划修复/预算停止、G127 消息级重试、G128 视觉开关、G129 上下文面板、G130 截图预览、G131 每步图片预算、G75 卡片、G6 Workbench 全部 PASS；`tools/check.py` 为 117 tools / 12 capabilities / 140 Python files。

日志：`docs/evidence/g132/`。

## 4. 边界

- 只重试 `ok=false` 的工具结果；成功结果、用户拒绝、用户取消、等待确认都不提供重试入口。
- 参数在 G132 里完全复用；G142 已补“编辑参数后重试”，仍不换工具名/`call_id`。
- 写工具重跑仍走原确认门/按工具偏好；不会因为“上次批准过”而自动放行。
- 外部 `retry` 在 G132 只作用于 active `LlmAgent`；G134 已补 `chat_id` 后台会话，G142 已补 `args`。
- 重试是一次新的工具轮，`step_count` 会递增；如果已经达到 `max_steps`，工具跑完后仍会立即停止。
- 网络/配置错误的恢复仍由错误卡的“重试上一条 user”处理，不在本里程碑新增“打开设置”动作。
- 未做“重试整个失败计划步骤”的批量恢复；一次只处理一个 `call_id`。
