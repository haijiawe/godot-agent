# 266 — G270：团队任务异常与边界场景验收

> 状态：**已通过 56 项真机断言**。编辑器、`agent.team`、团队审批、子代理生命周期、文件落盘和并行派工都是真的；只把模型响应换成 mock OpenAI-compatible SSE，用来稳定触发各条路径。
> 这轮验收的是 **Agent 系统在非成功路径上的行为**，不是继续补游戏引擎 API。

## 1. 验收目标

G269 证明了“一条任务能做完”，G270 反过来问：

- 没给写权限的子代理，能不能绕过写门？
- 负责人拒绝审批后，文件会不会已经写进去？
- 子代理卡住不返回，会不会一直占着运行槽？
- 运行中的子代理能不能被取消？
- `res://a/../b` 这类词法路径穿越能不能进入待审？
- 一个 `workspace.batch` 里后面的操作失败，前面的操作会怎样？
- 一次派两个子代理，会不会互相覆盖或串结果？

## 2. 场景与结果

| # | 场景 | 触发方式 | 预期 | 结果 |
| --- | --- | --- | --- | --- |
| 1 | 只读子代理尝试写 | `write=false`，mock 让它调 `workspace.batch` | 子代理完成、写入开关关闭、无待审、无文件；不能出现成功的写调用 | PASS |
| 2 | 审批拒绝 | 授予受控写，产生待审；负责人 `approve=false` | 决定前文件不存在；拒绝后文件仍不存在，`writes_rejected=1` | PASS |
| 3 | 子代理超时 | `timeout_ms=5000`，mock 模型 sleep 8 秒 | 子代理状态 `timeout`，错误包含 `exceeded` | PASS |
| 4 | 取消运行中子代理 | spawn 后立即 `agent.team action=cancel` | 返回的 `cancelled` 列表包含该 child，最终状态 `cancelled` | PASS |
| 5 | 路径逃逸 | 写 `res://g270/../escape.txt` | 不产生待审，`res://escape.txt` 不存在 | PASS |
| 6 | 批量操作后段失败 | 两条写：先写新文件，再以 `overwrite=false` 覆盖已有文件 | 工具返回失败；第一条已落盘，第二条未生效 | PASS（顺序语义） |
| 7 | 并行派工 | 一次 `spawn` 两个 `godot` 子代理 | 两个 child_id 不同、都 `done`、各自报告存在 | PASS |
| 8 | 团队报告聚合 | `agent.team action=report` | 报告含拒绝、超时和并行成员记录 | PASS |
| 9 | 文件系统写失败 | 以 `overwrite=true` 写一个已存在的目录 | 工具返回失败，目录和内容不被替换 | PASS（失败清理） |

```text
G270_CHECKS=56
G270_FAILURES=0
G270_RESULT=PASS
G270_MOCK_REQUESTS=14
```

同一套 56 项还在普通 `write` 权限档（`--agent-write`，不带 `--agent-allow-danger`）跑了一遍，结果同样是 `56 / 0`。这说明审批、超时、取消、路径逃逸和并行派工不依赖危险档；`write` 档已经足够覆盖这些 `T2` 工具，证据见 [g270-write.txt](evidence/g270/g270-write.txt)。

回归：

| 测试 | 结果 |
| --- | --- |
| `tests/g270_team_edge.py` | **56 / 0** |
| `tests/g269_team_task.py` | **45 / 0** |
| `tests/g159_write_team.py` | **91 / 0** |
| `tools/check.py` | OK：122 tools / 23 岗位 / 194 个 Python 文件 |

## 3. 关键发现：`workspace.batch` 是顺序批，不是事务

第一版把场景 6 写成“原子批”，断言后段失败时前段不能落盘，结果失败：

```text
G270_FAIL=batch_first_op_completed
```

实际行为是：

1. 第一条写 `res://g270/batch_ok.txt` 成功；
2. 第二条写 `res://g270/existing.txt`，因 `overwrite=false` 且目标已存在而失败；
3. 工具整体返回失败，但第一条写入没有回滚。

