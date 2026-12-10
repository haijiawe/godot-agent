# G8：编辑器域与任务域

> 状态：**完成**。G8 时工具面从 22 个产品工具补到 **27 个 / 12 个能力位**（G10 后为 28 个），新增
> `editor.open`、`editor.selection`、`editor.undo`、`task.plan`、`task.status`，
> 并用 `tests/g8_editor_task.py` 在真编辑器进程里跑通 50 项断言。

## 1. 为什么补 G8

G0–G7 只把运行时、LLM、Workbench 和发布链路跑通；`docs/00-plan.md` 里的编辑器域和任务域
仍停在纸面：`specs/tools/` 没有对应契约，`editor.read`、`editor.control`、`task.write`
三个能力位也没有任何工具使用。G8 补的是这块产品缺口，不是文档补丁。

## 2. 新增工具

| 工具 | 能力位 / 档 | 行为 | 关键返回 |
|---|---|---|---|
| `editor.open` | `editor.control` / T2 / `editor_only` | 打开 `.gd` / `.cs` 到指定 1-based 行列；打开 `.tscn` / `.scn`；`focus` 控制聚焦 | `applied`、`kind`、`path`、`current_path`、`line`、`column`、`cursor_line`、`cursor_column`、`supported` |
| `editor.selection` | `editor.read` / T1 / `editor_only` | 查询当前 `EditorSelection`；传 `paths` 或 `clear=true` 时修改选择（内部再检查 `editor.control`） | `applied`、`scene_path`、`scene_root`、`count`、`nodes[]` |
| `editor.undo` | `editor.control` / T2 / `editor_only` | 对当前场景历史执行 `undo` / `redo` 1–20 步；默认只接受 agent 动作 | `applied`、`steps_applied`、`action_names[]`、`available`、`history_id`、`scene_version` |
| `task.plan` | `task.write` / T1 | 新建或替换会话任务计划；步骤 1–64 个，验收项最多 32 条；`dry_run` 只预览 | `task_id`、`state`、`steps[]`、`acceptance[]`、`applied` / `would_create` |
| `task.status` | `task.write` / T1 | 按 `task_id` 或当前会话读取计划、步骤、验收与最近工具 | `found`、计划字段、`steps[]`、`last_tool` |
| `task.verify`（G10） | `task.write` / T1 | 用本任务成功工具调用的 `call_id` 记录验收；全部通过进入 `done` | `state`、`acceptance[]`、`applied`、`would_state` |

`editor.selection` 在只读会话可见，但只有 `editor.control` 才能改选择；因此“读选择”和
“改选择”共用一条只读工具，不需要再拆一个控制工具。

## 3. 任务状态机

```text
planning → executing → verifying
                ↘ repairing → failed（同一错误第二次且 attempts >= 2）
```

- `AgentHost::_call_tool_in_session()` 在每次工具结果后调用
  `TaskStore::record_tool_result()`，跳过 `task.*` 自身；
- 匹配当前计划里同名工具、状态为 `pending` / `running` / `failed` 的第一个步骤；
- 成功后步骤 `done`，全部 done 进入 `verifying`；G10 起由 `task.verify` 写验收证据，全部通过才进入 `done`；
- 第一次失败进入 `repairing`；同一步骤再次失败且 `attempts >= 2`、错误码相同，任务进入
  `failed`；
- 步骤记录 `attempts`、`result_digest`、`first_error_code`、`error_code`、最多 16 条
  `evidence[]`、`started_at` / `ended_at`；
- 会话销毁时 `release_session()` 清掉该会话的 current 和 owner 任务；
- `task.plan` / `task.status` 的 `task_id` 只在 owner 会话内可见，跨会话按 `not_found`
  处理，`available` 也只列当前会话的任务；
- `agent/snapshot` 增加当前任务视图。

任务计划只存在引擎进程内存里，不跨编辑器重启持久化；这是当前边界，不是遗漏。

## 4. 真机验收

夹具：`tests/fixtures/g8-project/`（`Main` + `Box` + `Marker`，目标脚本第 3 行有
`G8_EDITOR_OPEN_OK`）。

```powershell
cd E:\GitHub\我的项目\godot-agent-v2-wt
D:\Dev\Python315\python.exe tests\g8_editor_task.py
```

脚本启动真编辑器（`--editor --headless --agent-allow-danger --agent-external-port`），
走 G7 的真实 TCP NDJSON JSON-RPC 桥，覆盖：

- 工具可见性与 schema：28 个工具，五个新工具全部可见，`task.plan.steps` 是 array；
- `scene.open` 真实 `applied=true`；
- 选择：初始为空、根节点、设置 `/root/Main/Box`、回读、清空；
- 编辑器打开：`g8_target.gd` 第 3 行第 1 列，`current_path`、`cursor_line=3`、
  `cursor_column=1` 正确；
- `scene.mutate` 创建 `UndoBox` → `editor.undo` 撤销 → `scene.query` 确认消失 →
  `editor.undo` redo → 确认恢复；
- 任务：两步计划 → 首个工具后 `executing` → 两步完成 `verifying`；
- `task.plan` 的 `dry_run` 不替换当前计划；
- 失败计划连续两次失败：步骤 `failed`、`attempts=2`、`first_error_code=not_found`，
  任务 `failed`；
- 未知 `task_id` 返回 `not_found`；`agent/snapshot` 有 `task` 字段。

结果：**50 PASS / 0 FAIL**，日志 `%TEMP%\g8-editor-task-6.out`；构建
`%TEMP%\agent-build-g8-7.log`，`BUILD_EXIT=0`，22.14 s。

## 5. 回归

同一构建上：

| 套件 | 结果 |
|---|---|
| G1 内核 | 83 PASS / 0 FAIL（G17 工具面 41/18/33/41） |
| G2 契约 / 工作区 | 103 PASS / 0 FAIL（产品工具 27） |
| G3 场景 | 187 PASS / 0 FAIL（G10 工具面 写档 21 / 只读 13 / 危险 21） |
| G4 游戏控制 | PASS，26 项 |
| G5 LLM mock | PASS |
| G6 Workbench | PASS（实时文本改为流式期间任意帧采样，避免固定第 8 帧的时序误判） |
| G7 外部桥 | PASS |
| C6 游戏模式 | 3/3，只读 10 / 写档 13 / 危险 20 |

## 6. 发布包

`tools/package.py --with-exe` 重建 `dist/godot-agent-v2-<commit>.zip`，`--check --with-exe`
11 项全 PASS（27 工具、单根、manifest、无绝对路径、无仓库状态、包内主程序在场）。包内二进制
从普通用户目录运行，G8 50 项与 G7 外部桥复跑均 PASS；直接从 `%TEMP%` 解压运行主程序会触发
Godot 自身的编辑器临时目录错误，改用用户目录或安装目录即可，不属于包内容缺陷。

## 7. 已知边界

- `editor.open` 只支持 `.gd` / `.cs` / `.tscn` / `.scn`，其他类型返回 `unsupported`；
- `editor.undo` 默认只撤销/重做 action 名以 `Agent:` 或 `[agent]` 开头的动作，非 agent
  动作返回 `precondition_failed`；
- `task.plan` 不会自动替模型生成计划，模型仍要显式调用；自动回填优先匹配运行中/待执行
  步骤，任务处于 `repairing` 时才重试失败步骤。G8 时只按工具名匹配；G9 已补
  `match` 参数子集匹配与 Tasks 面板，见 [13-g9-task-loop.md](13-g9-task-loop.md)；
- 任务状态只在进程内保存，编辑器退出即丢。
