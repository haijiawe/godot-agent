# G174 — 聊天区对齐主流对话体验

G173 的聊天区仍是“每张卡一个全宽面板 + 标题/状态/详情 + 纯文本”。用户截图里一条 `1+1` 会话占满整屏、Markdown `**` 不渲染、没有用户气泡和助手头像，下方还留出大块空白。G174 只改 Workbench 聊天视图，不动协议、工具面和会话存储。

## 1. 消息呈现

| 角色 | 呈现 |
|---|---|
| 用户 | 右对齐蓝色圆角气泡，无标题/状态/详情按钮；宽度按内容长度计算，限制在聊天区约 80% |
| 助手 | 左侧 24 px `AI` 圆形头像 + `智能体` 标题，透明背景，正文左缩进 32 px 与标题对齐；不显示 `info` 和“详情” |
| 工具/计划/审批 | 保留紧凑卡片、状态条、`活动`/`展开`/`详情`；工具卡片默认折叠 |
| 错误/停止 | 保留 `重试` 与既有停止原因 |

助手正文改用 `RichTextLabel` + BBCode，`_markdown_to_bbcode()` 支持：

- `**粗体**`、行内 `` `code` ``；
- 三反引号代码块（输出 `[code]...[/code]`，不使用 Godot 4.8 不支持的 `[codeblock]`）；
- `#` 标题、`-` / `*` 列表与空行。

`RichTextLabel` 先 `set_use_bbcode(true)` 再 `set_text()`；并清空 `normal`/`focus` StyleBox，避免编辑器默认富文本边框在透明助手消息上画出整宽描边。

## 2. 工具调用折叠

工具卡默认只占一行：

```text
project_query                          [活动] [展开] [详情]
```

- 成功（`ok`/`done`）不再重复“已完成…”摘要，也不再显示 `ok` 状态标签；
- 失败才显示首行摘要或“调用未成功，展开可查看详情”；
- 背景改为中性深色，只保留左侧绿/红状态条，避免连续成功调用把整屏染绿；
- 展开状态存 `expanded_cards`，同一 `call_id` 刷新后保持。

## 3. 布局

| 节点 | 行为 |
|---|---|
| `ChatBodyScroll` / `ChatBody` | 垂直 `SIZE_EXPAND_FILL`，聊天正文随可用高度扩展 |
| `ChatCardsScroll` / `ChatCards` | 卡片区可滚动；顶部放 `ChatCardsSpacer`，消息少时贴近输入框而不是顶部悬浮 |
| `ChatComposer` | 固定在底部，始终可见 |
| `WorkbenchSidecar` | 默认折叠为 43 px 的“团队 / 审批 / 任务”条，`WorkbenchSidecarToggle` 展开为 190 px |
| 自动滚动 | 渲染后 `set_deferred("scroll_vertical", 1000000)`，新消息落到底部 |

760×820 工作台实测：`ChatMain=(750,608)`、`ChatBodyScroll=(750,377)`、`ChatCardsScroll=(750,345)`、`WorkbenchSidecar=(750,43)`、`ChatModelBar=(750,34)`、`ChatComposer=(750,95)`；隐藏 sidecar 后正文 426，卡片区 394。

## 4. 兼容

`ChatCards` 的直接子节点仍是 `PanelContainer`，meta `kind/status/tool/call_id` 不变；`CardDetails*`、`CardLocate*`、`CardToolRetry`、`CardDetailsDialog` 继续存在。G75/G6/G126 对卡片数量、详情、定位和审批偏好的断言不受影响。

## 5. 验收

| 项 | 结果 |
|---|---|
| 引擎构建 | `BUILD_EXIT=0`（增量约 30–80 s） |
| `tests/g75_cards.py` | `G75_RESULT=PASS` |
| `tests/g6_workbench.py` | `G6_RESULT=PASS` |
| `tests/g126_plan_repair.py` | `G126_RESULT=PASS` |
| `tests/g166_workbench_layout.py` | `G166_CHECKS=30`，退出码 0 |
| `tests/g168_chat_context.py --headful` | `G168_FAILURES=0` / `G168_RESULT=PASS` |
| 截图 | 760×820，真实 demo 工程，临时 EditorPlugin `get_texture()` 内部截图 |

证据：

- `docs/evidence/g174/chat-thread-top.png`
- `docs/evidence/g174/chat-thread-bottom.png`
- `docs/evidence/g174/chat-thread.log`

## 6. 已知边界

- 底部 sidecar 仍保留 43 px 折叠条（团队/审批/任务入口）；完全隐藏会破坏 G166/G168 的可见性断言。
- 工具折叠时只保留工具名、状态条和三个动作；完整参数/结果仍在“详情”或展开后查看。
- Markdown 只覆盖常用子集，不解析表格、图片、脚注和嵌套列表。
- 原文视图仍通过 `ChatRawToggle` 切换；卡片视图优先，不把原始逐字记录混排进消息流。
