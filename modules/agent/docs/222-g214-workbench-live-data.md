# G214：工作台真实耗时、成员停止与对话状态摘要

## 结论

G214 补齐工作台和对话底部四处“有节点、没信息”的缺口：成员行可停止、队列项显示真实排队时长、活动行显示发生时间、工作台标题显示当前任务与进度，对话底栏显示上下文比例、待审文件数和场景。G211 增至 43 项 PASS，G166 98 项 PASS。

## 成员停止

真实子代理行在 `status == "running"` 时增加 `WorkbenchMemberStop1..8` 的 `停止` 按钮，调用已有的 `host.llm_subagent_cancel(chat_id, child_id, reason)`。成功后状态条提示“已停止一个团队成员的当前任务”，并立即重绘工作台；失败时显示原始 `message`，不伪造成功。

停止只结束该子代理的当前任务，不删除成员记录；成员行会以 `已取消` 状态继续显示，直到会话清理。

## 队列与活动时间

- 队列项第二行追加 `· 排队 N 秒/分钟/小时`，时间取 `queued_ms`，旧数据回退 `created_ms`。
- 活动行末尾追加 `· N 秒前/分钟前`，时间取 `recent_calls[i].at_ms`（OS ticks），经过 `_ticks_ago_label()` 换算。
- 两者都只展示真实时间；字段缺失或为 0 时返回空字符串，不补默认值。

## 标题与对话状态

`WorkbenchSubtitle` 优先显示当前任务标题与 `2/4 步`；有审批时改为 `N 个任务等待批准`；没有任务时仍回退到 `N 个角色 · 运行 N · 排队 N`。

`WorkbenchHeadBadge` 显示运行中的成员数；没有成员但队列非空时显示 `待命 · 排队 N`；有审批时追加 `· N 个待批准`，并用琥珀色区分。

`ChatStatusMeta` 固定在对话底部右侧，文本为：

```text
上下文 3% · 1 个文件 · main.tscn
```

百分比来自 `state["context"]["used_tokens"] / budget_tokens`；文件数统计 `state["resources"]` 中 `action == "write" && !reverted` 的条目；场景名取 `snapshot["edited_scene"]`，无场景时显示 `无场景`。tooltip 展开完整词元数和路径。

## 验证

- G211：43 项 PASS。新增 `member_stop_action`、`member_cancelled`、`workbench_head_badge`、`head_badge_member`；`workbench_subtitle_real` 断言任务标题 + `2/4 步`。
- G166：98 项 PASS，新增 `chat_status_meta_present`。
- G72：`G72_RESULT=PASS`，真实 UI 审批路径可继续运行。

截图：`docs/evidence/g214/chat.png`、`docs/evidence/g211/workbench.png`、`docs/evidence/g211/workbench-team.png`。

## 边界

- 成员行只提供 `停止`，没有暂停/恢复；暂停需要队列调度器支持可中断的领取状态，当前 `llm_subagent_cancel` 只能取消。
- 队列/活动时间是渲染时的快照，不会每秒自动刷新；需要下一次 dock refresh 才更新。
- 对话状态的文件数只统计当前会话待审写入，不含已撤销或已保留的历史文件。
- `ChatStatusMeta` 在极窄宽度下会被省略号截断，tooltip 仍保留完整文本。
