# G165 团队任务队列：空闲自动领取与重启续跑

G164 解决了“团队有记忆”，但一次最多只派 4 名成员，超出的任务只能由负责人等成员结束后再派；编辑器重启后，未完成任务也只是标成“已中断”。G165 把这两段接成真正的长活：任务先落盘排队，成员空闲自动领取；编辑器重启后，被打断或仍在排队的任务自动重新排队，最多续跑一次。

## 1. 队列放在哪里

不新增文件，仍复用 `ChatStore` 的每会话 `team`：

```text
chats[].team:
  auto_resume: true | false
  tasks[]:
    id, child_id, previous_child_id, role, role_label, task, text,
    status, error, steps, max_steps, tool_calls,
    created_ms, queued_ms, started_ms, ended_ms, elapsed_ms,
    attempts, resume_count, timeout_ms, session_id,
    write, write_tools, write_paths
```

- `status="queued"` 的任务是队列，不进入“历史”；历史只统计已开始或已结束的任务。
- 历史最多 **80** 条，队列最多 **32** 条；任务文本最多 6000 字符，错误 1000 字符。
- 队列项保留原始 `role/task/write/write_tools/write_paths/max_steps/timeout_ms/session_id`，重启后不需要重新问用户。
- `task-<墙钟毫秒>-<counter>` 作为任务 id；运行中记录的 `child_id` 只用于本轮进程，重启后先挪到 `previous_child_id`。

## 2. 工具入口

`agent.team` 新增两个 action，原有 `spawn` 语义不变：

| action | 用途 |
|---|---|
| `spawn` | 立即派 1..4 名成员；超过 4 仍返回 `busy`，保持 G157 契约 |
| `enqueue` | 接收 1..16 项任务，先落盘再派发；空缺由空闲成员自动领取 |
| `auto_resume` | 每会话开关，默认开启；关闭只停止领取，队列不丢 |
| `cancel` | 新增 `task_id`，可只取消一条排队任务；空 `child_id` + 空 `task_id` 取消全部运行中与排队任务 |

`enqueue` 返回 `accepted/started/count/started_count/queue_count/running/auto_resume/read_only/write_count/message`。没有模型配置时任务保持 `queued`，不会被误标失败。

## 3. 自动派发

`AgentHost` 增加 `team_dispatch_pending` 集合，每帧在 `_poll_subagents()` 后调用 `_dispatch_team_queues()`：

1. 只处理 `auto_resume=true`、存在、且模型已配置的会话；
2. 单会话最多 4 个 `running`，全局 16 个子代理记录上限继续由 `llm_subagent_spawn` 把守；
3. 每次从队首取一条 `queued`，启动成功后写 `running`、`child_id`、`started_ms`、`attempts+1`；
4. 队列空或没有空闲槽就清掉待派发标记，不空转；
5. 模型配置/队列上限等可恢复失败保持 `queued`；角色失效、参数错误等不可恢复失败才写 `failed`。

## 4. 重启续跑

`_restore_team_history()` 按会话 `team.auto_resume` 分支：

- **开启（默认）**：把 `running/starting/waiting_approval` 且 `resume_count < 1` 的任务改回 `queued`，保留任务 payload，`previous_child_id` 记录旧子代理，`started_ms=0`，错误写“编辑器重启，任务已自动重新排队（第 1 次）”；每项最多自动续跑一次，避免崩溃循环。
- **关闭**：仍按 G164 标 `interrupted`，错误写“编辑器重启，任务已中断；可由负责人重新派工。”
- 队列里本来就 `queued` 的任务跨重启原样保留，不受一次续跑限制。

重启后不复活旧 `LlmAgent`；续跑是“重新建一个同角色子代理，重放原任务”，所以上下文从任务文本重新开始。

## 5. Workbench

