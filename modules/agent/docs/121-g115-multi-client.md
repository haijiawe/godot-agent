# G115：多客户端外部桥

## 目标

G13 的外部桥只服务一个客户端：第二个连接会被拒绝，授权是全局 bool，事件游标只有一份。G115 改成**最多 8 个并发客户端**，每个连接有独立的授权、读缓冲、写缓冲、订阅过滤和事件/日志游标；一个客户端断开不会影响其他客户端。

授权仍是同一个 bridge token，不是多用户账号体系；变化的是**连接级隔离**。G143 已补 per-client token、`clientId` 与运行中吊销/轮换（[149](149-g143-external-clients.md)），连接级隔离模型不变。

## 契约

### 连接与授权

- 最多 `kMaxClients = 8` 个已接受连接；
- 每个连接有 `connection_id`（进程内自增）；
- token 为空时，accept 即授权；
- token 非空时，必须在 `initialize.params.token` 匹配后才授权；
- 第 9 个连接不进入客户端列表，直接返回一行 JSON-RPC 错误：

  ```json
  {"jsonrpc":"2.0","id":null,"error":{"code":-32000,"message":"bridge busy: client limit reached"}}
  ```

  并计入 `rejected_connections`；
- 错误响应延迟关闭连接，避免 Windows 上未读数据导致 TCP reset 把错误吞掉。

### 每连接状态

`ConnectionState`：

| 字段 | 含义 |
| --- | --- |
| `subscribed` | 是否订阅事件 |
| `subscription_events` | `all/tool/scene/log/task` 过滤集合 |
| `event_cursor` | 已收到的最后一个事件 seq |
| `log_cursor` | 已收到的最后一个日志 seq |

订阅游标：

```text
state.event_cursor = next_event > 0 ? next_event - 1 : 0;
```

`get_next_event_seq()` 返回“下一个事件将使用的 seq”，而游标是“最后一个已投递 seq”；不减一会在订阅后漏掉 seq 相同的首个事件。G43 与 G115 都对此有回归。

### 统计

`stats()` 新增：

| 字段 | 含义 |
| --- | --- |
| `connections` | 当前已接受连接数 |
| `peak_connections` | 历史峰值 |
| `subscribed_connections` | 当前已订阅连接数 |

保留 `rejected_connections`、`input_backpressure`、`slow_client_disconnects` 等 G13 字段。

## 实现

- `engine/modules/agent/external/external_server.h/.cpp`
  - `Client`：`peer/incoming/outgoing/outgoing_offset/id/connected_us`；
  - `ConnectionState`：每连接订阅与游标；
  - `std::unordered_set<uint64_t> authorized_connections` + `auth_mutex`，IO 线程与主线程都走 `_is_authorized()`；
  - 响应带 `connection_id`，IO 线程只追加到对应客户端；
  - 每连接独立读缓冲、输出缓冲、backpressure 与慢客户端断连；
  - 断连通过内部请求 `external/disconnect` 清理主线程状态；
  - accept 循环填满 8 个槽位，之后每个新连接走 `reject_extra()`；
  - 删除单客户端 read waiter，IO 循环 1 ms poll。
- `tests/g115_multi_client.py`：新增多客户端真机测试。
- `tests/g13_external_robust.py`：从“第二客户端必须被拒”改为“第二客户端被接受且独立可用”，保留慢读、超长行、输出上限检查。
- `tests/g43_external_events.py`：订阅游标修复的回归。

## 验证

构建：`module_agent` 增量编译 + editor 链接通过，日志 `docs/evidence/g115/build.log`。

G115（3 个客户端 + 填满 8 槽 + 第 9 个拒绝 + 断连）：

```text
G115_RESULT=PASS PASS=17 FAIL=0
```

关键断言：

```text
PASS wrong token rejected
PASS authorized client survives bad token
PASS eight clients accepted
PASS ninth client rejected
PASS rejected connection counted
PASS client A got only A replies
PASS client B got only B replies
PASS client A subscribed
PASS subscribe state is per connection
PASS client A receives tool event
PASS client B receives no event
PASS stats reports three connections
PASS client B survives A disconnect
PASS connection count drops
```

G13 回归：

```text
G13_EXTERNAL_ROBUST=PASS PASS=14 FAIL=0
```

G43 回归：

```text
G43_RESULT passed=15 failed=0
```

日志：`docs/evidence/g115/g115-multi-client.log`、`g13-external.log`、`g43-events.log`。

## 边界

- **共享一个 AgentHost**：8 个客户端可以各自发 `tools/call`、各自订阅，但没有按客户端隔离会话、工作区或权限；token 相同即同等权限。
- **没有每客户端配额/速率限制**：只有全局请求队列、8 MiB 单客户端待发上限、4 MiB 单请求上限和 8 客户端总量上限。
- **不是 TLS**：仍假设本机回环或受信网络；token 在明文 NDJSON 里。
- **慢客户端会断开**：待发输出超过 8 MiB 或写错误会丢弃该连接，不阻塞其他客户端。
- **客户端上限是硬编码 8**：本轮没有做成配置项；第 9 个连接只收到错误行，不能排队等待。
- **`initialize` 不降权**：已授权连接再次发送错误 token 不会撤销已有授权；它本来就是已授权连接，不构成提权，但也不是“重新认证”。
- **`agent/stats.connection_id`** 仍是最新接受的连接 ID，不是“当前请求的连接”；多客户端下不要用它做请求归属，请求归属由响应里的 id 和调用方自己的连接决定。
