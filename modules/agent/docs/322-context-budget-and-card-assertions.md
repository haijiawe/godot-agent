# 322 4096 装不下固定开销：预算、被隐藏的审批卡与"卡里多一个锚点"

`g74_plan` 与 `g75_cards` 长时间停在红，追下去是三件不同的事，但都属"探针假设与产品现状已经不一致"，不是产品 bug。

## 一、`context_tokens: 4096` 装不下工具表

两个 fixture 的 plan 阶段都配了 `context_tokens: 4096`，而固定开销远不止这些：

- 工具 schema 约 5.6k tokens（25 个工具）；
- 系统提示约 3.2k tokens。

`ContextBuilder::build()` 里 `history_budget = MAX(256, budget - tool_tokens)`，4096 时只剩 256；`retain_cap` 也就跟着塌到几百，连当前这一回合（用户消息 + 助手 tool_call + 工具结果）都放不下，于是整段历史被折成 `<compacted-history>` 摘要。

后果在 mock 侧格外明显：`g75_cards.py` 的 `decide()` 用 `tool_count = 请求里 role=="tool" 的条数` 判断"我是不是刚跑过工具"。历史一塌缩，工具消息全消失，`tool_count` 归零，mock 就再发一次 `task.plan` —— 计划卡重来、卡片数变多、计划停在 `verifying`。证据是当时在 `decide()` 里打的 `G75_DECIDE` 三跳 roles：第三跳只剩 `['system','user','user','user','system']`，`tool` 全没了。

**改法：把探针的 plan 阶段预算抬到 16384，并在 fixture 里写清原因。** 压缩行为本身没有被放弃，`g74` 后半段专门用 `context_tokens: 512` 覆盖 tight/长提示的截断路径（`context_tight_config`、`context_keeps_user`、`context_long_truncated`）。

期间试过另一条路：在 `ContextBuilder` 里加 `budget_raised`，预算小于"系统提示 + 工具 + 当前回合"时自动放宽窗口。编译验证后回退了 —— 它会让 `g74` 的 `context_long_truncated`（512 预算下超长最新回合必须被缩短）失效，等于把"用户配了 512 就给 512"的既有契约改掉。配置小于固定开销时该压缩就压缩，这不是产品缺陷。

## 二、被拒绝的审批卡不会出现在对话流里

`g75` 的 `approval_card_ui` 断言"拒绝后对话流里出现一张 `kind=approval, status=rejected` 的面板"，实际永远等不到。原因是 `agent_dock.cpp` 的 `_refresh_chat` 里有一段明确的过滤：

```cpp
// Resolved approvals are history, not live conversation. ...
if (String(card.get("kind", "")) == "approval" &&
        String(card.get("status", "")) != "pending" &&
        String(card.get("status", "")) != "waiting") {
    continue;
}
```

已决审批只在 Approvals 工作台留档，对话流里不留 —— 否则它会把真正的结果和产物回执挤到折叠线以下。所以断言改成 `approval_card_hidden`：UI 必须**没有**这张面板，同时 API 侧（`rejected_approval_card`、`approval_card_args`、`approval_history_rejected`）仍然保留完整记录。

## 三、`cards_ui_count` 把"回合锚点"当成了卡片

`_render_turn_rail()` 会往 `ChatCards` 里插 `TurnAnchor<N>` 做回合分隔装饰，它不是卡片面板。旧断言直接比 `cards_box.get_child_count()`，于是 `ui=8` 对 `expected=7`。现在只数真正的面板：跳过 `TurnAnchor*` 前缀的子节点。

## 四、`raw_log_approval` 的时序

原始视图（`ChatLog`）每次渲染都从 `llm_history()` 重建，刚落地的回合可能晚一帧。断言改成 `_wait_raw(chat_log, "G75_APPROVAL_REJECTED")`，最多等 180 帧，而不是立刻读文本。

## 验收

| 探针 | 结果 |
|---|---|
| `g74_plan` | PASS 5.4–7.2s（含 `context_budget` 16384 回显） |
| `g75_cards` | PASS 7.3s |
| `g293_step_budget` / `g294_truncation` / `g295_acceptance` | PASS 11.4s / 10.0s / 20.2s（都是 8192 预算，一起回归过） |
| `g73_chat` / `g279_chat_recovery` / `g6_workbench` | PASS 14.2s / 17.6s / 6.2s |
| `g7_external` / `g72_approval` / `g332_shell_read_loop` | PASS 10.6s / 8.2s / 5.9s |

## 一个顺带的探针健壮性修复

`g74` 的 `task_ui_done` 原来只认英文 `done`，而任务状态标签是翻译过的（"任务 task-15 · 完成 · 1/1 步 · 验收 0/0"），于是永远红。现在两种写法都接受。