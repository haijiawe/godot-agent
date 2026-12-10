# G126 计划修复轮与预算停止（含 Workbench 可见停止原因）

> 状态：**完成（本机真机验收）**。G74 只验证了计划-执行-验证 happy path；本里程碑补上“工具失败 → 修复提示 → 重试成功 → 验收通过”和“连续验收失败 → 修复预算耗尽停止”两段真机证据，并让预算停止在 Workbench 里可见：聊天流出现“任务已停止”错误卡，状态栏追加停止原因。

## 1. 问题

`docs/76-agent-product-roadmap.md` 的 P0 仍写着“G74 已做计划-执行-验证 happy path；修复轮/预算停止仍待专项任务”。代码里 `PlanRunner` 已有 repair nudge 与 `max_repair_rounds`，`LlmAgent::_finish_tool_round()` 也会在 `stop_reason=repair_budget_exhausted` 时把 `phase` 置为 `done`，但：

- 没有真机证据证明失败步骤真的会重试、修复轮计数与预算停止真的生效；
- 预算耗尽只改变状态字符串，不产生 assistant 文本，`ChatPresentation::build()` 只在 `last_error` 非空时追加错误卡，因此聊天流里看不到“为什么停了”；
- Workbench 状态栏只显示 `done · step N · tools N · tokens …`，不显示 `repair_budget_exhausted`。

结果是：循环行为正确，但用户看到的是“任务突然结束”，无法区分成功完成与预算停止。

## 2. 实现

### 2.1 修复轮与预算停止的真机夹具

新增 `tests/fixtures/g126-project/` 与 `tests/g126_plan_repair.py`，用真实引擎的 LLM 循环 + 确定性 SSE mock 跑两个独立进程：

| 场景 | 模型行为 | 断言 |
|---|---|---|
| repair | `task_plan` 建一个 `workspace.apply_patch` 步骤；第一次发 `not a patch`，第二次发合法 create patch | `repair_round=1`、`nudges>=3`、`verify_prompts>=1`、任务 `done`、步骤 `attempts=2`、`first_error_code=invalid_patch`、文件内容正确 |
| budget | `task_plan` 建一个 `workspace.read` 步骤；读取成功后连续 3 次 `task.verify` 空 results | `phase=done`、`status=repair_budget_exhausted`、`plan.stop_reason` 相同、`repair_round=2`、`verify_prompts=1`、`nudges=3`、`tool_call_count=5`、任务仍 `verifying`、`acceptance_passed=0`、`plan_done=false` |

Probe 在引擎内设置 `host.chat_store_tool_preferences("", {"workspace.apply_patch": "allow"})`，让真实写工具自动批准；引擎以 `--agent-allow-danger` 启动，保证 danger/write tier 可见。测试没有伪造模型自述，所有判据都走 RPC/状态回读。

### 2.2 Workbench 可见停止原因

`engine/modules/agent/llm/chat_presentation.cpp`：

- 新增 `_terminal_status_message()`：把 `repair_budget_exhausted` 与 `max_steps` 映射成用户能读懂的停止说明；
- `ChatPresentation::build()` 在 `last_error` 卡之外，遇到这两个终止状态时追加一张 `kind="error"`、`code=<status>` 的“任务已停止”卡。预算卡文案为“计划修复轮预算已用尽，任务仍未通过验收。请检查失败项后重试。”

`engine/modules/agent/ui/agent_dock.cpp`：

- 新增 `_status_suffix()`；
- 状态栏在原有 `phase · step · tools · tokens` 后追加 ` · 已停止：修复轮预算用尽` 或 ` · 已停止：达到步数上限`。

这两处只改展示层，不改 `PlanRunner` 的修复/停止判定，也不改任务状态机。

## 3. 验收

构建（改了 `chat_presentation.cpp` 与 `agent_dock.cpp`，增量重编并链接；最后一轮只改 `max_steps` 文案）：

```text
EXIT=0  SECONDS=32.26
Compiling modules\agent\llm\chat_presentation.cpp ...
Linking Program bin\godot.windows.editor.x86_64.exe ...
Linking Program bin\godot.windows.editor.x86_64.console.exe ...
scons: done building targets.
INFO: Time elapsed: 00:00:20.09
```

`tests/g126_plan_repair.py` 真机跑两段：

```text
G126_PLAN_REPAIR=PASS
G126_PLAN_BUDGET=PASS
G126_RESULT=PASS
```

预算段新增的展示断言：

```text
G126_PASS=budget_error_card
G126_PASS=budget_error_card_text
G126_PASS=budget_status_label
G126_FAILURES=0
```

修复段关键断言：

```text
G126_PASS=repair_round
G126_PASS=repair_step_attempts
G126_PASS=repair_first_error
G126_PASS=repair_file_content
G126_FAILURES=0
```

真实模型补充（本机 Magpie，`http://127.0.0.1:3425/v1`，`auto/deepseek-v4.1-flash`，headless）：

```text
REAL_RESULT=PASS
REAL_FAILURES=0
```

六个场景全部通过：读文件、搜唯一串、查场景树、建节点并撤销、3D gizmo 旋转并撤销、一次 mutation 建两个节点并撤销。旋转场景出现 `status=max_steps` 且最终文本为空（模型用了 2 次工具调用后没有收尾），但探针独立核对了旋转角与撤销恢复，说明 **`max_steps` 不等于操作失败**；因此停止卡文案写“对话已停止，请检查当前结果”，不断言任务失败。

回归（同一最终二进制）：

| 检查 | 结果 |
|---|---|
| G74 计划 happy path（仍断言 `no_repair`） | PASS |
| G75 Workbench 卡片 | PASS |
| G6 Workbench headless | PASS |
| `tools/check.py` | 117 tools / 12 capabilities / 134 Python files，OK |

日志：`docs/evidence/g126/`。

## 4. 边界

- 修复轮仍由 `PlanRunner` 的 nudge 驱动，模型必须自己发下一次工具调用；没有自动重放失败工具。
- `max_repair_rounds` 上限 12；预算耗尽后任务停在 `verifying`，不会自动回滚已写文件，也不会自动重建计划。
- 停止卡只覆盖 `repair_budget_exhausted` 与 `max_steps`；网络错误、确认过期、用户取消仍走既有 `last_error`/状态路径。
- `max_steps` 既可能是“没做完”，也可能是“工具已做成但没写收尾文本”；停止卡只提示检查当前结果，不把它当失败。真实模型旋转场景就是后一种。
- 状态栏与停止卡是展示层，不是新的 API；外部客户端仍读 `llm_state.status` 与 `plan.stop_reason`。
- 测试用 mock SSE，不验证真实模型在收到 repair nudge 后一定改对 patch；真实模型行为仍由 `tests/integration/llm_e2e.py` 覆盖。
- `tool_call_count` 包含 `task.plan` 本身，预算场景为 5（plan + read + 3 次 verify）。
