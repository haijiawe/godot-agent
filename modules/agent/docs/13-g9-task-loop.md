# G9：任务面板与参数级回填

> 状态：**完成**。G9 时工具面仍是 **27 个产品工具 / 12 个能力位**，没有新增工具（G10 后为 28 个）；G9 补的是
> 任务域的可观测性和回填准确性。真机 43 项断言 0 失败。

## 1. 为什么做

G8 的 `task.plan/status` 已经能维护计划，但有两个实际缺口：

- 计划只存在于工具返回和 `task.status` 里，Workbench 的 Chat/Activity 看不到步骤进度；
- 回填只按工具名匹配。一个计划里两次 `workspace.read` 读不同文件时，先执行第二个也会
  被记到第一个步骤上，步骤状态和证据会错位。

G9 给 Workbench 增加只读 **Tasks** Tab，并让步骤可以声明工具参数的顶层子集 `match`。

## 2. Tasks Tab

`AgentDock` 现在是五个 Tab：`Chat / Tasks / Activity / Problems / Diff`。

| 项 | 数据源 | 行为 |
|---|---|---|
| 状态行 `TaskStatus` | `get_snapshot().task` | 任务 id、状态、完成步数、验收通过数 |
| 计划正文 `TaskLog` | 同上 | 标题、步骤、`match`、尝试次数、错误码、验收项、最近工具 |

- 任务数据仍归 `TaskStore`，Dock 只是投影，不执行工具、不写任务。
- 每次 `refresh()` 把 `task` 的 JSON 串加入去重签名；Dock 仍在 30 帧节流内刷新，
  有变化才重建文本。
- 没有计划时显示“还没有任务计划”，并提示模型需要显式调用 `task.plan`。
- 验收项当前只展示 `passed`；G9 没有新增“自动判定验收”的机制，`passed` 仍由后续能力更新。

## 3. 参数级回填

`task.plan` 的每个 step 新增可选 `match`：

```json
{
  "id": "s2",
  "intent": "读取 g9_b.gd",
  "tool": "workspace.read",
  "match": {"path": "g9_b.gd"}
}
```

语义：

- `match` 必须是对象，最多 16 个键；键为非空字符串，值是期望的顶层参数值；
- 只比较 `match` 里出现的键，实际参数必须全部包含且值相等；空对象等于“不限制参数”；
- 比较复用 `args_digest()`，因此 int/float、嵌套数组/对象的规范化与确认门、审计一致；
- 回填仍按 `running → pending → failed` 的优先级扫描，但每个候选步骤先过工具名和
  `match`；`repairing` 时才允许重试 failed 步骤；
- 步骤真正命中时，把本次**实际参数**的 sha256 写入该 step 的 `args_digest`，
  结果摘要写入 `result_digest`；不再接受模型自报的 `args_digest`。

这允许模型在计划里区分同一工具的多次调用，也允许执行顺序与计划顺序不同：只要参数
明确匹配后面的步骤，后面的步骤就记在后面；没有匹配任何步骤的工具调用不推进任务。

非法 `match` 返回 `invalid_params`，`data.param="match"`，当前计划不被替换。

## 4. 改动文件

| 文件 | 改动 |
|---|---|
| `engine/modules/agent/core/task_store.h/.cpp` | `match` 校验与匹配、实际 `args_digest` 回填、`record_tool_result` 接收参数 |
| `engine/modules/agent/agent_host.cpp` | 把校验后的工具参数传给 TaskStore |
| `engine/modules/agent/ui/agent_dock.h/.cpp` | Tasks Tab、任务渲染、任务签名去重 |
| `specs/tools/task.toml` | `task.plan` 摘要说明 `match` |
| `engine/modules/agent/register_tools.cpp` | 生成物同步 |
| `tests/fixtures/g9-project/` | 真编辑器夹具与 G9 探针 |
| `tests/g9_task_loop.py` | G9 验收驱动 |
| `tests/g6_workbench.py` + G6 探针 | 五 Tab 名称与 `tabs_five` |

## 5. 验收

`tests/g9_task_loop.py` 起真编辑器（`--editor --headless --agent-allow-danger`），
GDScript 探针直接调用真实 dispatcher，并从真实 `TaskStatus` / `TaskLog` 控件回读：

| 组 | 断言 |
|---|---|
| 结构 | AgentHost、Dock、五个 Tab、TaskStatus/TaskLog、空计划提示 |
| 计划 | `task.plan` applied/state/steps/id，Tasks Tab 显示标题、match、验收 |
| 乱序匹配 | 先读 `g9_b.gd` 只完成 s2，s1/s3 仍 pending；再读 a、project 后 3/3 完成并进入 `verifying` |
| 摘要 | 命中步骤的 `args_digest` 64 位；`result_digest` 64 位 |
| 不误推进 | 计划只声明 project/a 时，读 b 不改变任何步骤，状态仍是 `planning` |
| 非法输入 | `match` 不是对象 → `invalid_params` + `param=match`，旧计划保留 |

结果：

| 项 | 值 |
|---|---|
| G9 断言 | **43 PASS / 0 FAIL** |
| G9 日志 | `%TEMP%\g9-task-loop-t4ev046a\g9.log` |
| 构建 | `%TEMP%\agent-build-g9-2.log`，`BUILD_EXIT=0`，20.78 s |
| 回归 | G1 83、G2 103、G3 187、G4 PASS、G5 PASS、G6 PASS、G7 PASS、G8 50、C6 3/3 |
| 发布包 | 提交后 `tools/package.py --with-exe` 生成 `dist/godot-agent-v2-<commit>.zip`；`--check --with-exe` 11 项 PASS；包内二进制复跑 G9 43 项、G8 50 项与 G7 PASS |

## 6. 已知边界

- 任务仍是进程内存状态，编辑器退出即丢；G9 没有做跨重启持久化。
- `match` 只比较顶层参数；不做数组包含、正则、路径归一化或嵌套键路径。
- 同一工具、同一 `match` 的多个 pending 步骤仍按计划顺序命中第一个。
- `match` 是模型显式声明的约束；模型不写 `match` 时仍退化为“同工具名第一个可尝试步骤”。
- Tasks Tab 每 30 帧随 Dock 刷新，最坏约半秒延迟；不单独为任务建立高频刷新通道。
- 验收项不会因为步骤全部完成自动置 `passed`；G10 已补显式 `task.verify`，见 [15-g10-task-verify.md](15-g10-task-verify.md)。
