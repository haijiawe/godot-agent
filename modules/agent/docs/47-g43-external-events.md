# 47 — G43 外部事件订阅与实时日志推送

> 状态：完成。构建 `%TEMP%\g43-build.log` exit=0；`tests/g43_external_events.py` **15/0**（`%TEMP%\g43-test-4.out`）；`tests/g7_external.py` 回归 PASS。工具面不变，仍 58 个产品工具。

## 1. 目标

外部客户端此前只能轮询 `agent/snapshot` 或 `logs.query`，无法在工具执行、场景版本变化或新日志产生时及时收到通知。G43 在现有 NDJSON JSON-RPC 桥上增加**单向通知**：

- `agent/subscribe` / `agent/unsubscribe`：订阅与退订；
- `agent/event`：工具调用完成、场景版本变化；
- `agent/log`：编辑器进程内日志新增行。

不新增产品工具，不改变 `tools/list`、能力位、确认门与撤销语义；订阅者是外部协议层，不进入 Agent 会话。

## 2. 引擎内事件环

`AgentHost` 维护一个固定上限的事件环：

| 字段 | 含义 |
|---|---|
| `seq` | 从 1 开始递增，全局单调，不重置 |
| `type` | `tool` / `scene` |
| `data` | 事件负载（见下表） |
| `at_ms` | `OS::get_ticks_msec()` 毫秒时间戳 |

- 最多 1024 条；超限从头部 `remove_at(0)`，因此最老事件会被丢弃，`seq` 仍连续递增。
- `get_events(since_seq, limit)` 返回 `seq > since_seq` 的最多 `limit` 条，`limit` 收敛到 1..256；每条是 `{seq, type, at_ms, data}`。
- `get_next_event_seq()` 返回下一条将要分配的序号；订阅时用它作为实时游标。

### 2.1 事件负载

| type | 触发点 | data |
|---|---|---|
| `tool` | `AgentHost::_call_tool_in_session()` 完成审计记录后 | `call_id`、`session_id`、`tool`、`ok`、`code`、`elapsed_ms`、`undo_seq`、`dry_run` |
| `scene` | `_on_scene_version_changed()` 递增 `scene_version` 后 | `history_object_id`、`scene_version` |

`tool` 事件在工具返回之后、外部响应之前进入事件环；因此同一次 `tools/call` 的响应与 `agent/event` 通知可能在同一帧排队，客户端必须按 JSON-RPC 的 `id` 字段区分响应与通知。

`scene` 事件只表示“该 `UndoRedo` 历史对应的场景版本已变化”，不携带节点 diff；需要细节的客户端仍应调用 `scene.query` / `scene.tree.get`。

## 3. 订阅协议

### 3.1 `agent/subscribe`

请求示例：

```json
{"jsonrpc":"2.0","id":7,"method":"agent/subscribe","params":{"events":["tool","scene","log"],"since_seq":12,"log_since_seq":40}}
```

参数：

| 参数 | 类型 | 说明 |
|---|---|---|
| `events` | `string[]` | 可选；`tool` / `scene` / `log` / `all`。缺省为 `["tool","scene","log"]`；`all` 等价于三类全收 |
| `since_seq` | 非负整数 | 可选；返回 `seq > since_seq` 的事件 backlog，最多 256 条，按 `events` 过滤；之后从当前 `next_event_seq` 继续实时推送 |
| `log_since_seq` | 非负整数 | 可选；日志游标。缺省为当前日志 `next_seq - 1`，即只推订阅后的新行；给旧值则从该序号之后补推，每帧最多 200 行 |

返回：

```json
{"subscribed":true,"events":[...],"event_next_seq":42,"log_next_seq":41,"filters":["tool","scene"]}
```

- `events` 是 backlog 数组，不是实时通知；实时事件随后以 `agent/event` 推送。
- `event_next_seq` 是订阅时刻的实时游标，客户端可用它做断线重连的 `since_seq`。
- `log_next_seq` 是当前日志游标 + 1；它不是日志总行数。
- 同一连接重复 `agent/subscribe` 会替换旧过滤集与游标；不会叠加订阅。
- 同一时刻只允许一个活动订阅连接（桥本身也只接受一个客户端）；连接断开后 `_push_events` 检测 `current_connection_id` 不匹配并自动清空订阅。

### 3.2 `agent/unsubscribe`

无参数，返回 `{"subscribed":false}`。退订后不再推送 `agent/event` / `agent/log`；事件环与日志缓冲不被清空，重新订阅可用 `since_seq` 取回仍在环内的历史。

### 3.3 通知

```json
{"jsonrpc":"2.0","method":"agent/event","params":{"seq":42,"type":"tool","at_ms":123456,"data":{...}}}
{"jsonrpc":"2.0","method":"agent/log","params":{"seq":41,"level":"info","text":"...","at_ms":123456}}
```

通知没有 `id`。`agent/log` 的 `params` 直接复用 `logs.query` 的行结构（`seq`、`level`、`text`、`at_ms` 等），不额外包一层 `data`。

## 4. 推送节流

`ExternalServer::poll()` 在每帧处理完最多约 4 ms 的请求后调用 `_push_events()`：

- 每帧最多 100 条 `agent/event`；超出的留到下一帧，游标只推进到已发送记录。
- 每帧最多 200 条 `agent/log`；超出的留到下一帧。
- 过滤在游标推进之后判断：未订阅的类型也会推进游标，避免退订/重订阅后重复扫描。
- 发送失败不抛异常；连接状态由现有 IO 线程写回队列处理。

这意味着事件是**按帧批量、保序、至少一次**的；客户端可能在一帧内收到多条，也可能在帧边界看到通知晚于同帧的工具响应。客户端应按 `seq` 去重，不能假设“响应一定先于通知”。

## 5. 验证

`tests/g43_external_events.py` 真机 15 项：

1. `initialize` 正常；
2. `agent/subscribe` 返回 `subscribed=true` 与过滤集；
3. `scene.open` 后收到 `agent/event type=tool`，`data.tool=scene.open`；
4. `scene.mutate` 创建节点后收到 `type=scene`，`scene_version >= 2`；
5. `agent/unsubscribe` 后 `workspace.read` 不再产生 `agent/event`；
6. `since_seq=1` 重订阅能取回工具事件 backlog；
7. 订阅 `log` 后 `script.run` 的 `print` 以 `agent/log` 推送到客户端；
8. 未知事件类型返回 `-32602`。

回归：`tests/g7_external.py` PASS；同构建 G1 83、G2 103、G3 187、G41 36、G42 34 均 0 失败。

## 6. 边界

- 事件环是**进程内、单进程**的；不聚合多个引擎进程的日志，也不跨进程转发。
- 不提供事件持久化；进程退出后 `seq` 从 1 重新开始。需要跨重启审计的客户端仍应保存自己的游标与业务日志。
- 不提供 `notifications/cancelled`、进度通知或流式工具结果；长工具调用仍在主线程同步完成。
- backlog 最多 256 条；更老的事件即使仍在 1024 条环内也不会在订阅响应里返回，客户端应改用较小的 `since_seq` 或接受缺口。
- 日志查询每帧执行一次；日志环 2000 行，订阅 `log` 时会有固定的尾部扫描成本。高频日志场景应提高客户端消费速度或改用 `logs.query` 分页。
- `agent/subscribe` 不校验调用者是否已 `initialize` 之外的能力位；它只暴露外部桥已授权的工具事件与编辑器日志，不新增工具可见性。

