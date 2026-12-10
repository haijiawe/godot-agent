# G212 工作台密度与成员行

日期：2026-12-07
状态：完成
关联：G208/G209/G211、`docs/design/agent-cockpit-v4/04-work.png`

## 为什么做

G211 的截图暴露三个问题：

1. 队列默认 8 条 + 活动默认 8 条把“下一步建议”顶出首屏；
2. 活动每条两行（调用 + 参数摘要），在 520 px 右栏里过重；
3. “当前班组”在已有真实子代理时仍是一段文本，没有设计稿的角色行和成员进度条。

## 改动

1. 队列默认预览 4 条，活动默认预览 3 条；超过阈值才显示 `查看全部`，展开仍是全部。`WorkbenchQueueCardAction` / `WorkbenchActivityCardAction` 的阈值同步改为 `>4` / `>3`。
2. 活动卡每条压成一行：`✓ 工具名 · 成功 · N 毫秒`，参数摘要不再进卡片；详细参数仍在旧活动页与单工具详情里。
3. 队列项改为任务标题在前、`角色 · 排队` 在后，和设计稿的“标题 / 副标题”层级一致。
4. 新增 `WorkbenchTeamRows`：有真实子代理时隐藏文本日志，按成员渲染头像占位、角色名、状态、任务与 3 px 成员进度条（`WorkbenchMemberNProgress`，`max=member.max_steps`、`value=member.steps`）；没有子代理时仍显示可用角色。
5. 没有运行中的成员但队列非空时，班组卡按 `auto_resume` 显示“正在领取队列任务…”或“队列已暂停：打开自动续跑后开始执行。”，不再只写“还没有运行中的成员”。
6. `WorkbenchNextAction` 从 `去对话` 改为 `运行`：回填建议后关闭工作台并直接调用 `_send_chat()`，不再要求用户二次按发送。
7. `AgentHost::llm_subagent_spawn()` 注册子代理后补 `_refresh_dock()`。此前子代理已开始运行，但工作台班组卡要等下一次无关刷新才出现成员行。

## 验证

- `tests/g211_workbench_data.py`：34 项 PASS。除 30 项计划/队列/暂停提示外，测试驱动起一个“接受请求但永不回包”的本地 socket，让真实子代理保持 `running`；断言 `WorkbenchTeamRows` 有 1 行、`WorkbenchMemberProgress1` 存在，并写出第二张成员行截图。
- `tests/g166_workbench_layout.py`：96 项 PASS，新增 `g212_team_rows_present`，并把 `WorkbenchNextAction` 文本断言为 `运行`。
- `tools/check.py`：OK。
- 截图：
  - `docs/evidence/g211/workbench.png`：5 张卡片全部在首屏内，队列 4 条 + `查看全部`，活动 3 条，下一步建议与 `运行` 可见；
  - `docs/evidence/g211/workbench-team.png`：真实子代理 `引擎核心 · 运行中` 的成员行、任务与成员进度条。

## 边界

- 成员截图里的子代理连接的是一个本地挂起端点，状态是 `running`、步骤为 0；它验证的是行结构、状态和进度条绑定，不是一次完成的团队任务。
- 成员行没有“暂停/停止”按钮，避免在未确认的情况下取消子代理。
- 成员进度条的值来自 `llm_subagents()` 的 `steps/max_steps`，不是独立任务存储。
