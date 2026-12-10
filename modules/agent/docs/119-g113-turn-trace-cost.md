# G113：逐轮 trace 与成本

## 目标

G107 的 `agent/stats` 只给累计 token 和当前状态，无法回答“第几轮慢、哪一轮调了工具、这次大概花了多少钱”。G113 在每个 `LlmAgent` 内记录**本轮提问**的逐请求轨迹，并按配置单价估算成本：

- `llm_state.trace` / `ui_state.llm.trace` 给 UI；
- `llm_state.cost` / `ui_state.llm.cost` 给汇总；
- `agent/stats.llm.trace/cost/tool_preferences` 给外部只读面板；
- Workbench Activity 顶部显示逐轮轨迹和成本。

这是**估算**，不是账单：只有模型返回 `usage` 时才有 token，价格由配置提供。

## 契约

### 配置

`LlmConfig` 新增：

| 字段 | 默认 | 范围 | 含义 |
| --- | --- | --- | --- |
| `input_usd_per_mtok` | `0.0` | 0..100000 | 每百万输入 token 的美元价 |
| `output_usd_per_mtok` | `0.0` | 0..100000 | 每百万输出 token 的美元价 |

`llm_configure` / `ui_command.configure` 可直接传这两个字段；`describe()` 回显。

### `state().trace`

数组，每个请求一条：

```json
{
  "round": 1,
  "model": "gpt-4o",
  "started_ms": 12345,
  "prompt_tokens": 20,
  "completion_tokens": 5,
  "total_tokens": 25,
  "tool_calls": 1,
  "status": "tools",
  "finish_reason": "tool_calls",
  "latency_ms": 18,
  "cost_usd": 0.00003
}
```

`status`：

| 值 | 含义 |
| --- | --- |
| `streaming` | 请求进行中 |
| `tools` | 本轮结束且有工具调用，接下来执行工具 |
| `done` | 最终回答完成 |
| `failed` | 网络/流式失败 |
| `cancelled` | 用户取消 |

`round` 是 `step_count + 1`；工具轮结束后下一轮会递增。重试时如果上一条 `streaming` 还没有任何 token，会复用该条并刷新 `started_ms`，避免同一轮留下两条空记录；已经产生 token 的失败记录保留，便于看到失败成本。

### `state().cost`

```json
{
  "prompt_tokens": 20,
  "completion_tokens": 5,
  "total_tokens": 25,
  "cost_usd": 0.00003,
  "priced": true,
  "input_usd_per_mtok": 1.0,
  "output_usd_per_mtok": 2.0
}
```

- `priced` 只要任一单价 >0 即为 true；
- 单价为 0 时 `cost_usd=0`，但仍返回 token 汇总；
- `cost_usd` 按每轮 `prompt_tokens * input + completion_tokens * output` 累加，单位美元。

### 清空

- `ask()` 开始时清空上一轮 `turn_trace`；
- `_clear_state()`（reset/load_messages）清空；
- 取消只给当前 trace 标 `cancelled`，不删除已发生的记录。

## 实现

- `engine/modules/agent/llm/llm_protocol.h/.cpp`：两个价格字段与 `describe()`。
- `engine/modules/agent/llm/llm_agent.h/.cpp`
  - `turn_trace`、`request_started_ms`；
  - `_trace_begin()`、`_trace_finish()`、`_cost_summary()`；
  - `_start_request()` 开始一条；
  - `_finish_stream()` 标 `tools`/`done` 并写 `tool_calls`；
  - `poll()` 收到 usage 时累加到 trace 条目；
  - `poll()` 失败、`cancel()` 分别标 `failed`/`cancelled`；
  - `state()` 输出 `trace`、`cost`。
- `engine/modules/agent/ui/agent_dock.cpp`：Activity 顶部显示 `逐轮轨迹 · N 轮 · token 输入/输出 · 成本 $...`，每轮一行；刷新签名加入 `trace`、`cost`。
- `engine/modules/agent/external/external_server.cpp`：`agent/stats.llm` 白名单加入 `trace`、`cost`、`tool_preferences`。
- `tests/fixtures/g73-project/addons/g73_probe/plugin.gd` + `tests/g73_chat.py`：mock 返回 20/5 token，单价 1.0/2.0 USD per Mtok，断言最后一轮 `total_tokens=25`、`cost_usd=0.00003`、`priced=true`。
- `tests/fixtures/g6-project/addons/g6_probe/plugin.gd` + `tests/g6_workbench.py`：`activity_trace` 断言 Activity 顶部出现“逐轮轨迹”。

## 验证

G73 phase one（真编辑器 + mock SSE）：

```text
G73_RESULT=PASS
57 PASS / 0 FAIL

G73_PASS=trace_rounds
G73_PASS=trace_status
G73_PASS=trace_tokens
G73_PASS=cost_priced
G73_PASS=cost_value
```

G6：

```text
G6_RESULT=PASS
57 PASS / 0 FAIL
G6_PASS=activity_trace
```

`agent/stats` 的 `trace/cost` 由 G7 回归 PASS 覆盖。日志：`docs/evidence/g113/g73-phase-one.log`、`docs/evidence/g111/g6-workbench.log`。

## 边界

- 只有 SSE 的 `usage` 块带 token；网关不返回 usage 时 trace 的 token/cost 为 0，`priced` 仍按单价显示 true。不要把 0 当成“免费”。
- 价格是用户配置的**估算单价**，没有缓存折扣、批量折扣、阶梯价或币种换算；不是账单核对。
- `latency_ms` 是墙钟毫秒，包含等待网络/流式解析；不是首 token 延迟。工具执行时间不在 `latency_ms` 里，在 Activity 的工具行。
- G113 不做限流、预算上限、超预算中止；这些属于后续成本控制。
- trace 只在当前一轮内保留，下一次 `ask()` 会清空；需要跨轮历史时应由外部轮询 `state()` 存档。
- `agent/stats.llm.trace` 直接带 `model` 字段，但不会带 endpoint、api_key 或请求正文。
