# G138：LLM 每分钟请求上限

## 问题

外部桥的配额只管 JSON-RPC 请求，不管模型请求。一个自动续跑/计划循环的会话可以在 60 秒内打出几十次 `/chat/completions`；多会话并行时更没有任何单会话刹车。网关限流或计费暴涨时，用户只能取消整轮。

## 改动

### 配置

`LlmConfig` 新增 `max_requests_per_minute`：

- 范围 0–120，默认 0（不限）；
- `llm_describe()` 和 `llm_state()` 回传；
- 修改该值时清空当前窗口计数，避免刚调小就被旧计数卡住。

### 计数

- 每个 `LlmAgent` 一条固定 60 秒窗口：`rate_window_start_ms` + `rate_window_count`；
- 窗口从第一次允许的请求开始计时，超过 60 秒自动重置；
- 允许请求前检查 `count >= limit`，超限直接返回，不发起 HTTP；
- 被拒绝的请求不增加计数；
- 工具结果后的续跑、G137 的降级重试都算一次请求。

超限时：

```text
phase = failed
status = rate_limited
last_error = "LLM request rate limit reached"
retry_after_ms = 60000 - 已过时间
```

`ui_command ask` 返回 `ok=false, code="rate_limited"`；`llm_state.rate_limit_remaining` 为 0。

### Workbench / 持久化

- 设置弹窗新增 `LLMMaxRequests`（SpinBox，0–120），放在图片预算下方；
- 保存时写入 `llm_configure(options.max_requests_per_minute)` 和 `EditorSettings` 的 `agent/llm/max_requests_per_minute`；
- `AgentHost::_load_llm_settings()` 启动恢复；
- 设置弹窗高度 680→720。

## 验证

### 后端限流（G7 扩测）

mock LLM 记录每个请求体：

1. 配置 `max_requests_per_minute=2`；
2. 连续两轮 `ask` 均 `done`，mock 收到 2 个请求；
3. 第三轮 `ask` 返回 `ok=false`，`phase=failed`、`status=rate_limited`、`last_error` 含 `rate limit`、`rate_limit_remaining=0`；
4. mock 请求数仍为 2（被拒绝的请求没有发出去）。

结果：

```text
G138_RATE_LIMIT=PASS
G7_EXTERNAL=PASS
G7_RESULT=PASS
```

### Workbench 设置（G131 扩测）

G131 fixture 断言 `LLMMaxRequests` 存在、初始值 3；改成 5 保存后，`llm_describe().max_requests_per_minute`、`EditorSettings` 和重新打开后的控件值一致。

`G131_RESULT=PASS`（含 `rate_control/initial/saved/persisted/reopened` 五个新 marker）。

回归：G5 LLM mock、G6 Workbench 均 PASS。

构建：`EXIT=0`，168.51s（`g138-build-1.log`，`INFO: Time elapsed: 00:02:32.83`）。

`tools/check.py`：117 tools / 12 capabilities / 142 Python files，OK。

## 边界

- 限流是**每个会话**（每个 `LlmAgent`）的，不是进程全局；多会话并行仍可能同时打满网关。
- 固定窗口，不是滑动窗口/token bucket；窗口边界附近仍可能出现 2 倍瞬时请求。
- 计数包括工具结果续跑和降级重试；一次 `ask` 可能不止消耗 1 个额度。
- 不做自动等待/排队；超限后由用户或外部 UI 在 `retry_after_ms` 后重试。
- `rate_limit_remaining` 是读取时按当前时间估算的展示值；不在后台定时刷新。
- 不替代外部桥 `--agent-external-quota-*`：后者限制 JSON-RPC 请求，本项限制模型请求。
