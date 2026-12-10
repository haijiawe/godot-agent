# G123 外部桥持久化配额

> 状态：**完成（本机真机验收）**。G125 已把保存改成 `.tmp` + rename、启动可恢复 `.tmp`，并对损坏账本 fail-closed，见 [131-g125-quota-durability.md](131-g125-quota-durability.md)。外部桥新增可选的按 token 持久化固定窗口配额；进程重启后继续累计，窗口过期自动重置。未配置 `--agent-external-quota-file` 时保持 G117 的每连接 600/min 行为。

## 1. 问题

G117 的配额是每连接、进程内计数：断开重连或重启引擎就清零。对本地长驻进程够用，但对外部编排方来说，客户端可以用“重连/重启”绕过限额；也不能按 API token 做跨进程预算。

## 2. 实现

### 2.1 开关与参数

```text
--agent-external-quota-file=<path>          # 启用持久化配额；文件不存在时从空账本开始
--agent-external-quota-per-minute=<n>       # 默认 600，允许 1..1000000
--agent-external-quota-window-seconds=<n>   # 默认 60，允许 1..86400
```

- 不传 `quota-file`：只保留每连接窗口，`agent/stats.external.persistent_quota=false`。
- 传 `quota-file`：每连接窗口仍先生效；通过后再扣持久化桶。持久化超限回 JSON-RPC `-32000 "persistent quota exceeded; retry after the current window"`。
- `AGENT_EXTERNAL_LISTENING` 追加 `quota=connection|persistent limit=<n>`。

### 2.2 账本

`external_server.h/.cpp` 新增：

```cpp
struct QuotaBucket {
    uint64_t window_start_us = 0;
    int count = 0;
};
HashMap<String, QuotaBucket> quota_buckets;  // key = token.sha256_text() 或 "anonymous"
```

- 固定窗口，不是滑动窗口；窗口起点是 IO 线程的单调时钟 `_now_us()`。
- 文件是 JSON：`{"version":1,"limit":...,"window_seconds":...,"buckets":{"<hash>":{"window_start_us":...,"count":...}}}`。
- 启动时 `_load_quota()`；版本/字段不合法时 G123 当时记录错误并按空账本启动。G125 已改为 fail-closed，并支持 `.tmp` 崩溃恢复，见 [131-g125-quota-durability.md](131-g125-quota-durability.md)。
- 每次通过每连接窗口后 `_consume_persistent_quota()`：窗口过期则重置，计数加一，`count <= limit` 才放行。
- IO 循环每秒按需 `_save_quota()`；`stop()` 在 IO 线程结束后再保存一次。
- 账本由 `quota_mutex` 保护；`stats()` 读桶数量也持锁，避免主线程与 IO 线程竞争。

### 2.3 统计

`agent/stats.external` 新增：

| 字段 | 含义 |
|---|---|
| `persistent_quota` | 是否配置了持久化文件 |
| `quota_limit` | 当前窗口上限 |
| `quota_window_seconds` | 当前窗口秒数 |
| `quota_buckets` | 账本中的 token 桶数量 |
| `persisted_rate_limited_requests` | 本进程因持久化配额拒绝的次数 |

## 3. 验收

构建：`module_agent_enabled=yes`，EXIT=0（14.45 s，增量）。

`tests/g123_external_quota.py` 用同一个临时工程、同一个 token、`limit=3`、`window=60s` 真机跑三段：

| 阶段 | 断言 |
|---|---|
| 第一进程 | 前 3 次 `workspace.read` 成功；第 4 次被每连接窗口以 `-32000` 拒绝；`persistent_quota=true`、`quota_limit=3`、`quota_buckets=1`、`persisted_rate_limited_requests=0` |
| 重启后 | 同一 token 的第一次调用直接被持久化配额拒绝；`persisted_rate_limited_requests>=1`、`quota_buckets=1` |
| 窗口回拨 | 把账本 `window_start_us` 减 61s 后重启，第一次调用成功，`persisted_rate_limited_requests=0` |

结果：`G123_QUOTA=PASS`、`G123_RESULT=PASS`。

回归：

| 检查 | 结果 |
|---|---|
| G121 TLS | PASS（TLS 仍工作，未配置 quota 时不启用持久化） |
| G7 外部桥 | PASS（27 项） |
| G115 多客户端 | 25/0 PASS |
| G43 事件流 | 15/0 PASS |
| G13 稳健性 | 14/0 PASS |
| G5 LLM | PASS |
| G6 Workbench（headless） | PASS |
| `tools/check.py` | 117 tools / 12 capabilities / 131 Python files，OK |

日志：`docs/evidence/g123/`。

## 4. 边界与未完成

- `_save_quota()` 在 G123 当时是直接覆盖写；G125 已改为 `.tmp` + `DirAccess::rename_absolute()`，并在启动时从 `.tmp` 恢复。仍未加 `fsync`，断电窗口不在保证范围内，见 [131-g125-quota-durability.md](131-g125-quota-durability.md)。
- 损坏/不合法账本在 G123 当时不是 fail-closed；G125 已改为拒绝启动，不再静默清空。
- 固定窗口在边界处允许双倍突发（两个相邻窗口各用满），不是令牌桶；需要平滑限流时再换滑动窗口。
- 未做按工具/按方法的差异化配额；当前所有 `tools/call` 共用同一个桶。
- G123 的桶按 token 哈希；G143 的 client token 模式下 `token` 为空会落到 `anonymous`。G144 已把 key 改为客户端身份优先，见 [150-g144-per-client-quota.md](150-g144-per-client-quota.md)。
- mTLS/证书轮换已由 G124 补上，见 [130-g124-external-mtls.md](130-g124-external-mtls.md)。
