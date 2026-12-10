# G211 工作台真实数据验收

日期：2026-12-07
状态：完成
关联：G208/G209/G210、`docs/design/agent-cockpit-v4/04-work.png`

## 为什么做

G208/G209 的工作台卡片只验证了空态。`WorkbenchTaskProgress` 的最大值、任务步骤文案、队列 `查看全部 / 收起` 和下一步建议都没有在真实 `task` / team 数据下被断言。G211 用独立夹具造出真实计划和真实队列，补齐这层验收。

## 夹具

`tests/fixtures/g211-workbench-data`：

- `g211_probe` 调用 `task.plan` 建 4 个 `workspace.read` 步骤；
- 连续调用两次 `workspace.read project.godot`，由 `TaskStore::record_tool_result()` 把前两步标成 `done`，得到真实 `2/4`；
- 以 `engine-core` 角色调用 `llm_team_enqueue` 入队 12 个任务；
- 夹具没有模型端点，`自动续跑` 保持关闭，因此 12 个任务稳定留在队列里，不会被快速失败抽干；
- 通过 `AgentHeaderMore.get_popup().id_pressed.emit(9)` 打开工作台。

## 改动

1. 工作台副标题从“`N 名成员`”改成“`N 个角色`”。旧值统计的是已派生子代理，队列里还有 12 个任务时仍显示“0 名成员”，与“当前班组”列出的 7 个可用角色矛盾。新值取 `llm_team_roster().members`，同一屏内的团队口径一致。
2. 新增 `tests/g211_workbench_data.py` 与 `--g211-shot` / `--g211-team-shot`，断言 34 项：计划 `2/4`、进度条 `max=4/value=2`、任务卡标题与 `✓ s1/✓ s2/· s3`、下一步建议取第三步 intent、队列 `12 > 4`、`查看全部 → 收起 → 查看全部`、展开后出现第 9 条、副标题 `运行 0 / 排队 12`、可用角色含“引擎核心”、本地挂起端点下的真实成员行和成员进度条。

## 证据

`docs/evidence/g211/workbench.png`：真实 `2/4` 进度、7 个角色、12 个排队任务（默认显示 4 条 + `查看全部`）、最近活动。
`docs/evidence/g211/workbench-team.png`：真实子代理 `引擎核心 · 运行中` 的成员行与成员进度条。

## 边界

- 队列、计划、活动来自真实引擎状态，不是 mock；
- 队列默认预览 4 条、活动 3 条，活动压成单行；成员行与成员进度条在 G212 补上，见 `docs/220-g212-workbench-density.md`；
- 成员截图用本地挂起端点保持 `running`，没有完成一次真实模型回合。
