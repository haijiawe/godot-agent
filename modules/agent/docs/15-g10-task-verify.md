# 15 · G10：任务验收闭环

> 状态：**已实现并验收，52 PASS / 0 FAIL**。新增第 28 个产品工具 `task.verify`，工具面从 27 变为 28；`task.plan/status` 仍为 2 个，任务域共 3 个。
> G9 的边界是“任务能到 `verifying`，但永远到不了 `done`”；G10 只补这一条，不扩任务域。

## 1. 为什么需要 `task.verify`

G8/G9 的工具结果只能证明“步骤执行过”，不能证明“验收项真的成立”。此前的 `acceptance[].passed` 永远是 `false`，任务状态机也没有 `verifying → done` 的路径。让模型在文本里自称“已完成”不可审计，也不能被 UI 或外部客户端独立核对。

`task.verify` 把“验收”变成一个显式动作：

- 模型必须指明验收项下标；
- `passed=true` 必须引用**本任务步骤里已经成功执行过的工具调用 `call_id`**；
- 证据只能来自 `TaskStore` 已记录的 `steps[].evidence`，不能由模型自报；
- 全部验收项通过后，任务才从 `verifying` 进入 `done`；
- `dry_run` 只预演结果，不写状态。

## 2. 工具契约

```text
task.verify
  capability: task.write   tier: T1   dry_run: true
  args:
    task_id?: string      省略时用当前会话最近一次计划
    results: [{
      index: int          0-based，对应 task.status 的 acceptance 下标
      passed: bool
      evidence_call_ids?: string[]    passed=true 时必填，1..16 个
      note?: string                   最多 512 字符
    }]                    1..32 项；无验收项的计划可传 []
```

### 2.1 证据规则

- `passed=true` 时，`evidence_call_ids` 必须非空；
- 每个 `call_id` 必须能在当前任务某个步骤的 `evidence[]` 中找到，且该条 `ok=true`；
- 找不到时返回 `precondition_failed`，`data.call_id` 指向第一个无效 id；
- `passed=false` 可以不带证据，用于记录“验收失败、任务仍需修复”；
- 证据写入 `acceptance[].evidence[]`，同时写 `verified_at` 和可选 `note`。

### 2.2 状态与错误

| 场景 | 结果 |
|---|---|
| 任务不在 `verifying` | `precondition_failed`，`expected="verifying"` |
| `results` 缺失/不是数组 | `invalid_params`，`param="results"` |
| 有验收项但 `results=[]` | `invalid_params` |
| 无验收项且 `results=[]` | 允许，任务直接进入 `done` |
| `index` 越界/重复/非整数 | `invalid_params`，`param="index"` |
| `passed` 不是 bool | `invalid_params`，`param="passed"` |
| `passed=true` 但无证据 | `invalid_params`，`param="evidence_call_ids"` |
| 证据不是本任务的成功调用 | `precondition_failed`，附 `call_id` |
| 全部验收通过 | `state="done"`，`status="completed"` |
| 仍有未通过项 | `state="verifying"`，`status="verified"` |
| 任务已 `done` 再验收 | `precondition_failed`，不重复改状态 |

`dry_run` 返回 `applied=false`、`would_state`、`acceptance_passed`；不会修改任务，也不会写 `verified_at`。

## 3. 实现位置

| 文件 | 改动 |
|---|---|
| `engine/modules/agent/core/task_store.h/.cpp` | 新增 `verify()`；从步骤证据建成功调用索引；校验下标/证据；写验收结果；全部通过转 `done` |
| `engine/modules/agent/task/task_tools.h/.cpp` | 新增 `tool_task_verify()`，转到 `TaskStore::verify()` |
| `specs/tools/task.toml` | 新增 `task.verify` 契约（`results` 为 array，深层的 index/passed/evidence 由运行时校验） |
| `engine/modules/agent/register_tools.cpp` | 生成物，28 工具 |
| `tests/g10_task_verify.py` + `tests/fixtures/g10-project/` | 真机探针：计划、执行、dry-run、证据校验、失败验收、done、无验收项 |

没有新增能力位：`task.verify` 复用 `task.write`。`task.plan/status/verify` 都不进场景撤销栈，也不触发确认门。

## 4. 真机验收

命令：

```powershell
python tests/g10_task_verify.py --exe D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe
```

覆盖：

- `task.verify` 在计划未执行时被拒绝，计划不被修改；
- 读取 `project.godot` 后任务 `verifying`，步骤证据里有 `call-*`；
- 缺 `results`、空 `results`、越界/重复下标、无证据、伪造证据、错误类型全部按上表拒绝；
- 合法 `dry_run` 返回 `would_state=verifying`、`acceptance_passed=1`，真实任务仍为 0/2；
- 第一条验收通过后仍为 `verifying`，1/2；第二条通过后 `done`，2/2；
- `acceptance[].evidence[0].call_id` 能回读到步骤里的真实调用；
- Tasks 面板从 `verifying 0/2` → `1/2` → `done 2/2`；
- `done` 后再次验收返回 `precondition_failed`；
- `passed=false` 不会把任务误判为完成；后续补证据可通过；
- 无验收项的计划执行完可用 `results=[]` 进入 `done`。

结果：**52 PASS / 0 FAIL**，日志 `%TEMP%\g10-task-verify-h0304ao4\g10.log`。
构建：`%TEMP%\agent-build-g10-3.log`，`BUILD_EXIT=0`，21.34 s（增量）。

## 5. 同构建回归

| 套件 | 结果 |
|---|---|
| G1 | 83 PASS |
| G2 | 103 PASS |
| G3 | 187 PASS |
| G3b | 102 PASS |
| G4 | 26 PASS |
| G6 | 26 PASS |
| G7 | PASS（10 组） |
| G8 | 50 PASS |
| G9 | 43 PASS |
| C6 | 3/3（只读 10 / 写档 13 / 危险 20） |

G1/G2/G3/C6 的数量断言随工具面更新：G1 `36/16/28/36`、G2 34、G3 `27/16/27`、C6 `10/13/20`；G8 的 `>=28` 通过。

## 6. 已知边界

- 任务仍只在进程内存，编辑器退出即丢；G10 没有做跨重启持久化。
- 证据只认“本任务步骤里成功执行过的工具调用”；不引用步骤的独立调用（例如临时诊断）不能作为验收证据。
- `note` 只记录，不校验内容；`passed=false` 不需要反证。
- `done` 不是终态锁：再次 `task.plan` 会替换计划并回到 `planning`；这是有意的“重开任务”。
- 验收通过不会自动产生 Git 检查点，也不会自动撤销；它只改任务状态。
- 任务面板仍随 Dock 30 帧节流刷新，最坏约半秒延迟。

## 7. 与 v1 的关系

v1 没有 `task.plan` / `task.status` / `TaskStore` / `acceptance`，它的 `TaskQueue` 是异步切片队列（服务资源导入和 `runtime.step`），不是模型任务计划。因此 G10 不是从 v1 移植，而是补 v2 自己状态机的缺口。v1/v2 的能力面对比见 [14-v1-v2-compare.md](14-v1-v2-compare.md)。

## 8. 发布包

- `tools/package.py --with-exe` 产出单根 zip，`--check --with-exe` **11 项 PASS**（28 工具、单根、manifest、包内 README、无绝对路径、无仓库状态、主程序在场）。
- 首次包内二进制从普通用户目录复跑：**G10 52 项 PASS、G9 43 项 PASS、G8 50 项 PASS**。
- 最终包在本文档提交后重建，manifest 的 commit 等于最终 HEAD；包内 `tests/g10_task_verify.py` 可独立复跑。
