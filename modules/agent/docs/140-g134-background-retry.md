# G134 外部 UI 后台会话重试

## 目标

G132 给 `ui_command action=retry` 补了工具级重试，但只能作用当前 active `LlmAgent`。外部前端如果同时维护多个会话，无法替后台会话重试失败工具。G134 让 `retry` 接受可选 `chat_id`，在目标会话上重试，且不切换 Workbench 的 active 会话。

## 实现

- `AgentHost::llm_retry_chat(chat_id)`：消息级重试；`chat_id` 必须是真实会话。
- `AgentHost::llm_retry_tool_chat(chat_id, call_id)`：工具级重试；内部 `_llm_for_chat(chat_id, true)` 按需加载目标会话的 messages/approvals，不修改 `llm` 指针，也不改 `active_chat_id`。
- `AgentHost::_chat_exists()` 扫描 `ChatStore::list_chats()`，未知会话返回 `precondition_failed` / `unknown chat`，避免为拼写错误创建空 agent。
- 两个方法返回原重试结果，并补 `chat_id` 字段，外部可核对实际执行会话。
- `agent/ui_command` 的 `retry` 分支新增可选 `chat_id`：带 `chat_id` 时走后台重试；不带时保持 G132 的 active 行为。`chat_id` 类型不是 string 时返回 `invalid_params`。

## 验收

扩展 `tests/g132_tool_retry.py`：在 G132 原有原生按钮和 active `ui_command` 两条路径之后，新增后台会话路径。

1. 新建 `G132 background`，发 `g132-tool-retry-bg run`，mock 首次读缺失文件 `res://g132-bg.txt`，失败停止。
2. 记录 `bg_chat_id`，创建 `res://g132-bg.txt`。
3. 切到新会话 `G132 active`，记录 `active_id`。
4. 调 `ui_command {"action":"retry","chat_id":bg_chat_id,"call_id":"call_retry_bg"}`。
5. 断言：命令返回 `ok` 且 `chat_id` 命中；active 会话仍是 `active_id`；后台会话最终 `done`、`tool_call_count=2`、文本 `G132_RETRY_OK`；active 会话历史里没有该 tool 结果；未知 `chat_id` 返回 `precondition_failed`。

结果：G132 35 个 markers 全 PASS，`G132_RESULT=PASS`；构建 `EXIT=0`。

## 边界

- 只重试目标会话中已存在的失败工具结果；参数完全复用，不能编辑。
- 写工具重跑仍走该会话的审批偏好与确认门。
- 后台重试会按需加载一个 `LlmAgent`，执行完成后保留在 `llm_agents`，与后台会话并行轮询一致。
- 没有新增“查询任意会话历史”的外部方法；调用方拿 `chat_id` 和 `llm_state_chat` 观察结果。
- `chat_id` 为空时语义不变，仍是 active 会话。

## 文件

- `engine/modules/agent/agent_host.h/.cpp`：`llm_retry_chat`、`llm_retry_tool_chat`、`_chat_exists`、`ui_command retry chat_id`。
- `tests/g132_tool_retry.py`、`tests/g126_plan_repair.py`、`tests/fixtures/g126-project/addons/g126_probe/plugin.gd`。
- 证据：`docs/evidence/g134/`。
