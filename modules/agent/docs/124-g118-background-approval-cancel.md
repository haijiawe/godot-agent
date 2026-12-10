# G118 后台会话审批/取消与真实视口滚动

> 状态：**完成**。G73 阶段一 77/0、阶段二 17/0；G6 headful 67/0；G72 30/0。

## 1. 后台会话审批

G114 让多个 chat 可以同时飞行，但审批 API 只作用于 active chat。G118 把 `chat_id` 作为可选参数：

```text
llm_approve_chat(chat_id, approve, reason="", remember=false, preference="")
llm_cancel_chat(chat_id)
llm_state_chat(chat_id)
```

行为：

- `llm_approve_chat` 直接找目标 chat 的 `LlmAgent` 调 `approve()`，不切 active；批准后该 chat 继续走工具轮次。
- `llm_cancel_chat` 对后台 `streaming/waiting_approval` 调 `cancel()`，清 pending token，写 `status="cancelled"`，active 仍是调用方原来的 chat。
- `ui_command` 的 `approve/reject/cancel` 支持可选 `chat_id`；不传时保持旧行为（active）。
- Workbench 仍显示 active 的审批行，但 `ApprovalBatchRow` 会列出所有等待批准的会话，并可“全部允许/全部拒绝”。

## 2. 真实像素滚动

G111 只把 `focused_call` 写进 meta，不能证明视口真的移动。G116/G118 补了两条 headful 断言：

1. 创建一个 12 步的 `task.plan`，等卡片出现，点计划卡的“当前步”；
2. 在 Chat 里再做 24 次 `workspace.read` 填满 Activity，点工具卡的“活动”；
3. 断言 `RichTextLabel.get_meta("focused_step"/"focused_call")` 命中目标，且 `get_v_scroll_bar().value > 0`。

实现上 `_locate_card` 现在 `call_deferred("_apply_scroll", ...)`：切换 Tab 后先让容器完成布局，再滚动。之前同步 `scroll_to_line` 在隐藏 Tab 上执行，scroll bar 仍是 0——headful 测试把这个 bug 暴露出来并修掉。

## 3. 未做

- LLM 仍在主线程逐帧 `poll()`，不是每会话线程。并行是“多个 LlmAgent 状态机 + 主线程轮询”，不是多线程 HTTP；大响应会占用主线程时间片。这是当前边界，不在本轮伪装成多线程。G122 已把 HTTP/SSE 移入 `LlmStream` worker（见 [128-g122-llm-thread.md](128-g122-llm-thread.md)），本段保留为 G118 当时状态。
- Workbench 没有“后台会话列表内直接点批准”的独立面板；可通过会话下拉切换，或批量按钮。宿主 API 已支持任意 chat_id，UI 的逐会话列表留到后续。

## 4. 验收

| 测试 | 结果 | 关键断言 |
|---|---|---|
| `tests/g73_chat.py` 阶段一 | 77/0 | 两个 chat 同时 waiting；`llm_approve_all` 清空；批量拒绝走 `rejected`；`llm_approve_chat` 在 active 不变时批准后台；`llm_cancel_chat` 停后台且 active 不变 |
| `tests/g73_chat.py` 阶段二 | 17/0 | 跨进程恢复、偏好、删除/重命名不回退 |
| `tests/g6_workbench.py --headful` | 67/0 | `plan_locate_scroll_pixels`、`activity_locate_scroll_pixels` > 0 |
| `tests/g72_approval.py` | 30/0 | 单会话批准/拒绝/持久化不回退 |

`docs/evidence/g118/` 保存 G73 两阶段与 G72 日志。
