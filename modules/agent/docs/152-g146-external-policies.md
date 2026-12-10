# G146 外部桥 per-client 权限范围、配额上限与 token 过期

> 状态：**完成（本机真机验收）**。G146 在 G143 的 clients 表上增加三项策略：`allow_tools` 工具白名单、`quota_limit` 单客户端配额覆盖、`expires_at` Unix 秒过期时间。策略随 clients 文件热加载，只约束工具执行与特权方法，`tools/list` 保持共享快照。

## 1. 问题

G143 给每个客户端独立 token 与会话，G144 让持久配额按客户端分桶，但所有拿到 token 的客户端仍然拥有与桥相同的工具面，也没有按客户端设配额或到期时间：

- 一个只该读工作区文件的客户端仍可调用场景写工具；
- 一个连接可以耗尽全局配额，影响其他客户端；
- 长期 token 无法在指定时间自动失效，只能人工 reload 删除；
- `agent/ui_command` 不是工具，却能执行 reload、清缓存等特权动作，是 `allow_tools` 的旁路。

## 2. clients 文件

两种形式保持兼容：

```json
{"alice": "token-a", "bob": "token-b"}
```

```json
[
  {"id": "alice", "token": "token-a", "allow_tools": ["workspace.read"], "quota_limit": 2, "expires_at": 1760000000},
  {"id": "bob", "token": "token-b", "allow_tools": ["scene.*"], "quota_limit": 5}
]
```

数组条目字段：

| 字段 | 类型 | 缺省 | 语义 |
|---|---|---|---|
| `id` | string | 必填 | 客户端身份；`initialize` 回显 `clientId` |
| `token` | string | 必填 | 客户端 token；远程绑定仍需 ≥16 字符 |
| `allow_tools` | string[] | 全部允许 | 精确工具名、`prefix*` 或 `*`；显式空数组表示全部拒绝 |
| `quota_limit` | int 0..1000000 | 0 | 0 表示继承服务器 `quota_limit`；非 0 覆盖连接窗口与持久账本 |
| `expires_at` | Unix 秒 | 0 | 0 表示永不过期；`当前时间 >= expires_at` 即拒绝 |

对象映射的值也可是上述对象：`{"alice": {"token": "...", "allow_tools": [...]}}`。无论哪种形式，重复 id、重复 token、空 id/token、非法类型/范围都会让配置加载失败并打印 `AGENT_EXTERNAL_AUTH_ERROR`，桥不监听。

## 3. 执行语义

### 3.1 权限范围

- `allow_tools` 在 `ExternalServer::_call_tool_mcp()` 入口检查，拒绝时返回 MCP 工具结果 `{ok:false, code:"permission_denied"}`，`isError=true`；`tools/batch` 逐项得到同样的结果，不会整批失败。
- `workspace.read` 的 IO 线程快路径同样检查；不在白名单时退回主线程，由同一入口拒绝，不能绕过。
- `agent/ui_command` 是特权方法而不是工具。受限客户端必须显式把合成名 `agent.ui_command` 放进 `allow_tools` 才能调用；否则返回 JSON-RPC `-32001`。这样受限客户端不能借 reload/清缓存/编辑器动作绕过工具白名单。
- `tools/list` 有意不按客户端裁剪：它复用全局工具快照与序列化快路径，避免为每个连接复制 100+ schema。被白名单禁止的工具仍会在 `tools/call` 被拒绝。客户端应把 `tools/list` 当“服务器能力”，把 `allow_tools` 当“本连接可执行范围”。

### 3.2 配额

- clients 条目的 `quota_limit` 同时作用于连接级 60 秒窗口和持久账本；`0` 表示继承服务器级 `quota_limit`。
- 配额按请求计数，`tools/call` 与 `tools/batch` 都计一次；被权限拒绝的调用也计一次，因为限流保护的是请求入口，不是成功执行。
- 超连接窗口返回 `-32000 rate limit exceeded`；超持久账本返回 `-32000 persistent quota exceeded`。
- 不同客户端 id 的持久桶互相隔离；同一 id 的新连接继续使用同一持久桶。

### 3.3 过期

- `expires_at` 在每次 `initialize` 与每个已授权请求的 `_is_authorized()` 中检查，覆盖 IO 快路径与主线程分发。
- 过期连接的下一次请求返回 `-32001`；已订阅的事件推送也会停止。
- `reload_external_clients` 会立即吊销已过期的连接；把 `expires_at` 改到未来可以延长仍存活连接的有效期。
- 过期客户端仍保留在配置表中，`external/stats.expired_clients` 会计数；重新 initialize 仍会被拒绝，直到修改/删除该条目。

### 3.4 热加载与统计

`AgentHost::_load_external_clients_file()` 不再把条目压成 `id -> token` 字符串，而是把 `token/allow_tools/quota_limit/expires_at` 原样保留给 `ExternalServer`。`reload_clients()` 重新解析策略、更新存活连接的 `connection_policies`、吊销过期/被删除/身份变化的连接。

