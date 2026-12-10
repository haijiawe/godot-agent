# G144 外部桥持久配额按客户端维度

> 状态：**完成（本机真机验收）**。G143 加了 per-client token，但持久配额仍按 `token` 算；client token 模式下 `token` 成员为空，所有客户端都落进 `anonymous` 桶。G144 把持久配额 key 改为“客户端身份优先”：client id → 该 id 的桶，legacy token → token hash，匿名 → `anonymous`。

## 1. 问题

G123 的持久账本 key 是：

```cpp
const String key = token.is_empty() ? String("anonymous") : token.sha256_text();
```

G143 之后，client token 模式的 `ExternalServer::token` 为空；不管 Alice 还是 Bob，持久配额都记到 `anonymous`。结果是：

- 每个客户端有独立连接级窗口（`Client::request_window_count`），但跨连接/跨重启的持久窗口被所有客户端共享；
- 一个客户端跑满额度，其他客户端也跟着被拒；
- `stats.quota_buckets` 只有 1 个桶，无法判断谁用了多少。

## 2. 实现

### 2.1 `_quota_key_for_connection`

新增 `ExternalServer::_quota_key_for_connection(connection_id)`，在 `auth_mutex` 下读取：

1. `connection_clients[connection_id]` 非空 → `sha256("client:" + client_id)`；
2. 否则 `connection_tokens[connection_id]` 非空 → token 的 SHA-256（legacy 行为）；
3. 否则 → `anonymous`。

`client:` 前缀避免 client id 的哈希与 token 哈希撞键。配额跟着**客户端身份**走：同一客户端换 token、断线重连，仍落同一个桶；不同 id 即使复用同一个 token也不会共享桶（G143 已禁止重复 token，这里只做防御）。

### 2.2 消费路径

`_consume_persistent_quota(now_us, connection_id)` 先用上述 key，再进 `quota_mutex`；原有的固定窗口、`quota_limit`、每 1 秒落盘、`stop` 时补写、`.tmp` + rename 全部不变。

### 2.3 stats

`external/stats` 新增：

```text
quota_dimension: "client" | "token" | "anonymous"
```

`quota_buckets` 现在按客户端计数；`quota_limit` / `quota_window_seconds` 仍是服务器级配置。

## 3. 验收

`tests/g144_per_client_quota.py`（标准库 only）14 项：

- 启动 clients 文件（Alice/Bob）+ `--agent-external-quota-file` + `quota_limit=3`；
- Alice 连接 1 连做 3 次 `workspace.read` 全过；
- Bob 连做 3 次也全过（如果仍是共享桶，Bob 第 1 次就会是第 4 次而被拒）；
- Alice 第二个连接第 1 次调用被拒，错误码 `-32000`、消息含 `persistent quota`；
- `external/stats` 为 `quota_dimension="client"`、`quota_buckets=2`；
- 等 1.5 秒让账本落盘，`buckets` 恰好 2 个，计数排序为 `[3, 4]`（Alice 3 次成功 + 1 次被拒，Bob 3 次）。

结果：

```text
G144_PASSED=14
G144_RESULT=PASS
```

回归：

- G123 legacy token 持久配额：`G123_RESULT=PASS`；
- G143 per-client token/吊销：`G143_PASSED=34`、`G143_RESULT=PASS`；
- G115 多客户端：`G115_RESULT=PASS PASS=25 FAIL=0`；
- `tools/check.py`：117 tools / 12 capabilities / 145 Python files，全 OK。

日志：`docs/evidence/g144/`。

## 4. 边界

- `quota_limit` / `quota_window_seconds` 仍是服务器级配置，不是每客户端可配不同上限；只是桶按客户端分开。
- 连接级窗口仍是每连接 `quota_limit`/分钟；持久窗口是跨连接、跨重启的第二道门。
- client id 改名会得到新桶；旧桶留在账本里，不自动迁移或清理。
- 从 legacy 切到 client token 模式时，旧 token/`anonymous` 桶不会迁移到新 id；需要的话由运维清账本。
- 不按工具、模型或请求成本加权；一次 `tools/call` 仍计 1。
