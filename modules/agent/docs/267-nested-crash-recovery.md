# 267 — G271：嵌套子代理超时与编辑器强杀恢复

> 状态：**已通过 20 项真机断言**（嵌套 14 + 强杀恢复 6）。编辑器、真实 `LlmAgent` 父子循环、`agent.spawn` / `agent.wait`、团队历史存储和进程终止都是真的；只 mock 模型响应。
> 这轮补的是 G270 没覆盖的两条异常路径：**嵌套子代理超时**和**编辑器进程被强杀后的团队历史恢复**。

## 1. 嵌套超时

夹具 `tests/fixtures/g271-nested-edge/` 里，根会话派一个 depth 1 的 `orchestrator` 子代理；该子代理通过真实的 `agent.spawn` 再派一个 depth 2 的孙代理，并给它 `timeout_ms=5000`。孙代理的 mock 响应故意 sleep 8 秒。

验收探针检查：

- 父代理最终 `done`，报告 `G271_PARENT_TIMEOUT_OK`；
- 孙代理最终 `timeout`，错误包含 `exceeded`；
- 根会话仍能 `llm_subagent_wait` 看到这个孙代理的 `timeout` 状态。

```text
G271_CHECKS=14
G271_FAILURES=0
G271_RESULT=PASS
```

### 一个需要明确的 API 语义

`agent.wait` 当前是**非阻塞快照**：它立刻返回子代理当前状态，不会在工具里等到子代理结束。父代理要自己轮询；如果模型轮询得很快、`max_steps` 又很小，可能在子代理超时前就把步数耗尽。

本轮 mock 在父代理的第二次请求里故意 sleep 6 秒，让 5 秒孙代理超时先发生，再返回 `agent.wait` 的结果。这验证了“父代理能看到并转述孙代理超时”，但不等于 `agent.wait` 已经会阻塞等待。若要让模型不用手写轮询，应单独给 `agent.wait` 设计有界阻塞或 `wait_ms`，不要把它当成已完成能力。

## 2. 编辑器强杀恢复

第二个阶段不调用 `quit()`，而是等团队任务已经进入 `running`、探针写出 `res://g271_hold_ready.txt` 后，由驱动直接 `Popen.kill()` 终止编辑器进程。

重启后读取同一个项目、同一个 `user://` 团队账本：

- 找到任务文本包含 `G271_HOLD` 的历史记录；
- 状态必须是 `interrupted`；
- 错误必须包含“重启”；
- 探针输出 `G271_CRASH_STATUS=interrupted`。

```text
G271_CHECKS=6
G271_FAILURES=0
G271_RESULT=PASS
G271_CRASH_STATUS=interrupted
```

强杀阶段之前调用 `llm_team_auto_resume(chat_id, false)`，避免 G165 的自动续跑把旧任务重新排队，导致测试实际验证的是“自动续跑”而不是“中断投影”。

## 3. 普通写权限档

G270 的 56 项另外在 `--agent-write`（不带 `--agent-allow-danger`）跑了一遍，结果 **56 / 0**。审批拒绝、超时、取消、路径逃逸、批量冲突、目录写失败和并行派工在普通写权限档下都成立；`agent.team` 和 `workspace.batch` 都是 `T2`，不需要危险档。证据见 [g270-write.txt](evidence/g270/g270-write.txt)。

静态检查：`tools/check.py` OK，122 tools / 23 岗位 / 194 Python 文件。

## 4. 仍未覆盖

- **真实磁盘 I/O 故障**：没有注入磁盘满、权限拒绝、设备掉线；当前批量失败只覆盖校验冲突和顺序执行，不是事务回滚。
- **嵌套取消级联**：本轮验证了嵌套超时，没有在孙代理运行中取消父代理并核对整棵树。
- **真窗口和 UI 审批按钮**：G271 用 headless 探针；普通权限档也只验证了 headless。
- **真实模型**：模型仍是 mock；`agent.wait` 的非阻塞语义对真实模型的步数消耗需要单独评估。

## 5. 文件

| 文件 | 作用 |
| --- | --- |
| `tests/g271_nested_edge.py` | 嵌套超时 + 强杀恢复驱动；mock SSE、进程 `kill()`、重启校验 |
| `tests/fixtures/g271-nested-edge/project.godot` | 最小工程，注册 `G271Probe` |
| `tests/fixtures/g271-nested-edge/.agent/team_policy.json` | `orchestrator` / `godot` 两个角色 |
| `tests/fixtures/g271-nested-edge/addons/g271_probe/plugin.gd` | 探针：嵌套派工、超时回读、hold/report 两阶段 |

证据：[nested.txt](evidence/g271/nested.txt)、[crash-hold.txt](evidence/g271/crash-hold.txt)、[crash-report.txt](evidence/g271/crash-report.txt)