`external/stats` 新增：

```text
client_scope_restricted   # allow_tools 非“全部允许”的客户端数
client_quota_overrides    # quota_limit > 0 的客户端数
expired_clients           # 配置表中已过期的客户端数
```

`initialize` 结果新增 `clientPolicy`：回显 `quota_limit`、`expires_at`，受限时回显 `allow_tools`。token 永不出现在结果或统计中。

## 4. 实现位置

- `engine/modules/agent/external/external_server.h`：`ClientPolicy`、主线程 `client_policies`、auth mutex 保护的 `connection_policies`、scope/quota 查询方法。
- `engine/modules/agent/external/external_server.cpp`：clients 解析、`_authorize_connection` 过期检查、`_is_authorized`、`_connection_allows_tool`、`_connection_quota_limit`、`_call_tool_mcp`、`_handle_initialize`、`_handle` 的 `agent/ui_command` 门、`reload_clients`、`stats`。
- `engine/modules/agent/agent_host.cpp`：clients 文件解析保留策略字段。

授权后的策略复制到 `connection_policies`，IO 线程的配额/范围检查不直接读主线程的 `client_policies`；主线程 reload 在 auth mutex 下更新存活连接。

## 5. 验收

`tests/g146_external_policies.py`（真引擎 + 4 个真实 socket 客户端）：

0. 配置校验：`allow_tools` 非数组、`quota_limit=1000001`、`expires_at=-5` 都在启动阶段打印 `AGENT_EXTERNAL_AUTH_ERROR` 且不监听。
1. Alice：`allow_tools=["workspace.read"]`、`quota_limit=3`、未来过期；Bob：`allow_tools=["scene.*"]`、`quota_limit=5`；Carol：无范围限制、可热加载缩短过期；Admin：全权限。
2. Alice 的 `workspace.read` 成功，`scene.query` 返回 `permission_denied`，`agent/ui_command` 返回 `-32001`。
3. Bob 的 `scene.query` 成功，`workspace.read` 被拒（快路径不能绕过）。
4. Alice 的 `tools/batch` 同时含允许/拒绝工具，逐项结果正确。
5. Alice 配额 3 与服务器默认 5 不同：读、被拒调用、batch 共 3 次；第 4 次同连接 `rate limit exceeded`；新 Alice 连接第 1 次即 `persistent quota exceeded`；Bob 不受影响。
6. Carol 通过 reload 把 `expires_at` 改到 2 秒后，仍在有效期内可 `tools/list`；等待 2.6 秒后同一连接返回 `-32001`，Bob 不受影响。
7. 再把 Alice 的 `expires_at` 改到过去并 reload：`revoked_connections>=1`，旧连接 `-32001`，同 token 新 initialize 也 `-32001`，Bob 仍存活。
8. `external/stats`：`client_scope_restricted=2`、`client_quota_overrides=2`、`expired_clients>=1`。

结果：

```text
G146_PASSED=40
G146_RESULT=PASS
```

回归：

- G143 per-client token/吊销：`G143_PASSED=34`、`G143_RESULT=PASS`；
- G144 持久配额按客户端：`G144_PASSED=14`、`G144_RESULT=PASS`；
- G7 外部桥（含 G136/G137/G138）：`G7_RESULT=PASS`；
- G115 多客户端：`G115_RESULT=PASS PASS=25 FAIL=0`；
- 构建 `EXIT=0`，增量 `INFO: Time elapsed: 00:00:15.52`。

证据：`docs/evidence/g146/`（`build.txt`、`g146.txt`、`g143.txt`、`g144.txt`、`g7.txt`、`g115.txt`、`check.txt`）。

## 6. 边界

- clients 文件仍是明文 token；G146 没有引入加密存储、CRL/OCSP 或短期凭据签发。文件权限由部署方负责。
- `allow_tools` 不是能力位系统：它只做名称/前缀匹配，不检查参数、路径或工具内部动作；需要参数级限制时仍应使用只读/写档与确认门。
- `tools/list` 不裁剪，因此受限客户端能看到全部工具 schema；这是有意的性能取舍，执行面仍由 `allow_tools` 拒绝。
- 配额按请求计数，不按 batch 内每条 call 计数；一个 32 条的 batch 只消耗一次配额。若要按调用计费，需要在 batch 分发层另加计数。
- `expires_at` 依赖系统墙钟；时钟回拨会延后过期，时钟前跳会提前过期。没有引入单调时钟持久化。
- 过期不会主动断开 socket，只在下一请求/事件推送时拒绝；连接槽位可能短时间保留到客户端断开或连接清理。
- reload 只更新 `client_policies` 与存活连接的 `connection_policies`；已过期客户端不会从配置表自动删除，`stats.expired_clients` 会持续显示，直到运维更新文件。
