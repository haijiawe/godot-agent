# G201 工具组卡片

## 1. 结论

G199/G200 之后，聊天里的工具调用仍是“每次调用一张卡”。同一轮连续读三个文件，会出现三张几乎相同的卡，把对话挤成工具日志。G201 按设计稿改成一组：

- 同一个助手回合内的连续工具调用折叠成一个 `运行 N 个工具` 面板；
- 面板头显示总状态与总耗时；
- 每行一个调用，显示状态、中文工具名、主参数路径、结果摘要；
- 默认展开，可收起；点行仍打开原有详情，失败行可重试，也可以跳到编辑器里的活动对象。

只改呈现层（`ChatPresentation` + `AgentDock`），不改 `llm_cards()` 契约，也不合并 API 返回的卡片。

## 2. 界面

| 区域 | 实现 |
|---|---|
| 组容器 | `ToolGroup<index>`（`PanelContainer`，meta `kind=tool_group`）；`ToolGroupTitle` 显示 `运行 N 个工具` |
| 组状态 | `ToolGroupSummary`：`全部完成` / `N 个失败` / `运行中`；有耗时显示 `ToolGroupTime` |
| 折叠 | `ToolGroupToggle` 默认“展开”，点击改“收起”；状态按首个调用 ID 存在 `tool_group:<call_id>`，重绘后保持 |
| 行 | `ToolGroupRow<index>`，主按钮仍命名 `CardDetails<index>` 并带 `call_id`，点击打开原卡片详情 |
| 行文本 | 状态图标 + 中文工具名 + 主参数路径 + 结果摘要，例如 `读取文件 main.gd · 已完成` |
| 展开详情 | `ToolGroupDetail<index>` 显示参数与结果摘要；失败行显示 `CardToolRetry`，并显示 `CardLocate<index>`“活动” |

分组条件：连续 `kind=="tool"`、`group_id` 非空且相同、数量 `>=2`。单工具调用完全保持原样，避免破坏已有单卡断言。

```text
ChatCardsScroll
└─ 卡片列表
   ├─ ToolGroup0 (PanelContainer)
   │  ├─ ToolGroupTitle        运行 3 个工具
   │  ├─ ToolGroupSummary      全部完成
   │  ├─ ToolGroupToggle       展开/收起
   │  ├─ ToolGroupRow0         CardDetails0
   │  ├─ ToolGroupRow1         CardDetails1
   │  └─ ToolGroupRow2         CardDetails2
   └─ 助手正文卡
```

## 3. 数据来源

`ChatPresentation::build()` 给每个工具卡补两个字段：

| 字段 | 含义 |
|---|---|
| `group_id` | `assistant:<history index>`，同一助手回合共享；跨回合不合并 |
| `ms` | 工具结果里 `ms` 或 `duration_ms` 的耗时，没有就不显示 |

API 仍每调用返回一张工具卡；分组只发生在 UI。这样会话历史、外部客户端和已有测试都不需要迁移，旧会话没有 `group_id` 时自然退回单卡。

工具中文名映射覆盖常见只读与写入工具（`workspace_read`、`workspace_apply_patch`、`scene_tree_get`、`scene_node_get`、`task_plan`、`task_verify` 等）；未知工具保留原始 wire name。

## 4. 验证

`tests/g201_tool_group.py` 通过确定性 SSE 服务在一个助手回合返回三个只读调用：

| 断言 | 结果 |
|---|---|
| API 仍有 3 张工具卡，3 张都有 `group_id` | PASS |
| UI 只有 1 个 `ToolGroup*` 面板 | PASS |
| 标题 `运行 3 个工具`、摘要 `全部完成`、3 个组行 | PASS |
| 行文本含 `main.gd` / `main.tscn`，默认展开 | PASS |
| 展开后 3 个 `ToolGroupDetail*` | PASS |
| 点击首行打开 `CardDetailsDialog` | PASS |
| 真窗口截图 | `docs/evidence/g201/tool-group.png` |

回归：G201 headless / headful 均 `G201_RESULT=PASS`；G166 80 项、G200、G133、G126、G75 通过。

## 5. 限制

- 只合并同一助手回合内的连续工具调用；中间夹用户消息或非工具卡时仍分段。
- 旧会话的工具卡没有 `group_id`，保持单卡显示。
- 耗时依赖工具结果带回 `ms`/`duration_ms`；缺失时不显示，不伪造。
- 折叠态只有紧凑行；重试/活动按钮在展开后出现。
