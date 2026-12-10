# G206 单层滚动与跨回合工具组

## 1. 结论

G206 处理两处最明显的“和设计稿不像”：

1. 去掉 `ChatCards` 外面那层独立 `ScrollContainer`，聊天记录只由 `ChatBodyScroll` 一层滚动；
2. 相邻工具卡不再要求属于同一个 assistant 回合才合并，跨回合的连续工具调用也合并成一条 `运行 N 个工具`。

## 2. 单层滚动

旧结构：

```text
ChatMain
└─ ChatBodyScroll（外层滚动）
   └─ ChatBody
      ├─ ChatCardsScroll（内层滚动，固定最小高 180）
      │  └─ ChatCards
      ├─ ApprovalCard
      └─ ChatStatus
```

新结构：

```text
ChatMain
└─ ChatBodyScroll（唯一滚动）
   └─ ChatBody
      ├─ ChatCards
      ├─ ApprovalCard
      └─ ChatStatus
```

- `ChatCards` 直接挂在 `ChatBody`，不再有固定 180 px 的内层视口。
- `_scroll_chat_to_bottom()` 改为滚动 `ChatBodyScroll`。
- 原文模式切换时直接隐藏 `ChatCards`；`_render_cards()` 也会在原文模式下保持卡片隐藏，避免新卡片从原文视图下冒出来。
- G75 探针从查找 `ChatCardsScroll` 改为查找 `ChatBodyScroll`。

## 3. 跨回合工具组

`ChatPresentation` 仍然给每个工具卡带 `group_id = "assistant:<history index>"`；API 仍保证每张工具卡有独立 `call_id`。UI 合并规则改为：

- 当前卡是 `tool` 且 `group_id` 非空；
- 下一张卡也是 `tool` 且 `group_id` 非空；
- 中间只要出现 message / user / approval 等非工具卡，就断开。

因此：

- 同一 assistant 回合的 3 个并行工具调用仍合并；
- 模型一个一个调用、每轮只发一个工具时，连续的工具卡也合并；
- 两个独立请求之间有用户消息或助手说明文字，不会误合并。

G201 的 mock 已从“一轮返回 3 个工具”改成“三轮各返回 1 个工具”，仍然只断言一个 `运行 3 个工具` 面板，专门覆盖跨回合合并。

## 4. 验证

| 项目 | 结果 |
|---|---|
| 构建 | `scons: done building targets`，EXIT=0 |
| G201 | `G201_TOOL_GROUP=PASS`，mock 三次 `tool_count=1/2/3`，UI 仍只有一个工具组 |
| G200 + G204 真窗口 | `G200_RESULT=PASS`；截图里 `workspace.apply_patch` 与 `workspace.read` 已合并为 `运行 2 个工具` |
| G166 真窗口 | `G166_CHECKS=85`，新增 `g206_single_scroll` |
| G75 / G126 / G133 | 全部 PASS |
| 仓库校验 | `tools/check.py` 通过 |

## 5. 限制

- 跨回合合并的边界是“中间没有非工具卡”。如果模型连续多轮只发工具、没有任何文字，会被视为同一条运行；这是有意的。
- 单层滚动后 `ApprovalCard` 也随内容滚动；待批准时如果用户停在历史顶部，需要滚到底才能看到审批卡。当前仍会在状态变化时尝试滚到底。
- `ChatBodyScroll` 是唯一滚动容器，旧的外部插件如果按 `ChatCardsScroll` 查找节点会失效；仓库内 G75 已同步。
