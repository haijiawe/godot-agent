# G216：工作台摘要标题与 G6 现行外壳回归

## 结论

G216 把工作台第一张卡从通用的“当前任务”改成真实任务标题，右侧状态仍然显示 `执行中 · 2/4 步`；同时把 G6 从旧的 8 页签控件回归改写为现行单页外壳回归。G211 43 项 PASS，G6 PASS，G166 98 项 PASS。

## 任务卡标题

`make_workbench_card()` 现在额外返回标题 Label，任务卡标题保存到 `workbench_task_title`。有任务时：

```text
G211 工作台真实数据                     执行中 · 2/4 步   步骤
────────────────────────────────────────────────────────
下一步：s3 搭建场景结构
```

无任务时仍显示 `当前任务 / 还没有任务计划`。任务标题不再在正文里重复，正文只留下一步或展开后的步骤列表，信息层级与设计稿的 summary 卡一致。

`WorkbenchTeamCardStatus` 也从 `运行 N` 改为 `N 人运行`，和设计稿的“2 人运行”对齐。

## G6 回归改写

G6 原本验证 8 个页签里的 Agents / Approvals / Tasks / Activity / Problems / Diff 控件。G199–G210 已把用户界面改成“对话常驻、历史抽屉、工作台上下文视图”，这些控件不再是用户入口；继续按旧节点断言只会测到隐藏实现。

G6 现在验证现行外壳：

- 8 个 `WorkbenchTabs` 页面仍是隐藏节点契约，页签栏不可见。
- 真实 `ChatInput` / `ChatSend` 发送，慢速 mock SSE 下保持至少 5 帧、流式文本可见、工具调用 1 次、最终 `G6_CHAT_OK` 落到工具卡。
- `ChatHistoryButton` 打开 `ChatHistoryDrawer`，`ChatHistoryClose` 关闭 `ChatHistoryOverlay`。
- `AgentHeaderMore` 第 9 项打开 `WorkbenchSurface`，`WorkbenchHeadBadge` 非空，返回后工作台隐藏、对话页恢复。

旧问题上 G6 曾出现 `chat_search` 为 null 的脚本错误；新探针不再假设历史搜索在常驻侧栏。脚本、Problems、Diff、审批细节仍由 G72/G166/G200/G201/G207/G211 覆盖。

## 验证

- G211：43 项 PASS；`task_title_in_card` 改为断言 `WorkbenchTaskCardTitle` 文本。
- G6：`G6_RESULT=PASS`，`G6_FAILURES=0`。
- G166：98 项 PASS。
- `tools/check.py`：OK。

截图：`docs/evidence/g211/workbench.png`、`workbench-team.png`。

## 边界

- 任务标题 Label 仍可能被 88 px 的状态标签挤压；当前中文标题在 520 px 侧栏内可显示，更长的标题会省略。
- G6 不再覆盖旧 8 页签内部控件；那些实现若被删除，G6 不会发现。保留的 `tabs_eight` 只保证隐藏页面契约还在。
- G6 仍是 mock SSE，不连真实模型；真实模型端到端不在本轮范围内。
