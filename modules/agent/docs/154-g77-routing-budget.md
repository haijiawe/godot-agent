# G77：多模型路由与会话预算

## 问题

G137 只有一条 `fallback_model`：主模型失败一次后切到备用，备用再失败就结束；G113 的成本只在当前 turn 的 `trace` 里汇总，`ask()` 一开始就清空，跨轮看不到累计花费；G138 只限制每分钟请求数，不限制一轮/一个会话能花多少。

结果是产品化还剩三个洞：

1. 规划、执行、视觉需要不同模型时，只能整轮换 `model`；
2. 多网关/多模型降级只能配一个备用模型；
3. 长会话没有“花到上限就停”的硬门，成本只能事后看。

## 配置

`LlmConfig` 新增以下字段，仍全部通过 `llm_configure(options)` 设置：

| 字段 | 类型 | 说明 |
|---|---|---|
| `model_routes` | Dictionary | `plan` / `execute` / `vision` 三个可选模型名；缺省回 `model` |
| `fallback_models` | Array | 有序降级链，最多 4 个；旧的 `fallback_model` 自动追加，保持兼容 |
| `max_turn_cost_usd` | float | 单轮成本上限，0 关闭 |
| `max_session_cost_usd` | float | 本会话累计成本上限，0 关闭 |
| `max_turn_tokens` | int | 单轮 prompt+completion token 上限，0 关闭 |
| `max_session_tokens` | int | 本会话累计 token 上限，0 关闭 |

`describe()` / `describe().model_routes` / `fallback_models` 与四个预算字段都会回传；`state()` 额外回传实际 `request_model`、`fallback_used`、`cost.session_cost_usd`、`cost.session_total_tokens`、`budget_exceeded` 与剩余额度。

## 路由

- 每轮第一次请求走 `plan`（若配置），工具结果后的请求走 `execute`，带图片的请求走 `vision`；未配置的 route 回 `model`。
- `request_model` 仍表示“本次实际使用的模型”；降级选择优先于 route，保证备用模型不会在一轮中途被 route 抢回去。
- `trace` 每条记录写实际 `model` 和 `route=default|plan|execute|vision|fallback`，修正 G137 里 trace 固定写 `config.model` 的问题。
- 显式配置 `vision` route 时，`vision_mode=auto` 把它视为具备视觉能力；否则仍按 `config.model` 的能力表判断。这里不改变 `capabilities()` 的声明来源，避免把能力表变成路由表的附庸。

## 预算

- 预算在**每次发请求前**检查；达到上限时停在下一次请求之前，`phase=failed`、`status=budget_exceeded`、`last_error` 带本轮/会话的实际值与上限。
- 已收到的回答不丢弃：预算只阻止下一跳。工具轮里的工具可能已经执行，这是“软停”边界，文档明确写出。
- `ask()` 开始时把上一轮 `turn_trace` 的 token/成本折进 session 累计，再清空本轮计数；因此 session 预算跨多次提问累计，turn 预算只看当前提问。
- `cache` 命中在预算检查之前返回：命中不发 HTTP、不产生新成本，允许在预算已满时继续用缓存。
- 预算状态是**每个 `LlmAgent`/每个 chat 的内存状态**，不写入 ChatStore；重启后从 0 开始。Workbench 的会话成本预算值写入 `EditorSettings`，重启后恢复配置，但历史花费不恢复。

## Workbench

- 设置弹窗新增 `LLMSessionBudget`（会话成本预算，USD，0 不限），保存写入 `agent/llm/max_session_cost_usd`，启动时由 `_load_llm_settings()` 恢复。
- 路由表刻意不做成 Workbench 输入框：模型名不硬编码进编辑器 UI，外部编排通过 `llm_configure` 传 `model_routes`；Workbench 只暴露用户最容易理解的会话成本上限。
- `chat_presentation.cpp` 给 `budget_exceeded` 增加终止卡文案：提高预算、降低图片/步数消耗，或新建会话。

## 验证

### G7 外部入口（含既有 G136–G138）

`tests/g7_external.py` 新增三段：

