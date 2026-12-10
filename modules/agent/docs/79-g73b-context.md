# G73b：上下文构建与 token 预算

> 解决的问题：G5 的“24 条硬裁剪”只保消息条数，不知道 token，也会在任意位置截断
> 工具调用；用户看不到本轮到底发了什么。G73b 把请求上下文变成可解释的投影：
> 按回合裁剪、给预算、给理由、在 Workbench 里可见，但**不改写历史本身**。

## 1. 数据流

```text
LlmAgent.messages（完整历史，ChatStore 持久化）
        │
        ├─ ContextBuilder::build(history, ambient, system, budget)
        │       ├─ system：固定提示 + 工程/任务快照
        │       ├─ 按 user 回合分组
        │       └─ 从最旧回合丢弃 / 最新回合截断
        ▼
每次 HTTP 请求的 messages（构建副本）
        │
        └─ context_info → llm_state.context / llm_context()
```

历史本身仍是完整消息；`_build_request_messages()` 每次请求重新构建，构建失败/裁剪不会
反向修改 `messages`，因此下一轮仍有机会恢复。

## 2. 预算与估算

| 项 | 值 |
|---|---|
| 默认 | `context_tokens = 12000` |
| 配置范围 | 256..128000（`llm_configure` 夹紧） |
| 估算 | ASCII 约 4 字符/token；非 ASCII 每个码点 1 token；每条消息再 +4 开销 |
| 消息上限 | 80 条（system 另计） |
| 快照上限 | ambient JSON 6000 字符，超出截断 |
| 口径 | **估算值**，不是 provider 账单；回复和 UI 都写“估算” |

估算刻意保守：中文按 1 字 1 token，宁可早裁也不把请求顶爆。它不是精确 tokenizer，
不能用于计费或严格上下文窗口证明。

## 3. 回合裁剪

| 情况 | 行为 | `info.reasons` |
|---|---|---|
| 历史超预算 | 从最旧 user 回合开始整组丢弃 | `context_budget` |
| 最新回合本身超预算 | 按剩余预算截断该回合内容，强制保留 | `newest_turn_truncated`、`truncated_turn` |
| system + ambient 超预算 | 缩短 system 文本，仍保留请求 | `system_truncated` |
| 未超 | 不裁剪 | 空 |

一个 user 回合包含其后的 assistant `tool_calls` 与全部 tool 结果；裁剪单位是整组，
不会留下“只有 tool 结果、没有 assistant 调用”的非法序列。最新回合即使超预算也保留，
避免请求里没有 user 请求。

## 4. API 与前端

| API | 返回 |
|---|---|
| `AgentHost.llm_context()` | `ok / budget_tokens / used_tokens / estimated_tokens / history_messages / used_messages / dropped_messages / dropped_tokens / reasons / ambient / system_preview / message_roles / truncated / system_truncated / over_budget` |
| `AgentHost.llm_context_ambient()` | 工程根、模式、tier、可见工具数、会话标题、任务摘要、当前场景路径/根节点名 |
| `llm_state.context` | 同 `llm_context` 的当前快照 |

Workbench Chat 页头的 `ContextToggle` 打开 `ContextPanel`：`ContextStatus` 显示预算/已用/
消息数/丢弃数，`ContextLog` 显示工程快照、裁剪理由与消息角色；内容被截断时用红色提示。
设置页的 `LLMContextBudget`（1024..128000，步进 1024）写 `agent/llm/context_tokens`。

## 5. 验收

G74 的上下文阶段用 512 token 预算做两组断言：

| 断言 | 说明 |
|---|---|
| `context_tight_config` / `context_tight_budget` | 配置与回读都是 512 |
| `context_dropped_old` | 旧回合被整组丢弃，`dropped_messages > 0` |
| `context_keeps_user` | `message_roles` 最后一项仍是 `user` |
| `context_long_truncated` | 超长最新回合被截断，`truncated=true` |
| `context_long_keeps_user` | 截断后请求仍带 user |

最近结果：`tests/g74_plan.py` PASS；G5 / G6 / G72 / G73 回归 PASS。

## 6. 已修的真实缺陷

第一次接入 G74 时，第三次请求只发出 `system, system`，用户请求和工具结果全部消失，
mock 于是再次返回 `task.plan`。根因不在 PlanRunner，而在 `ContextBuilder`：

- `units.push_back(current)` 后调用 `current.clear()`；
- `Array::clear()` 不触发写时复制，已存入 `units` 的回合被一起清空；
- UI 只看到 `system` + 新 nudge，于是“计划重新开始”。

修法是 `units.push_back(current); current = Array();`，让旧回合与局部变量彻底分离。
G74 的 `context_keeps_user` / `context_long_keeps_user` 就是这条回归的守卫。

## 7. 边界

- 没有 provider 精确 tokenizer；多模态图片不计 token，图片由 G5 的视觉预算单独控制。
- 没有摘要压缩：只丢弃/截断，不把旧回合总结成短消息。
- 没有“固定保留某条旧消息”或用户手工 pin；当前只保证最新 user 回合。
- 80 条消息上限与 token 预算是两个独立门，先触发哪个就按哪个裁。
