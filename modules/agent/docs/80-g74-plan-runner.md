# G74：计划-执行-验证闭环

> 解决的问题：模型会调用 `task.plan`，但计划只是“摆在那里”。步骤做完后它可能直接
> 结束、不调用 `task.verify`；验收失败也没有修复轮上限。G74 在**不改 TaskStore 状态机**
> 的前提下，观察工具轮结束时的任务快照，必要时插入一条 system nudge，或按预算停止。

## 1. 归属

| 组件 | 职责 |
|---|---|
| `TaskStore` | 计划、步骤状态、验收、证据；唯一事实来源 |
| `task.plan` / `task.verify` | 模型可调用的工具，仍由 dispatcher 执行 |
| `PlanRunner` | 只读 `TaskStore.snapshot(session)`，决定 `continue / nudge / stop` |
| `LlmAgent` | 把 nudge 追加为 system 消息并继续请求；stop 时进入 `PHASE_DONE` |

`PlanRunner` 不写任务，不伪造工具结果，也不替模型调用 `task.verify`。它只把“该做什么”
变成一条 system 消息，最终动作仍由模型决定。

## 2. 触发规则

| 任务状态 + 刚执行的工具 | 队列 | 默认文案（英文 system） |
|---|---|---|
| `done` 且首次看到 | `plan_complete` | 总结改动、引用验证证据、不要再调工具 |
| `verifying` 且工具是 `task.verify`，工具失败 | `verify_error` | 读错误、修实现/证据、再 verify；带修复轮次 |
| `verifying` 且 `task.verify` 成功但 `data.status=="verified"` | `acceptance_failed` | 仍有验收未过，修复后再 verify |
| `verifying` 但不是 `task.verify` | `verify_required` | 用成功步骤的 `evidence_call_ids` 调用 `task.verify` |
| `repairing` / `failed`，状态切换或本次结果失败 | `repair` | 检查失败步骤与错误码，修复后继续 |
| 修复轮 > `max_repair_rounds` | — | `stop_reason=repair_budget_exhausted` |

同一任务快照只排队一条 nudge（`has_pending`），避免连续重复提示。`task_id` 变化时清空
本地计数，上一任务的 `plan_done` / `repair_round` 不会污染下一任务。

## 3. 配置与状态

| 项 | 默认 | 说明 |
|---|---|---|
| `plan_auto` | true | 关闭后 `PlanRunner` 完全不介入，只保留 G5 自动继续 |
| `max_repair_rounds` | 3 | 0..12；达到后 stop，不再请求模型 |

`llm_state.plan` 暴露：

```text
enabled / plan_id / state / repair_round / max_repair_rounds
verify_prompts / nudges / plan_done / stop_reason / last_nudge
step_count / acceptance_count / acceptance_passed
```

`ask()` 与 `_clear_state()` 都会 `plan_runner.reset()`；`load_messages()` 载入旧会话时
不会把上一进程的计数带进来。

## 4. 验收

`tests/g74_plan.py` 用真引擎 + mock SSE 跑一条固定计划：

| 请求 | mock 返回 | 断言 |
|---|---|---|
| 1 | `task.plan`（1 步 `workspace.read`，无验收） | `task.plan` 创建计划 |
| 2 | `workspace.read` | 步骤进入 `done`，任务进入 `verifying` |
| 3 | `task.verify`（`results: []`，无验收时合法） | PlanRunner 已插入 `verify_required` |
| 4 | 最终文本 `G74_PLAN_OK` | 任务 `done`，step `done`，plan card/nudge 存在 |

当前结果：

- `G74_RESULT=PASS`，`G74_FAILURES=0`；
- `plan_done`、`verify_prompt`、`plan_nudges`、`task_done`、`step_done`、`ambient_task_done`、`task_ui_done` 全过；
- 同脚本的 G73b 阶段：512 预算丢旧回合、超长最新回合截断，均保留 user；
- G5 / G6 / G72 / G73 / G75 回归 PASS。

任务面板的 `TaskStatus` 由 `refresh()` 每 30 帧按 `call_count/llm_revision` 刷新；
探针在 `phase=done` 后最多等 180 帧再断言，避免把“UI 还没刷”误判成“任务没完成”。

## 5. 边界

- 只覆盖单计划、单线程工具轮；不并行执行独立步骤。
- `acceptance_failed` 依赖 `task.verify` 回包 `data.status=="verified"`；没有验收项时
  空 `results` 合法，直接完成。
- 修复轮预算只由 PlanRunner 本地计数；进程重启后从 0 开始，不持久化。
- 当前 mock 只覆盖 happy path（`no_repair`）；真正的“验收失败 → 修复 → 再 verify”和
  `repair_budget_exhausted` 停止尚未有独立真机用例，这是下一步缺口。
- nudge 是 system 消息，会写入 ChatStore；Workbench 的卡片视图把它显示为折叠的“运行提示”。
