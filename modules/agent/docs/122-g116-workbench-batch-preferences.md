# G116 Workbench：批量审批、偏好管理、计划步精确行

> 状态：**完成**。G6 headless 65/0、headful 67/0（含两条真实像素滚动断言）；G73 阶段一 77/0、阶段二 17/0；构建 EXIT=0。

## 1. 解决的问题

G112 只能逐个会话审批，偏好只以一行文本展示；G111 的计划卡只能跳到 Tasks 页，不能定位到当前步骤。本轮把三处补成可操作、可回读的 UI：

| 区域 | 之前 | 现在 |
|---|---|---|
| 批量审批 | 只有 active chat 的允许/拒绝 | `ApprovalBatchRow`：待批准会话数 + “全部允许/全部拒绝” |
| 偏好管理 | 一行“本会话偏好 N 条” | `PreferencePanel` + `PreferenceList`（工具名·allow/deny）、移除选中、清空 |
| 计划定位 | 跳到 Tasks 页顶部 | `task_step_lines[step_id] = line`；卡片定位按钮写 `focused_step` 并滚动到对应行 |

计划卡的焦点步骤由 `ChatPresentation` 计算：优先第一个 `state=="running"` 的 step，否则第一个非 `done` 的 step；写入 `card.call_id` 与 `card.focus_step`。

## 2. 宿主 API

`AgentHost` 新增并绑定到 GDScript：

```text
llm_approve_chat(chat_id, approve, reason, remember, preference)
llm_approve_all(approve, reason, remember, preference) -> {ok,count,approved,rejected,results[]}
llm_pending_approvals() -> [{chat_id,title,tool,args,call_id,expires_in_ms}]
llm_state_chat(chat_id)
llm_forget_preference(tool, chat_id="")
llm_clear_preferences(chat_id="")
llm_cancel_chat(chat_id)
chat_tool_preferences(chat_id="")
chat_store_tool_preferences(chat_id, preferences)
```

`llm_approve_all` 逐 chat 调对应 `LlmAgent::approve()`，返回每个会话的 `code/message`；`approved`/`rejected` 分别统计成功批准/拒绝数，`count` 是处理的会话总数；不要求切 active。偏好写入会递增 `chat_preferences_revision`，Workbench 的 30 帧刷新条件能看到它，不再依赖 LLM 轮次变化。

## 3. Workbench 实现

- 控件名（探针按名查找）：`ApprovalBatchRow`、`ApprovalBatchText`、`ApprovalAllowAll`、`ApprovalRejectAll`、`PreferencePanel`、`PreferenceList`、`PreferenceRemove`、`PreferenceClear`。
- `_render_preferences()` 用 JSON 签名防抖；列表按工具名排序，item metadata 存工具名；无偏好时隐藏面板并禁用按钮。
- 移除/清空后立即 `_render_preferences(host->chat_tool_preferences(""))`，不等下一轮 LLM 刷新。
- `_locate_card("plan", step_id)`：切 Tasks 页，设置 `focused_step`，`call_deferred("_apply_scroll")` 在布局完成后 `scroll_to_line`。之前同步调用时 scroll bar 仍为 0，这是本轮修掉的真实 UI bug。

## 4. 验收

| 测试 | 结果 | 关键断言 |
|---|---|---|
| `tests/g6_workbench.py`（headless） | 65/0 | 偏好面板控件/列表/移除；计划创建、计划卡定位、Tasks 页与 `focused_step`；Activity 定位 |
| `tests/g6_workbench.py --headful` | 67/0 | 追加 `plan_locate_scroll_pixels`、`activity_locate_scroll_pixels` 均 > 0 |
| `tests/g73_chat.py` 阶段一 | 77/0 | 两个会话同时待批准；`llm_approve_all(true)` 一次清空；另两个会话 `llm_approve_all(false)` 返回 `approved=0,rejected=count` 且都继续到 `done` |
| `tests/g73_chat.py` 阶段二 | 17/0 | 跨进程恢复与既有审批/会话行为不回退 |

headless 只证明行号与状态；headful 才证明真实视口滚动。`docs/evidence/g116/` 保存构建、检查与两次 G6 日志。