1. `plan=g7-plan`、`execute=g7-exec`：第一请求模型为 `g7-plan`，工具结果后第二请求为 `g7-exec`，trace 的 `model/route` 分别为 `g7-plan/plan`、`g7-exec/execute`。
2. `fallback_models=[g7-chain-2, g7-mock]`、主模型 `g7-chain-1`：前两个模型 503，第三跳 `g7-mock` 成功；请求模型序列严格为 `["g7-chain-1","g7-chain-2","g7-mock"]`。
3. 新会话 `max_turn_tokens=10`，mock 先返回一次 `workspace_read` 工具调用（15 tokens）：工具执行后第二次模型请求被预算阻止，`phase=failed`、`status=budget_exceeded`、只发生 1 次 HTTP；随后同会话 `max_session_tokens=10` 的下一次 `ask` 在发请求前失败，session 累计为 15 tokens。另建新会话用 `input_usd_per_mtok=1`、`max_session_cost_usd=0.00001` 验证 12 prompt tokens 后第二次请求被成本预算阻止。

结果：

```text
G136_TOOL_GATE=PASS
G137_MODEL_FALLBACK=PASS
G138_RATE_LIMIT=PASS
G77_MODEL_ROUTING=PASS
G77_BUDGET_POLICY=PASS
G7_EXTERNAL=PASS
G7_RESULT=PASS
```

### Workbench 设置（G131 扩测）

G126 fixture 的设置探针新增 `LLMSessionBudget`：初始 0、改 0.25、保存后 `llm_describe().max_session_cost_usd` 与 `EditorSettings` 都是 0.25、重开设置仍是 0.25。

```text
G131_PASS=session_budget_control
G131_PASS=session_budget_initial
G131_PASS=session_budget_saved
G131_PASS=session_budget_persisted
G131_PASS=session_budget_reopened
G131_FAILURES=0
G131_RESULT=PASS
```

### 回归

| 测试 | 结果 |
|---|---|
| `tests/g145_llm_cache.py` | PASS，11 次 HTTP |
| `tests/g126_plan_repair.py` | PASS（repair + plan budget） |
| `tests/g5_llm.py` | PASS |
| `tests/g6_workbench.py` | PASS |
| `python tools/check.py` | OK（117 tools / 12 capabilities / 150 Python files） |

### 真实模型

同一套 G77 路由配置跑 `tests/real_model_e2e.py`：`model=g77-invalid-base`（故意不存在），`model_routes.plan/execute/vision` 全部指向 `auto/deepseek-v4.1-flash`。六任务 + 长时程全部 PASS，`REAL_FAILURES=0`、`REAL_RESULT=PASS`；如果任何一个请求仍使用 base 模型，网关会直接拒绝。`REAL_CONFIG` 已回读三个 route，探针只读 `REAL_MODEL_ROUTE_{PLAN,EXECUTE,VISION}`，不把模型名写进断言。

### 构建注意

本机 `D:\godot-master\godot-master\modules\agenthost` 是迁移遗留模块，它的 `register_types.cpp` 也会 `GDREGISTER_CLASS(AgentHost)`；与当前 `modules/agent` 同时启用会在启动时报 `Class 'AgentHost' already exists`，随后堆损坏。v2 构建必须带：

```powershell
module_agenthost_enabled=no
```

本次构建命令：

```powershell
cd D:\godot-master\godot-master
$env:PYTHONPATH="$env:TEMP\scons_pkg"
& D:\Dev\Python315\python.exe -c "import sys; from SCons.Script import main; sys.exit(main())" `
  platform=windows target=editor accesskit=no d3d12=no module_agenthost_enabled=no -j6
```

`BUILD_EXIT=0`，`INFO: Time elapsed: 00:01:55.04`（trace 修正后的最终构建）。

## 边界

- session 预算按 chat 内存累计，不跨进程恢复；它防的是“这一次会话花超”，不是账单级硬限额。
- 预算是事后/事前混合：看到已发生 usage 后阻止下一跳，不做请求前的 token 预估，也不会回滚已执行的工具。
- `capabilities()` 仍以 `config.model` 为主；只有显式 `vision` route 会改变自动视觉门控。若 plan/execute 模型能力差异很大，应同时设置 `capabilities` 覆盖或 `vision_mode`。
- `model_routes` / `fallback_models` 目前通过 `llm_configure` 的配置缓存生效，不写入 `EditorSettings`；Workbench 只持久化会话成本预算。
- 降级链只处理“未产生文本/工具调用”的失败；已经产生半截回答的失败仍直接失败，不拼接。
