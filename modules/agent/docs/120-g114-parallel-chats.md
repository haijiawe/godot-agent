# G114：多会话并行

## 目标

G73 的会话切换有一个硬限制：当前 LLM 正在跑时不能新建/切换。G114 把“一个进程一个 LlmAgent”改成“每个 chat 一个 LlmAgent”，让一个会话在后台继续跑时，用户可以切到另一个会话提问；Workbench 会显示哪些会话在运行。

这里的“并行”是**同一主线程内交错轮询**：多个请求同时飞行、逐帧推流，不是多线程 LLM，也不是多进程隔离。

## 契约

### 数据结构

`AgentHost`：

- `HashMap<String, LlmAgent *> llm_agents`：chat id → agent；
- `LlmAgent *llm`：当前 active 指针，兼容现有 API；
- `Dictionary llm_config_cache`：最后一次合并后的配置，新建 agent 时重放；
- `_llm_for_chat(id, create)`、`_ensure_active_llm()`、`_destroy_llm_agent(id)`、`_llm_revision_sum()`。

`LlmAgent`：

- `String chat_id`；
- `load_messages(messages, approvals, chat_id)`；
- `phase_name()`：`idle/streaming/waiting_approval/done/failed`；
- `ask()` 要求 `chat_id` 为空或等于当前 active，否则 `precondition_failed`；为空时绑定当前 active。

### 会话 API 行为

| API | G114 之后 |
| --- | --- |
| `llm_new_chat` | 不再受全局 busy 阻断；旧会话继续跑，新会话成为 active |
| `llm_select_chat` | 不再受全局 busy 阻断；切到目标 agent |
| `llm_delete_chat` | 只拒绝**目标会话自身** busy；仍保护“至少一个会话” |
| `llm_rename_chat` | 不变，不要求空闲 |
| `llm_chats` | 每个 chat 增加 `busy`、`phase`；不构造完整 state |
| `llm_state` | 仍只返回 active agent 的状态 |
| `llm_ask` / `llm_approve` / `llm_cancel` | 作用于 active agent |

UI：

- `ChatSelect`、`ChatReset` 在 busy 时不再禁用；
- 下拉项对 busy 会话追加 `· 运行中`；
- tooltip 改为“其他会话可在后台继续运行，当前会话忙碌时仍可切换”；
- `chat_delete` 仍按 active busy 禁用，避免删除正在跑的会话。

### 数据隔离

- 消息、审批、工具偏好都按 `chat_id` 读写：`chat_messages(id)`、`chat_approvals(id)`、`chat_tool_preferences(id)`、`chat_store_*` 的 id 重载；
- `_build_request_messages()` 使用 `llm_context_ambient(chat_id)`，标题取自己的 chat；
- `state()` 的 `chat_id/chat_title/tool_preferences` 取自己的 chat；
- `reset()` 先保存旧 `chat_id`，清空旧会话消息后再清空状态。

## 实现

- `engine/modules/agent/agent_host.h/.cpp`：agent map、config cache、初始化/反初始化、逐帧 poll 全部 agent、刷新 revision 求和、id 版 chat API、`llm_new_chat/select/delete` 去全局 busy。
- `engine/modules/agent/llm/llm_agent.h/.cpp`：`chat_id`、`load_messages` 第三参数、`ask()` active 校验、按 chat 读写 messages/approvals、`phase_name()`、`reset()` 清旧 chat。
- `engine/modules/agent/ui/agent_dock.cpp`：`chat_select`/`chat_reset` 放开、busy 标记、tooltip。
- `tests/fixtures/g73-project/addons/g73_probe/plugin.gd` + `tests/g73_chat.py`：slow mock 让 A 请求保持飞行，期间新建 B 并提问；断言两个 chat 同时 busy、切换后各自继续、历史互不串。
- `tests/g6_workbench.py`：`chat_parallel_tooltip`。

## 验证

G73 phase one：

```text
G73_RESULT=PASS
57 PASS / 0 FAIL

G73_PASS=parallel_a_new
G73_PASS=parallel_a_ask
G73_PASS=parallel_b_while_busy
G73_PASS=parallel_b_ask
G73_PASS=parallel_two_busy
G73_PASS=parallel_switch_a_busy
G73_PASS=parallel_switch_b_busy
G73_PASS=parallel_b_done
G73_PASS=parallel_a_done
G73_PASS=parallel_a_history
G73_PASS=parallel_b_history
G73_PASS=parallel_b_isolated
```

G73 phase two（重启恢复）：

```text
G73_RESULT=PASS
17 PASS / 0 FAIL
G73_PASS=restored_persist_history
G73_PASS=restored_persist_preferences
```

G6 57/0，`chat_parallel_tooltip` 通过。日志：`docs/evidence/g114/g73-phase-two.log`，phase one 同 `docs/evidence/g112/g73-phase-one.log`。

## 边界

- **不是多线程 LLM**：所有 agent 都在主线程 `_on_process_frame()` 里逐个 `poll()`，一个请求的 SSE 解析、工具执行仍会占用主线程；并发请求多了会分摊帧时间。
- **共享宿主 session**：各 chat 的 `LlmAgent` 仍用同一个 `AgentHost` 默认会话；`session.write_active` 是会话级锁。两个 chat 同时写时，后一个会收到 `busy` 工具结果，不会并行改场景。读工具和流式请求可以交错。
- **只有 active chat 能批准/取消**：后台 chat 若进入 `waiting_approval`，下拉会显示该状态，但 `llm_approve`/`llm_cancel` 作用于当前 active；用户必须先切到该会话。
- **`llm_state` 仍只给 active**：要看全部 chat 的 busy/phase，用 `llm_chats` / `ui_state.chats`。
- **新建/切换不再被 busy 阻断，但删除仍保护目标自身**：避免把正在执行的 agent 从 map 删掉。
- 会话数量没有硬上限；每个会话各持一份消息和审批数组，内存随会话数增长。当前没有按会话的配额/回收策略。
