# G143 外部桥 per-client token 与实时吊销

> 状态：**完成（本机真机验收）**。G135 的远程鉴权只有一份共享 token，所有客户端不可区分，也无法单独吊销。G143 增加客户端 token 表：每个客户端一个 id + token，initialize 返回 `clientId`，运行中可重读文件并立即吊销被移除/轮换的连接；旧 `--agent-external-token` 保持兼容。

## 1. 问题

共享 token 在真实部署里不够用：

- 审计只能看到“有人用对了 token”，不知道是哪个客户端；
- 一个客户端泄露 token，只能换掉所有人的 token 并重启桥；
- 不能在不影响其他客户端的情况下移除某个客户端。

## 2. 启动配置

新增：

```text
--agent-external-clients-file=<path>
```

文件支持两种 JSON 形状：

```json
[{"id": "alice", "token": "..."}, {"id": "bob", "token": "..."}]
```

```json
{"alice": "...", "bob": "..."}
```

约束：

- 与 `--agent-external-token` **互斥**。同时出现时打印 `AGENT_EXTERNAL_CLIENTS_ERROR ... mutually exclusive`，桥不启动。
- 文件读取/JSON 解析失败打印 `AGENT_EXTERNAL_CLIENTS_ERROR <原因>`，桥不启动。
- id、token 必须非空；重复 id、重复 token、空表都拒绝。
- 非回环 bind 仍是“每个 token 至少 16 字符 + TLS cert/key”，mTLS 可选。
- 成功启动日志新增 `clients=N`，**不打印 token**。

## 3. ExternalServer

### 3.1 授权

- `start(..., p_clients)` 保存 `client_tokens`（id → token）与 `client_ids_by_token`（token → id），`auth_required` 用 atomic 暴露给 IO 线程。
- accept 时只有 `!_requires_auth()` 才自动授权；有 token 表或 legacy token 时必须 initialize。
- `_handle_initialize`：
  - client token 模式按 token 查 id，未命中回 `-32001`；
  - legacy 模式继续比对单 token；
  - 成功时结果新增 `clientId`。
- 授权状态新增 `connection_clients`、`connection_tokens`，断开时一起清理。

### 3.2 安全修复

原未授权检查写的是：

```cpp
if (!token.is_empty() && !_is_authorized(current_connection_id)) { ... }
```

client token 模式下 `token` 为空，未 initialize 的连接会**绕过授权**。改为：

```cpp
if (_requires_auth() && !_is_authorized(current_connection_id)) { ... }
```

这条修复在第一次 G143 构建之后才发现，因此重新构建并重跑了全部 G143 用例。

### 3.3 `reload_clients`

- 只允许当前已在 client token 模式时调用；新表不能为空。
- 校验 id/token 非空、重复 id/token、远程 bind 的 token 长度。
- 统计 `added`、`removed`（按 id）。
- 遍历 `connection_tokens`：token 不在新表，或同一 token 在新表中映射到不同 client id（改名），连接立即从 `authorized_connections` 移除并清空映射，返回 `revoked_connections` 与 `revoked` 连接 id 列表。
- 替换 token 表；会继续接受的新连接使用新表。
- 只在主线程调用。

### 3.4 `stats()`

新增：

- `auth_required`：当前是否必须 initialize；
- `client_auth`：是否使用 client token 表；
- `configured_clients`：配置的客户端数；
- `clients`：id → 当前活跃连接数。

## 4. Host 与外部命令

- `AgentHost` 新增 `external_clients_file`，`_read_cmdline()` 解析 `--agent-external-clients-file=`。
- `_load_external_clients_file()` 同时支持数组/对象；数组重复 id 也拒绝。
- 桥启动时先加载文件；与 legacy token 冲突或加载失败则不启动。
- `agent/ui_command { "action": "reload_external_clients" }`：
  - 桥未监听 → `external_not_listening`；
  - 未配置 clients file → `not_configured`；
  - 文件读取/解析失败 → `invalid_params` + 原因；
  - 成功 → `reload_clients` 的结果，并附 `file`。

## 5. 验收

`tests/g143_external_clients.py`（标准库 only）覆盖 34 项：

1. **启动配置拒绝**：token 与 clients file 互斥、空 token、重复 token、重复 id，均打印 `AGENT_EXTERNAL_CLIENTS_ERROR` 且不监听。
2. **身份**：Alice/Bob 各自 initialize 得到 `clientId=alice/bob`，session 不同；错误 token 回 `-32001`。
3. **统计**：`external/stats` 为 `client_auth=true`、`configured_clients=2`、`clients.alice>=1`、`clients.bob>=1`；Alice 可 `tools/list`。
4. **实时吊销**：从文件移除 Bob 后 `reload_external_clients` 返回 `removed=1`、`revoked_connections>=1`；Bob 旧连接 `tools/list` 回 `-32001`，Alice 仍可用。
5. **token 轮换**：把 Bob 换成新 token 再 reload，`added=1`；旧 token initialize 失败，新 token 得到 `clientId=bob`，stats 中 Bob 恢复。
6. **身份改名**：保持 Bob 的 token 不变，只把 id 改成 `robert` 再 reload；旧连接必须被吊销（token 仍在也不能沿用旧 id），新连接得到 `clientId=robert`，stats 中 `bob=0`、`robert>=1`。

结果：

```text
G143_PASSED=34
G143_RESULT=PASS
```

回归：

- G115 多客户端：`G115_RESULT=PASS PASS=25 FAIL=0`；
- G135 远程 bind：`G135_RESULT=PASS`；
- G7 外部桥全量：`G7_RESULT=PASS`（含 G136/G137/G138）；
- `tools/check.py`：117 tools / 12 capabilities / 144 Python files，全 OK。

日志：`docs/evidence/g143/`。

## 6. 边界

- persistent quota 在 G143 时仍是服务器共享维度；G144 已改为按客户端身份分桶（[150](150-g144-per-client-quota.md)），配额上限仍为服务器级配置。
- `reload_clients` 只吊销“已有连接但 token 不在新表”的连接；已经发出的请求不会被撤回，撤销只影响后续请求。
- 不做 token 哈希存储、过期时间、权限级别或按客户端的能力位；token 表仍是进程启动参数指向的明文 JSON。
- 不提供在线增删 API，只通过重读文件触发；文件路径不可在运行中改。
- 未真正暴露局域网/公网，远程场景只验证 127.0.0.2 + TLS/mTLS 测试证书。
