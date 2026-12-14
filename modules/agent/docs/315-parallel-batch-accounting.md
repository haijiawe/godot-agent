# 315 并行批次的记账

## 现场

`g329` 的“等待不计步”修完之后，真模型团队跑的账还是对不上：

```
STEPS=64 TOOL_CALLS=72
sub-1 steps=5  tools=?   timeout
sub-2 steps=30 tools=4
```

一个成员跑了 30 步、只调了 4 次工具。当时的第一反应是“模型在空想、每步都在说废话”。
真的打开引擎日志看轮次打点，是另一回事：

```
AGENT_STEP_ROUND progress=yes wait_rounds=0 index=2 total=2 calls=0
AGENT_STEP_ROUND progress=no  wait_rounds=1 index=1 total=1 calls=8
```

`total=2` 的轮次走的是 `_can_run_parallel_batch()` 的并行只读批次
（`pending_tool_calls.size() >= 2` 才并行）。而并行路径
（`ParallelToolJob::run()` → `host->execute_parallel_tool_body()`）
**从不经过 `_execute_tool()`**，`tool_call_count++` 和 `recent_tool_calls.push_back()`
都写在 `_execute_tool()` 里。于是：

- 并行批次里调用的工具**不进计数**；
- 并行批次里调用的工具**不进最近工具列表**，而 `agent.team status`、
  团队快照与停靠面板读的正是 `recent_tool_calls`。

结论：`30 步 4 工具` 不是模型空转，是**报告面失真**。
`calls=0` 的另一半是拒绝分支（deny 不计 `tool_call_count`，但按要求设
`round_progressed=true`，因为它确实消耗了模型一轮推理）。

## 修法

`LlmAgent::_run_parallel_tool_batch()` 的结果循环里，对每个已完成的任务补两件事：

1. `tool_call_count++`——与串行路径同口径。`execute_parallel_tool_body()` 内部只做
   prepare + 执行 body，不会绕回 `_execute_tool()`，所以补这一行**不会重复计数**。
2. 写一条 `recent_tool_calls`（name / ok / code / message / ms，字段与串行一致，
   上限同样 24 条）。计数是给预算和报告用的，列表是给人看和给 `agent.team` 回读用的，
   两者缺一都会让“这一步到底做了什么”不可查。

另外加了 `AGENT_DEBUG_STEPS=1` 时的轮次打点：

```
AGENT_STEP_ROUND progress=%s wait_rounds=%d index=%d total=%d calls=%d
```

只在环境变量存在时打印。`30 步 4 工具` 这类账能对得上，靠的就是它；
没有它只能猜“模型是不是在空想”。

## 证据

`tests/g329_wait_budget.py` 的成员从“每轮 1 个 `workspace.read`”改成
“每轮 2 个不同的 `workspace.read`”（读 `res://data/p<N>.txt` 与 `p<N+6>.txt`，
`data/p1..p12.txt` 共 12 个唯一目标），这样才真正踩到并行批次。

| 指标 | 只有计数 | 计数 + 最近工具 | 回退计数（A/B） |
| --- | --- | --- | --- |
| `G329_CHILD_STEPS` | 6 | 6 | 6 |
| `G329_CHILD_TOOLS` | 12 | 12 | **0** |
| `G329_CHILD_RECENT` | — | 12 | **0** |
| 断言 | 绿 | 绿 | `parallel_calls_counted` / `parallel_calls_reported` 红 |

`G329_CHECKS=16`、`G329_MAIN_USED=1`（6 次 `agent.wait` 只花 1 步）。
两段 A/B 都实测过：禁 `tool_call_count++` → `CHILD_TOOLS=0` 红；
禁 `recent_tool_calls.push_back()` → `CHILD_RECENT=0` 红。

## 回归

| 探针 | 结果 |
| --- | --- |
| `g329_wait_budget` | PASS 7.3s |
| `g159_write_team` | PASS 17.5s |
| `g164_persistent_team` | PASS 28.9s |
| `g167_team_writes` | PASS 13.2s |
| `g269_team_task` | PASS 9.9s |
| `g270_team_edge` | PASS 11.9s |
| `g292_changes_tools` | PASS 7.2s |
| `g94_scene_create_wait` | PASS 18.1s |

`tools/check.py`：7 步 OK（173 工具 / 25 岗 / 278 py）。
全部单进程串行（`-j 1`）跑，跑完 `Get-Process godot*` 为 0。

## 边界

- 只补了“记账”，没有改并行批次的执行语义：仍是只读工具、仍要求 `size >= 2`、
  仍由 `_can_run_parallel_batch()` 判安全谓词。
- **重复读守卫没有覆盖并行路径**：`read_target_counts` 的计数在 `_execute_tool()` 里，
  并行批次读同一个文件不累加、也就不会触发“别再读了”的拦截。这是下一个真缺口，
  未修。
- `g296` 仍未 `G296_VERIFY=PASS`。本轮给出的是“报告不再骗人”，
  以及据此看出的下一条线索：`sub-2` 的 30 步里大量是拒绝分支，主代理 24 次调用里
  8 次 `exec.run` 是自己下场干活，不是等成员。