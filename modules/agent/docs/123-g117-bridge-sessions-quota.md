# G117 外部桥：每连接会话隔离与工具调用配额

> 状态：**完成（TLS 由后续 G121 补齐）**。G115 25/0、G13 14/0、G43 15/0；构建 EXIT=0。

## 1. 之前的问题

G115 做到了“最多 8 个连接、每连接授权/订阅/游标”，但所有连接在 `tools/call` 时仍落到 `host->get_default_session_id()`，等于共享一个宿主会话；也没有请求配额，单客户端可以无限刷工具。

## 2. 本轮实现

### 2.1 每连接独立 session

- `initialize` 成功授权后调用 `AgentHost::create_bridge_session()`，在 `ConnectionState.session_id` 保存，并在结果里返回 `sessionId`。
- `tools/call` 的 session 解析顺序：
  1. 客户端显式传 `session_id`；
  2. 否则用本连接绑定的 session；
  3. 都没有才回退默认 session（兼容旧客户端）。
- 显式 `session_id` 与连接绑定不一致时返回 MCP `isError=true`，文本与 `structuredContent` 都是 `precondition_failed: session_id belongs to another client connection`，不会执行工具。
- `external/disconnect` 与 TCP 断开都会 `close_session`；`stats.isolated_sessions` 可核对当前连接持有的 session 数。
- 若断连时仍有排队的 `tools/call`/`tools/call_batch`，主线程执行前会检查连接与授权；连接已消失则直接丢弃，绝不回退默认 session。`tools/list`/`ping`/`external/stats` 等发现类请求不受此限制（兼容不 initialize 的裸诊断客户端）。

### 2.2 工具调用配额

- 每连接 60 秒滑动窗口，最多 **600 次 `tools/call` / `tools/call_batch`**。
- 超过后立即回 JSON-RPC `-32000`：`rate limit exceeded; retry after the current window`，并递增 `stats.rate_limited_requests`。
- `tools/list`、`ping`、`agent/subscribe` 不计配额：它们是发现/心跳，MCP 客户端会频繁轮询；配额只保护真正执行工具的路径。
- 600/min 的下限来自 G13 的 500 次慢客户端输出测试：配额低于 500 会把“输出背压断开”测试变成“限流拒绝”，掩盖原本要验证的路径。

## 3. 兼容性

- 旧客户端不传 `session_id` 仍可用；`initialize` 多出的 `sessionId` 是新增字段。
- 单客户端 G7/G13/G43 的既有语义不变；G13 的慢读背压与 4 MiB 入站仍通过。
- 会话隔离是“每连接一个 AgentHost session”，不是“每连接独立工作区/权限”；工作区仍由同一个引擎进程与 sandbox 管。

## 4. 未做

| 项 | 原因 |
|---|---|
| TLS | 本轮不做；G121 已补可选服务端 TLS、证书校验与半配置 fail-closed，见 [127-g121-external-tls.md](127-g121-external-tls.md) |
| 持久化配额 | 当前是进程内窗口；重启清零，符合本地桥定位 |
| 远程鉴权/多用户 | 仍是单一 token；每连接 session 不等于多用户账号体系 |

## 5. 验收

| 测试 | 结果 | 关键断言 |
|---|---|---|
| `tests/g7_external.py` | PASS | 旧客户端不传 `session_id` 仍走默认会话；标准 NDJSON 入口未回归 |
| `tests/g115_multi_client.py` | 25/0 | A/B `sessionId` 不同；B 用 A 的 session 被拒；3 个隔离 session；620 次调用触发限流且 B 不受影响；A 断开后 session 释放 |
| `tests/g13_external_robust.py` | 14/0 | 多客户端、慢读背压、8 MiB 输出上限、4 MiB 入站仍通过；`tools/list` 不被限流 |
| `tests/g43_external_events.py` | 15/0 | 订阅/事件游标/日志通知不回退 |

`docs/evidence/g117/` 保存 G7/G115/G13/G43 四份测试日志与构建记录。
