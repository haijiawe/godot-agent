# 314 等成员不算步数

## 现场

`g296_team_game` 的真模型团队跑，主代理的工具序列是

```
agent.team, agent.wait ×6, workspace.read, exec.run ×2, agent.team ×3,
agent.wait ×10, workspace.read, agent.wait ×2, exec.run ×5
```

24 次调用里 10 次是 `agent.wait`，最后 `STEPS=64 TOOL_CALLS=71` 把预算用尽，
游戏没做完。子代理那边同时是 `sub-1 steps=5 status=timeout`、
`sub-2 steps=4 status=timeout` —— 主代理不是在推进，是在等。

两个原因叠在一起：

1. `LlmAgent::_finish_tool_round()` 无条件 `step_count++`：**每一个工具轮次都算一步**，
   不管这一轮只是回了一句“还在跑”。
2. `AgentHost::llm_subagent_wait_for()` 的阻塞窗口被 `CLAMP(p_timeout_ms, 0, 10000)` 封在
   10 秒，GUI 运行再压到 2 秒。一个成员跑两分钟，主代理就得调十几次
   `agent.wait`，每次一步。

也就是说：越是要等真实工作量，预算越是先被“等”吃掉。

## 修法

- `LlmAgent` 新增 `round_progressed` / `wait_rounds`。`_run_parallel_tool_batch()` 与
  `_run_pending_tool_calls()` 在追加工具结果后判断这一轮是否真的推进了：
  - `agent.wait` 返回 `done=false` 且没有 `pending_write` → 只是“还在跑”，**不计步**；
  - `done=true`（成员结束）或 `pending_write` 非空（要主代理批准）→ 计步，
    因为这两种结果需要主代理决策；
  - 任何其它工具（含失败的 `agent.wait`）→ 计步，避免模型在同一个错误上空转。
- `_finish_tool_round()` 里：有推进则 `step_count++` 并清零 `wait_rounds`；否则只累加
  `wait_rounds`，连续 40 轮（`kMaxFreeWaitRounds`）才开始计步 —— 兜底是“成员永远不结束”
  也不能把回合吊死。
- 阻塞窗口：`CLAMP(p_timeout_ms, 0, 60000)`，GUI 运行 5 秒上限（工具调用跑在主线程，
  太久会卡窗口），headless 可以等满 60 秒。`specs/tools/agent.toml` 同步
  `max = 60000` 并重新生成 `register_tools.cpp`。

## 证据

新增 `tests/g329_wait_budget.py` + `tests/fixtures/g329-wait-budget`：mock 主代理派 1 个只读成员，
然后用 `timeout_ms=300` 连等 6 次，成员在这期间真跑（每步 0.35 s 延迟，共 6 步）。

同一个探针在新旧二进制上的差别：

| 指标 | 旧逻辑 | 新逻辑 |
| --- | --- | --- |
| 主代理消耗步数 `G329_MAIN_USED` | **7** | **1** |
| 断言 | `G329_FAIL=wait_does_not_burn_budget {"used":7,"waits":6}` | 全绿 |
| 成员步数 `G329_CHILD_STEPS` | 6 | 6 |
| `agent.wait` schema 上限 | 10000 | 60000 |

`G329_CHECKS=13`，`G329_WAIT_TIMEOUT_MAX=60000` 由探针从真实请求的 `tools` 里读出，
不是读源码。

## 回归

| 探针 | 结果 |
| --- | --- |
| `g329_wait_budget` | PASS 12.6s |
| `g164_persistent_team` | PASS 15.7s |
| `g167_team_writes` | PASS 17.4s |

`tools/check.py`：7 步 OK（173 工具 / 25 岗 / 278 py）。

## 边界

- 只对 `agent.wait` 生效。`agent.team action=status` 仍然计步：那是主动查询，
  模型可以也应该在预算里为它付钱。
- 40 轮兜底意味着“成员卡住”时主代理最终还是会付一步；这一步是刻意的止损点。
- 这不解决团队预算的另一个大头：`g296` 里主代理还花了 17 次审批在 `exec.run` 上。
  那是“成员要跑命令”的审批经济学，本轮未动。