# G210：会话标题可见性与对话页留白

## 问题

两张真实截图（`docs/evidence/g207/batch-revert.png`、`docs/evidence/g209/chat.png`）里，头部只有 `☰`、`＋`、在线状态和齿轮，`ChatSessionTitle` 不可见；同时短对话被 `ChatCardsSpacer` 推到输入框附近，顶部留下整块空白。

## 根因

1. **标题被省略号裁空**。`ChatSessionTitle` 同时设置了 `SIZE_SHRINK_BEGIN`、`OVERRUN_TRIM_ELLIPSIS`，Label 在“可省略”状态下最小宽度只报 21 px。实际中文三字在 11 px 下需要约 33 px，Label 把整段文字裁成空字形，节点、文本、颜色、透明度都正常，所以探针一直判定“存在”。
2. **短对话底部锚定**。`_render_cards()` 在非空时先插入 `ChatCardsSpacer`（`SIZE_EXPAND_FILL`），把卡片推到滚动区底部。该行为来自 G174，但与 v4 设计稿“从顶部开始读”的主线相冲突。

## 改动

- `ChatSessionTitle` 改为固定最小宽度 140 px、`SIZE_FILL`、`clip_text=true`，保留末尾省略；字号保持 11，避免把 54 px 的紧凑头撑高。
- 删除 `ChatCardsSpacer`，对话卡从顶部起排；空态欢迎页仍由 `ChatEmpty` 单独居中。
- `ChatCards` 外面加一层 `ChatCardsMargin`：左右 14 px、顶部 8 px，卡片不再贴着滚动区边缘。
- G166 探针：
  - 新增 `g210_session_title_visible`，要求标题宽度 ≥ 100 px，防止再次退化成空字形；
  - `g206_single_scroll` 允许 `ChatCards` 的父节点是 `ChatCardsMargin`，但仍要求其祖先为 `ChatBody`，没有第二个滚动容器。

## 验证

- G166 真窗口：95 项 PASS（带截图 96 项）。
- G75 卡片：调整 `cards_ui_count` 为按“面板 run”计数，连续工具卡合并后不再依赖已删除的 spacer 凑数；PASS。
- G200 `--g207-revert`：`G200_RESULT=PASS`、`G207_REVERT=PASS`。
- 截图：`docs/evidence/g210/chat.png`（标题、顶部起排、两侧留白、待审条）、`docs/evidence/g210/chat-empty.png`（空态仍居中）、`docs/evidence/g210/review-diff.png`。

## 边界

- 标题仍只显示标题文本，不带面包屑或会话状态；改名入口仍在历史抽屉。
- 顶部留白固定 8 px，不随 Dock 高度变化。
- G166 的 headless 仍会因历史抽屉高度仅 300 失败 `g199_history_drawer_size`，这是既有夹具约束，不是本次回归。