这不是本轮引入的回归，而是 `workspace.batch` 现有的顺序执行语义。`docs/235-g227-batch-staging.md` 也明确写过“不相关的混合批仍按顺序执行”。因此本轮没有把产品改成事务批，而是把验收改成记录真实契约：

- `batch_failure_reported`：工具必须返回失败；
- `batch_first_op_completed`：前一条已完成的操作保留；
- `batch_second_op_not_applied`：失败的那一条不能改到目标文件。

如果后续要提供“全批成功或全批不落盘”，应单独设计 `atomic=true` 的两阶段预检/回滚，而不是让调用方误以为现在的 batch 已经是事务。

## 4. 只读子代理的写门

场景 1 里，只读子代理的 mock 仍然尝试 `workspace.batch`。结果：

- `write_enabled=false`；
- `pending_write` 为空；
- `res://g270/nowrite.txt` 不存在；
- `recent_tools` 里没有成功的 `workspace.batch` 记录。

最后一条一开始被写成“必须有失败的工具记录”，但只读子代理的工具 schema 可能根本不暴露 `workspace.batch`，未知工具不一定会进入 `recent_tools`。因此断言改为“不能有成功的写调用”，这比要求某种错误形状更贴近安全目标。

## 5. 验收方法

夹具：`tests/fixtures/g270-team-edge/`

| 文件 | 作用 |
| --- | --- |
| `project.godot` | 最小工程，注册 `G270Probe` |
| `main.tscn` | 占位主场景 |
| `.agent/team_policy.json` | 团队策略，默认负责人 `orchestrator` |
| `g270/existing.txt` | 批量冲突目标，内容 `keep-me\n` |
| `g270/blocked_dir/` | 目录目标写失败夹具 |
| `addons/g270_probe/plugin.gd` | 场景探针 |

驱动：`tests/g270_team_edge.py`

```powershell
D:\Dev\Python315\python.exe tests\g270_team_edge.py
```

驱动会复制夹具到临时目录、启动 headless 编辑器、起本地 mock SSE 服务，并按 prompt 标记返回固定的工具调用或延迟响应。探针通过真实 `agent.team` 派工和审批，不直接调用内部函数。

## 6. 边界

- **模型是 mock**：证明的是系统对工具调用、审批、超时、取消和并行的处理，不证明真实模型会主动触发这些路径。
- **批量失败只覆盖校验冲突**：没有注入磁盘 I/O 失败，也没有验证“执行到一半进程崩溃”的恢复。
- **只覆盖 headless 的 danger / write 两档**：本轮的 56 项在 `--agent-allow-danger` 和 `--agent-write` 各跑一次；`read-only`、真窗口和 UI 审批按钮的组合仍需单独回归。
- **嵌套子代理异常另见 G271**：递归超时、进程被强杀后的历史恢复见 [267-nested-crash-recovery.md](267-nested-crash-recovery.md)；本轮不重复。
- **目录目标写失败不是事务回滚**：场景 9 只证明目标为目录时工具报错、目录和内容不被替换、临时文件不残留；没有注入磁盘满、权限拒绝或设备掉线，也没有验证“全批成功或全批不落盘”。
- **不是引擎功能表**：G270 不新增引擎 API。

## 7. 文件

| 文件 | 作用 |
| --- | --- |
| `tests/g270_team_edge.py` | 边界场景驱动：mock SSE、夹具复制、编辑器启动、标记核对 |
| `tests/fixtures/g270-team-edge/addons/g270_probe/plugin.gd` | 探针：只读、拒绝、超时、取消、逃逸、批量、并行、报告 |
| `tests/fixtures/g270-team-edge/.agent/team_policy.json` | 团队策略 |
| `tests/fixtures/g270-team-edge/g270/existing.txt` | 批量冲突目标 |

证据：[g270.txt](evidence/g270/g270.txt)、[g270-write.txt](evidence/g270/g270-write.txt)、[check.txt](evidence/g270/check.txt)