- 团队页新增 `AgentsAutoResume` 复选按钮，中文“自动续跑”，默认勾选；切换即写 `team.auto_resume`，关闭只停止自动领取。
- 状态行显示 `排队 N 项`、`历史 N 项（跨重启保留）`、`自动续跑 开/关`；有运行中任务时把任务数标成“任务 N 项”，全部结束后标“历史 N 项”。
- 角色卡片新增蓝色“排队中”；同一角色多条排队时在卡片显示计数。
- 空闲页显示待办队列（角色、是否重启续跑、任务前 220 字符），历史列表仍在下方。
- 成员列表状态行显示在场成员、运行中、排队、历史与自动续跑状态；`AgentsReport` 汇总报告也会带队列行。

## 6. 真机验收

夹具 `tests/fixtures/g165-team-queue/`，驱动 `tests/g165_team_queue.py`；mock LLM 每次延迟 1.2 秒，让 4 个运行槽真实占满：

1. 第 1 次启动：切 `engine`，`enqueue` 6 项；立即断言 4 个 `running`、2 个 `queued`，团队页出现“排队 2 项”与两张“排队中”卡片；前 4 项完成后断言后 2 项自动开始（`done=4`、`running=2`、`queued=0`），随后在两项仍运行时退出。
2. 第 2 次启动：不重新派工，断言 2 条记录带 `resume_count=1/previous_child_id`，说明重启自动续跑；等待 6 项全部 `done`、队列 0、历史 6；团队页显示“历史 6 项（跨重启保留）”、6 张完成卡片与“自动续跑”勾选。

结果：

- headless：`G165_TOTAL_CHECKS=54`，两阶段 26/28，`EXIT=0`。
- 真窗口：同样 54 项，`EXIT=0`；截图 `docs/evidence/g165/workbench-team-queue.png`（4 运行 + 2 排队）与 `workbench-team-resume.png`（重启后 6 项完成）。
- 回归：G164 三阶段 52、G163 61、G161 106、G162 33、G159 91、G157 53，全部 PASS。
- 构建：`BUILD_EXIT=0`。

## 7. 边界

- **不是无人值守无限自治**：队列由父会话/团队负责人发起；没有模型配置时只排队，不会自己找 key。
- **单会话 4 个运行中、全局 16 条子代理记录**仍是硬上限；队列只解决“多出来的任务怎么等”，不突破并发预算。
- **自动续跑每项最多一次**：反复崩溃不会无限重试；要再跑由负责人重新入队。
- **续跑会重放任务文本，不恢复子代理中间上下文**：子代理仍是一次任务一个 `LlmAgent`。
- **权限不持久化升级**：`auto_resume` 只恢复队列，不会把只读会话变成可写；写任务仍按原 `write/write_tools/write_paths` 与确认门执行。
- **队列按项目/会话隔离**：换项目或换会话看不到另一个队列。

## 8. 代码位置

| 文件 | 改动 |
|---|---|
| `engine/modules/agent/llm/chat_store.cpp` | `team.auto_resume`、队列字段清洗、80 历史 + 32 队列 |
| `engine/modules/agent/agent_host.h/.cpp` | `llm_team_enqueue`、`llm_team_auto_resume`、三参数 `llm_team_cancel`、帧派发、重启续跑、队列读取/取消 |
| `engine/modules/agent/llm/subagent_tools.cpp` | `agent.team action=enqueue/auto_resume`、`task_id`、spawn/enqueue 分别 1..4 / 1..16 |
| `specs/tools/agent.toml` | action enum、tasks 说明、`task_id`、`auto_resume`；`register_tools.cpp` 由生成器重建 |
| `engine/modules/agent/ui/agent_dock.cpp/.h` | `AgentsAutoResume`、排队卡片、队列列表、状态行与报告队列 |
| `tests/g165_team_queue.py`、`tests/fixtures/g165-team-queue/` | 两阶段跨重启队列验收与 1.2 秒延迟 mock |
| `docs/evidence/g165/` | 两阶段日志与两张真窗口截图 |
