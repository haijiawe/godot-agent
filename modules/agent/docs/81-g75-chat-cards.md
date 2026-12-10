# G75：Workbench 卡片化

> 解决的问题：G6 的聊天是 `RichTextLabel` 文本流。工具调用、批准、错误和任务计划都混在
> 一段文本里，用户看不出“哪些调用成功了、哪次批准被拒绝、当前计划走到哪”。G75 把同一份
> 历史投影成原生卡片，同时保留 `ChatLog` 作为原始逐字视图，G6 的兼容断言不受影响。

## 1. 后端投影

新增 `engine/modules/agent/llm/chat_presentation.{h,cpp}`，纯函数、无副作用：

```text
ChatPresentation::build(history, state, task, approvals, tool_aliases)
```

- **不修改** `messages`，不调用工具，不依赖 UI；
- 工具结果按 `tool_call_id` 合并回 assistant 的 `tool_calls`，一个调用只显示一张卡；
- provider 的下划线函数名通过 `LlmAgent::_resolve_tool_name()` 映射回点号工具名；
- 最多 160 张卡，超出从最旧开始丢弃；计划卡在末尾，不会被裁掉。

卡片字段：

| 字段 | 类型 | 说明 |
|---|---|---|
| `kind` | string | `message / tool / approval / error / plan / note` |
| `role` | string | `user / assistant / system / approval / plan` |
| `title` | string | 卡片标题（工具名、`你`、`Agent`、任务标题） |
| `content` | string | 内容/结果摘要 |
| `status` | string | `info / pending / ok / failed / rejected / approved / done / planning / verifying` 等 |
| `tool` | string | 规范工具名（tool 卡） |
| `args` | Dictionary | 调用参数（tool / approval 卡） |
| `call_id` | string | provider `tool_call_id`，用于合并与定位 |
| `collapsed` | bool | 默认是否折叠；工具/提示卡为 true |

附加字段：tool 卡的 `function`，approval 卡的 `at_ms`，plan 卡的 `task_id / steps / acceptance / plan_state`。

## 2. 工具状态

| 来源 | 状态 |
|---|---|
| 有 tool 结果，`ok=true` | `ok` |
| 有 tool 结果，`code=rejected_by_user` | `rejected` |
| 有 tool 结果，`code=cancelled` 或 `ok=false` | `failed` |
| 无 tool 结果，且正在等批准 | `pending` |
| 无 tool 结果，其他 | `pending` |

工具卡内容优先用结果里的 `message`，没有 message 才回退到截断后的 JSON；参数放
`args`，由 UI 单独显示，避免把大 patch 塞进正文。

## 3. 批准历史

G72 只有 `pending_approval`，没有历史。G75 在 `LlmAgent` 增加 `approvals`：

- `llm_approve(true/false)` 时写一条 `{tool, args, call_id, approved, reason, at_ms}`；
- `llm_state.approvals` 暴露当前会话的批准历史；
- 拒绝仍写 `rejected_by_user` 工具消息，工具卡显示 `rejected`，批准卡显示 `rejected`；
- G108 起 `approvals` 进入 ChatStore，按会话持久化；`reset` / 清空会话同步清空，切换/重启恢复。G75 当时只在内存中。

## 4. 前端

Chat 页新增：

| 控件 | 行为 |
|---|---|
| `ChatCardsScroll` | 卡片滚动区，默认占满聊天区 |
| `ChatCards` | `VBoxContainer`，每张卡一个 `PanelContainer`，带 `kind/status/tool` meta |
| `ChatRawToggle` | “原文/卡片”切换；`ChatLog` 默认隐藏但持续更新 |
| `ChatLog` | 保留的 `RichTextLabel` 原始逐字记录，G6 的 `chat_live_text` 仍读它 |

卡片用 `StyleBoxFlat` 着色：成功/已批准偏绿，失败/拒绝偏红，计划偏蓝，工具偏深灰；
标题、状态徽标、正文三行结构；长工具输出截断。`refresh()` 的签名加入
`JSON::stringify(llm_cards())`，卡片变化才重建，避免流式每个 delta 都重建控件。

## 5. 验收

`tests/g75_cards.py` 启真引擎 + mock SSE，覆盖两个阶段：

| 阶段 | 断言 |
|---|---|
| A 拒绝写 | 等批准；pending 工具卡带 call_id；拒绝后 `approvals` 一条且 `approved=false`；tool 卡 `rejected`；approval 卡 `rejected` 且带 patch 参数；UI 出现 approval 卡；原文含最终文本 |
| 切换原文 | 按 `ChatRawToggle` 显示/隐藏 `ChatLog`；卡片仍在 |
| B 计划 | 新会话跑 `task.plan → workspace.read → task.verify`；message/tool/note/plan 卡齐全；工具名 `workspace.read`；plan 卡 `done` 且带 task_id；UI 出现 plan 卡；卡片数不少于 API 数；原文含 `G75_CARDS_OK` |

最近结果：`G75_RESULT=PASS`，`G75_FAILURES=0`。G5 / G6 / G72 / G73 / G74 回归 PASS。

## 6. 边界

- `ChatLog` 不能移除：G6 仍断言它是 `RichTextLabel` 并读取 `get_parsed_text()`；G75 只是默认隐藏。
- 批准历史持久化由 G108 补齐；G75 当时的边界是切会话/重启后丢失。
- 没有卡片级“展开/折叠”按钮；`collapsed` 目前只影响后端内容的截断策略。
- 没有点击 tool 卡跳转到文件/场景；G76 外部前端可复用同一 `llm_cards()` 契约。
- 卡片重建是整块 VBox 重排，长会话下成本高于增量更新；先以 160 张上限控制。
