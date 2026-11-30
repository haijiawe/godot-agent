# 05 · 线协议

**JSON-RPC 2.0 over WebSocket。** 选它的理由见 [ADR 0003](../adr/0003-jsonrpc-over-websocket.md)。

- 传输：`ws://127.0.0.1:<port>/agent`（默认 **4141**，仅监听 loopback，除非显式放开）
- 编码：UTF-8 JSON 文本帧；大二进制走二进制帧（§8）
- 语义：JSON-RPC 2.0 原生（`id` / `method` / `params` / `result` / `error`）
- 扩展：`$/` 前缀留给协议自身（取消、进度），业务方法不带 `$`

## 1. 连接与握手

连上后**必须**先 `agent.hello`，否则除 `agent.hello` 外一切方法返回 `-32003 capability_denied`
（`data.need = "handshake"`），**先回包再 `close(1008)`**。`specs/protocol.toml` 里没有单独的 `not_ready` 码——
「未握手」不是「状态不满足」而是「这条连接还没有调用资格」，所以属能力位缺失，用 `capability_denied` 表达，
别再发明第 20 个码。

**不是 `-32011 precondition_failed`**：那个码保留给真正的状态机错误（事务正开着不能 undo、没有打开的场景）。
两者混用的后果是客户端分不清"我该去握手"和"我该改引擎状态"——前者重连就好，后者重连一万次也没用。

### 请求
```json
{
  "jsonrpc": "2.0",
  "id": 1,
  "method": "agent.hello",
  "params": {
    "protocol_version": "1.0",
    "client_name": "godot-agent-cli",
    "client_version": "0.1.0",
    "requested_capabilities": ["scene.read", "engine.read"],
    "token": "s3cr3t"
  }
}
```

上面刻意只请求两个读位：这是一个**在任何启动档下都能成功**的请求。
如果你写成 `["scene.read","scene.write","editor.undo"]`，那么它在默认（只读）
进程上会整条 hello 失败——`scene.write` 不在启动档里。别把"想要"写成"全要"。

### 响应
```json
{
  "jsonrpc": "2.0",
  "id": 1,
  "result": {
    "session_id": "9e3779b1-da000028af",
    "engine": {
      "major": 4, "minor": 8, "patch": 0,
      "status": "beta",
      "build": "custom_build",
      "string": "4.8-beta (custom_build)",
      "hash": "4d0d43b77dd2ffbd7dc867c08bcc3dd9962fd7e7",
      "hex": 264192,
      "timestamp": 1794687290
    },
    "mode": "editor",
    "capabilities": ["scene.read", "engine.read"],
    "tool_count": 20,
    "tools_etag": "t1-451392cb",
    "limits": { "max_batch_size": 64, "max_frame_bytes": 8388608, "max_request_timeout_ms": 30000 }
  }
}
```

三个字段最容易读错，逐条说明：

- **`engine` 是 `Engine::get_version_info()` 的原样透传**，没有 `version` 键——
  版本串在 `string` 里。别照别的协议习惯去读 `engine.version`（真机实测的键就是上面这 9 个）。
- **`tool_count` 是"当前会话能看见的工具数"**，不是规格里的工具总数：
  `specs/tools/` 规定 **64** 个，全部已实现，再被能力位与撤销门槛裁一次。
  上面这个例子请求了 `scene.read + engine.read`，所以看到的是这两个能力位下的子集。
- **`tools_etag` 是内容哈希**，形状 `t1-<8 位十六进制>`，随工具集与可见性变化
  （能力位变、撤销能力变，它都会变）。别把具体值写进客户端。

**`limits`**：`specs/protocol.toml` 只规定 `result` 里有这个对象，字段取自
`specs/capabilities.toml` 的 `[quotas]`（`max_batch_size` / `max_frame_bytes` / `max_request_timeout_ms` 等）。
客户端**不应**在没收到 `limits` 时假设默认值。

**`capabilities` 是"实得"，不是"所请"。** 这是本协议最容易被读错的一个字段：

| 请求里的 `requested_capabilities` | 实得 `capabilities` |
|---|---|
| 字段缺失或 `null` | 启动档全部（只读进程 6 个；带 `--agent-write` 的 12 个） |
| 字符串数组 | 请求 ∩ 启动档 |
| 数组里有启动档没有的位 | **整条 hello 失败**：`-32003` + `data.missing=[…]`，不做部分授予 |
| 不是数组 / 元素不是字符串 | `-32602`，`data.param = "requested_capabilities"` |

两档启动档由**引擎启动参数**决定，不是由 token 决定（理由见
`specs/capabilities.toml` 的 `[profiles.editor]` 上方）：

```
不带参数          → [profiles.read-only]  6 个：6 个 *.read
--agent-write     → [profiles.editor]    12 个：6 读 + scene.write / resource.write /
                                               editor.scene / editor.select /
                                               editor.undo / undo.inspect
```

**超出上限为什么是报错而不是静默裁剪**：部分成功的握手最难查——agent 看到
hello 成功、看到 `tools.list` 里没有写工具，会理解成"这版本功能不全"，而不是
"我的权限被削了"。整体失败至少把 `missing` 列表交到对面手里，一次就能改对。
反面代价也真实存在：客户端若习惯把所有想要的能力位一次全写上，在只读进程上会
直接连不上。**请求只写真正要用的，或者干脆不写。**

真机实测（4.8 beta 自建，headless 编辑器，`tests/fixtures`）：只请求
`["scene.read"]` → 实得 `['scene.read']`（交集，成功）。

**字段名以 `specs/protocol.toml` 的 `[[method]]` 定义为准**（上面两个例子就是那条定义的展开：
参数是 5 个扁平字段，不是嵌套的 `client{}` 对象）。**没有 `denied_capabilities`**：
`capabilities` 里没出现的，就是没给——少一张"被拒绝的原因表"，客户端就少一处要同步的状态。
（被拒的原因只在**失败**时有：`-32003` 的 `data.missing`。成功时不解释为什么少了几个位。）

**版本协商规则**：`protocol_version` 用 `major.minor`。major 不同 → 拒绝（`-32010 version_mismatch`）；
minor 不同 → 接受，按 `min(双方minor)` 的字段子集通信（新字段一律可选）。

**`tools_etag`**：工具清单的哈希（FNV-1a 32 位，与 `tools.list` 返回的 `etag` 同源）。
客户端缓存的 schema 与它不一致时才重新拉
`tools.list`——避免每次连接都传几百 KB 的 schema。

## 2. 方法命名空间

点分，两段或三段。`<域>.<对象>.<动作>`。

| 前缀 | 归属 | 说明 |
|---|---|---|
| `agent.*` | 协议自身 | hello / subscribe / unsubscribe / stats / bye / llm.* |
| `tools.*` | 工具发现与调用 | list / schema / call / batch |
| `engine.classdb.*` | 反射桥（T2） | describe / call / set / create |
| `scene.*` | 场景与节点 | node.create / node.set / tree.get … |
| `resource.*` | 资源 | info / list / reimport |
| `script.*` | 脚本 | eval / run_file / check |
| `editor.*` | 仅编辑器构建 | undo / scene.open / selection.get |
| `editor_ui.*` | 编辑器 UI 交互（仅编辑器构建） | dock / dialog / menu / viewport / selection / tool_mode … |
| `input.*` | 输入注入 | key / mouse / action |
| `render.*` | 渲染 | screenshot |
| `fs.*` | 文件读写 | read / write |
| `engine.*` | 引擎元信息 | info / stats |
| `$/…` | 协议扩展 | cancel / progress（通知方向） |

**方法级的权威清单是 `specs/protocol.toml` 的 `[[method]]`（当前 14 条）**；
工具级清单是 `specs/tools/*.toml`（**规格 78 个**：`scene.*` 18、`resource.*` 12、
`editor_ui.*` 25、`runtime.*` 6、`logs.*` 2、`script.*` 4、`animation.*` 3、
`tilemap.*` / `gridmap.*` 4、`audio.*` 2、`material.*` 2；**78 个全部已实现**，其中 13 个 T3 工具：
11 个在 `--agent-allow-danger` 启动档可见（6 个 `editor_ui.*`，调用还要过确认门，见 docs/14；
外加 `engine.classdb.create` + `engine.script.eval` / `engine.settings.set` / `editor.run.scene` / `engine.quit`），
`engine.classdb.call` / `set` 只在 full 档）。
上表只解释前缀归属，不承诺每个动作都已存在：已登记的工具以 `specs/tools/*.toml` 为准，
尚未登记的动作（如 `agent.ping`、`resource.load` / `save` / `release`、`script.check`、
`input.*`、`editor.redo`、`render.viewport_info`）属 M1 之后的计划，落盘前以 spec 为准。

**统一入口**：所有业务调用也可以通过 `tools.call(name, args)` 走一次。
两种写法等价，`tools.call` 便于 MCP 映射（§7）。

## 3. 错误码

JSON-RPC 保留区 `-32768..-32000`，业务区 `-32000` 以下。

**共 19 条：`-32700..-32603` 5 条标准 + `-32001..-32014` 14 条业务。**
条数与 `specs/protocol.toml` 的 `[[error]]` 一一对应——改这里必须先改 spec，否则两处立刻对不上。

| 码 | 名 | 触发 |
|---|---|---|
| `-32700` | parse_error | 帧不是合法 JSON |
| `-32600` | invalid_request | 不是合法 JSON-RPC |
| `-32601` | method_not_found | 无此方法/工具 |
| `-32602` | invalid_params | schema 校验失败 |
| `-32603` | internal_error | 引擎内部异常 |
| `-32001` | timeout | 超过 `max_request_timeout_ms`（30 s） |
| `-32002` | busy | 该 peer 待处理队列满（>256） |
| `-32003` | capability_denied | 能力位不足（含"只读会话尝试写"） |
| `-32004` | cancelled | 客户端取消 |
| `-32005` | tool_not_visible | 该工具不在本会话可见集合里（`tools.list` 里看不见） |
| `-32006` | stale_handle | 句柄已失效（对象被释放） |
| `-32007` | not_found | 目标不存在（节点/资源/文件/类名） |
| `-32008` | path_denied | 路径越界（沙箱） |
| `-32009` | unsupported | 当前构建不支持（如 headless 里截图） |
| `-32010` | version_mismatch | 协议 major 不兼容 |
| `-32011` | precondition_failed | 引擎状态不满足（无打开场景、事务正开着不能 undo 等；**不含未握手**，那是 `-32003`） |
| `-32012` | confirmation_required | 不可逆动作需要用户签字：回带 `confirm_token`（30 s、一次性、绑定参数），把 token 放进**下一次 `tools.call` 的 `params.confirm`** 重发（不在 `args` 里）。`tools.batch` 的批内元素没有 `confirm` 键，同样的工具在批里**直接以 `-32012` 失败**，不会中途停下来等签字 |
| `-32013` | quota_exceeded | 超出配额（租约数/字节数/返回节点数） |
| `-32014` | conflict | 状态冲突（目标已存在/已被改动） |

两条容易记错的边界：

- **"看不见"和"被拒绝"是两个码**：工具没授予 → `tools.list` 里不出现，直接猜名字调用 → `-32005`；
  授予了但操作超出能力位（如只读会话里发写请求）→ `-32003`。
- **旧版本文档里的 `not_ready`、`unauthorized`、`readonly_session`、`protocol_mismatch` 四个名字已作废**：
  前三个并入 `capability_denied`（`not_ready` 就是"未握手"，见 §1），`protocol_mismatch` 并入 `version_mismatch`。
  `precondition_failed` 不接这四个里的任何一个：它只表示引擎的**状态机**不允许这次操作。

### 3.1 可重试性（`is_retryable`）

`specs/protocol.toml` 每条 `[[error]]` 都有一个 `retry` 字段，取值
`never` / `after_fix` / `after_refresh` / `with_token` / `once` / `maybe` / `with_backoff` / `later`。
控制面据此决定要不要重发，判定规则只有一句：

> **`is_retryable` = "把同一个请求原样再发一次，有没有可能成功"。**

不是"`retry` 字段不等于 `never`"。按这个口径：

| 可重试 | 不可重试 |
|---|---|
| `with_backoff`（-32002 busy）、`maybe`（-32001 timeout）、`once`（-32603 internal_error）、`later`（-32013 quota_exceeded） | `never`（含 `-32003 capability_denied`）、`after_fix`（`-32602 invalid_params`、`-32007 not_found`）、`after_refresh`（`-32006 stale_handle`、`-32014 conflict`）、`with_token`（`-32012 confirmation_required`） |

**反例（这条写错的代价）**：`stale_handle` 的 `retry` 是 `after_refresh`——必须先刷新句柄再重发。
若按"`retry != never` 就可重试"实现，就会把同一条已失效的句柄原样重发；把它交给 LLM 做重试，
LLM 会在一个永不成功的调用上重试到超时（或者更糟：重试到上下文烧完），而真正的修法
（重新用 `scene.node.get` / `scene.node.find` 拿新句柄）一次都没被尝试过。`invalid_params`、`confirmation_required`
同理：前者要先改参数，后者要先取 `confirm_token`，原地重发都是纯浪费。

实现见 `control-plane/crates/client/src/rpc.rs` 的 `RpcError::is_retryable()`
（`matches!(self.retry(), "with_backoff" | "maybe" | "once" | "later")`）。

错误对象**必须**带 `data`，便于 agent 自我纠正：

```json
{
  "jsonrpc": "2.0", "id": 42,
  "error": {
    "code": -32602,
    "message": "invalid_params: node.set",
    "data": {
      "tool": "scene.node.set",
      "field": "property",
      "expected": "string matching ^[a-z_][a-z0-9_/]*$",
      "got": "Position",
      "hint": "属性名区分大小写；用 engine.classdb.describe 查可用属性"
    }
  }
}
```

> `hint` 不是装饰。agent 拿到 `hint` 后一次就能改对，没有 `hint` 要试 3–5 次。
> **每个错误码都要有 hint 生成逻辑**，这是体验分水岭。

## 4. 工具发现

### `tools.list`
```json
{ "jsonrpc": "2.0", "id": 2, "method": "tools.list", "params": {} }
```
```json
{
  "jsonrpc": "2.0", "id": 2,
  "result": {
    "etag": "t1-8a3f2d41",
    "count": 2,
    "tools": [
      {
        "name": "scene.node.create",
        "summary": "在指定父节点下创建节点",
        "capability": "scene.write",
        "tier": "T1",
        "undo": true,
        "dry_run": false,
        "async": false,
        "params": [
          { "name": "parent", "type": "int", "required": true, "description": "父节点句柄(ObjectID)", "min": 1 },
          { "name": "type", "type": "string", "required": true, "description": "ClassDB 类名，如 Node3D" }
        ]
      },
      { "name": "scene.tree.get", "summary": "取场景树", "capability": "scene.read", "tier": "T1", "undo": false, "dry_run": false, "async": false, "params": [] }
    ]
  }
}
```

### 谁出现在 `tools.list` 里（三道门槛）

工具进不进这个列表，要同时过两道门槛，缺一不可：

```
可见 = (会话有 "*" 或该工具的 capability)   ← 第一道：能力位（策略）
   AND (工具不需要撤销  或  撤销能力可用)   ← 第二道：撤销栈（事实）
   AND (进程类型适配)                      ← 第三道：进程类型（事实）
```

第三道按两类工具判：能力位以 `editor.` 开头的工具在**非编辑器进程**隐藏（游戏进程里它们全靠
`EditorNode` 单例，而那个单例只在编辑器启动分支创建）；能力位是 `engine.control` 或 `input` 的
`runtime` 工具在**编辑器进程**隐藏（否则会冻住/污染编辑器自己的树）。两条都是"这台进程做这件事
在事实层不可用"，所以隐藏而不是报错。

第二道是**每个写工具都要过的**：`specs/tools/*.toml` 里 `undo = true` 的工具
（`scene.node.create` / `node.delete` / `node.set` / `node.reparent` /
`signal.connect` …）在撤销栈不可用时**直接不出现**，而不是"出现但调用失败"。

- 撤销栈可用性由 runtime 在启动时判定并注入（编辑器构建 → `EditorUndoService`；
  非编辑器构建 → `NullUndoService`，`is_available() == false`）。
- 为什么是隐藏不是报错：`tools.list` 是 agent 推断自己能力边界的唯一来源。
  看得见却每次失败的工具，会被它当成网络或参数问题反复重试；看不见的工具，
  它压根不会尝试。
- 为什么这道门槛排在能力位之后：能力位回答"你被允许做什么"，撤销栈回答
  "这个引擎现在能不能撤"。策略允许而事实不具备时仍然不可写——没有撤销的写
  工具给 LLM 用是危险的，一次误删就回不来。

这条规则对 `etag` 有直接影响：**撤销能力变化会让可见集合变化，从而让 etag 变化**。
客户端不需要特殊处理，照常拿旧 etag 请求即可，对不上就会收到完整清单。

`detail` 三档，**默认 `params`**：

| detail | `tools` 数组元素 | 用途 |
|---|---|---|
| `names` | 裸字符串 `"scene.node.create"` | 只确认某工具在不在，最省带宽 |
| `params`（默认） | 对象（见下） | 握手后第一件事：能调什么、要传什么 |
| `schema` | 与 `params` **同形** | 同上；schema 字段按契约暂省略，完整 draft-07 schema 走 `tools.schema` |

每项形状（`detail=params`，实现见 `dispatch/dispatcher.cpp` 的 `_tool_entry`）：

```json
{
  "name": "scene.node.create",
  "summary": "在指定父节点下创建节点",
  "capability": "scene.write",
  "tier": "T1",
  "undo": true,
  "dry_run": false,
  "async": false,
  "params": [
    { "name": "parent", "type": "int", "required": true, "description": "父节点句柄(ObjectID)", "min": 1 },
    { "name": "type", "type": "string", "required": true, "description": "ClassDB 类名，如 Node3D" },
    { "name": "name", "type": "string", "required": false, "description": "节点名" }
  ]
}
```

三条容易写错的细节：

- **`capability` 是单值字符串**，不是能力组数组。可见性仍按能力位过滤，但每个工具只声明一个主能力位。
- **`tier` 缺省是空字符串**，不是补一个 `"T1"`：编出来的层级会让 agent 误判"这工具敢不敢直接调"。
- **`default` 只在声明里真有默认值时出现**；`min`/`max` 只对 `int` 且确实设了边界时出现
  （`handle` 那种引擎内部对象号没有"合法区间"，报了只是噪音）。

`detail` 取三档以外的值 → `-32602 invalid_params`，`data.param = "detail"`，message 形如
`detail 只允许 names | params | schema`。

### `etag` / `unchanged`

`tools.list` 带 `etag` 且与当前可见集合的 etag 相同时，**只回**：

```json
{ "jsonrpc": "2.0", "id": 3, "result": { "unchanged": true, "etag": "t1-8a3f2d41" } }
```

**这里刻意不带 `tools`/`count`**：这两个字段一出现，调用方就得判断"是空集合还是没重算"，
而 `unchanged` 的语义本来就是"沿用你手里那份"。etag 由工具集合与可见性算出（FNV-1a 32 位），
工具名顺序稳定是 etag 稳定的前提。

## 5. 调用

**唯一入口是 `tools.call`**。工具名是它的参数，不是 RPC 方法名——直接发
`{"method": "scene.node.create"}` 会落到方法兜底分支回 `-32601 method_not_found`
（真机实测）。这个名字与工具名分层的设计是刻意的：RPC 方法是**永远存在**的协议面
（`agent.*`、`tools.*`、`$/cancel`），工具是**随能力位变化**的业务面，两者混在一起
会让"方法不存在"与"工具不可见"变成同一个错误。

```json
{
  "jsonrpc": "2.0", "id": 42,
  "method": "tools.call",
  "params": {
    "name": "scene.node.create",
    "args": { "parent": 1234567, "type": "Node3D", "name": "Enemy", "properties": { "position": [0,0,0] } }
  }
}
```
```json
{ "jsonrpc": "2.0", "id": 42,
  "result": { "ok": true, "ms": 3, "undo_seq": 7, "dry_run": false,
              "result": { "handles": [2345678], "paths": ["/root/Main/Enemy"] } } }
```

### `tools.call` 自己这一层的参数（与工具的 `args` 分开）

| 参数 | 类型 | 说明 |
|---|---|---|
| `name` | string | 工具全名（点分）。必须出现在 `tools.list` 里 |
| `args` | object | **工具自己的**参数，按 spec 校验，未知键一律 `-32602` |
| `dry_run` | bool | 预演：只算计划不落副作用。工具不支持时 `-32602` |
| `timeout_ms` | int | 超时（1..30000）。**事后判定**，不抢占；超时会回 `-32001` 且带 `interrupted` |
| `confirm` | string | 确认门 token，只在「客户端刚收到 `-32012`」时用 |

**为什么这些必须在 `tools.call` 层而不是工具的 `args` 里**：它们对所有工具语义相同，
写进每个工具的 spec 就等于把同一份契约抄 64 遍，且必然有一份写错。实测踩过两次——
工具自己声明 `dry_run` 参数后，外层 `dry_run` 与内层 `args.dry_run` 会打架；
`confirm` 内层声明则会让 token 校验绕不过去。

**`args` 而不是位置参数**：全部用具名对象。理由：可校验、可省略、可演进、agent 不易错位。

### 批量
```json
[
  { "jsonrpc": "2.0", "id": 43, "method": "tools.call",
    "params": { "name": "scene.node.create", "args": { … } } },
  { "jsonrpc": "2.0", "id": 44, "method": "tools.call",
    "params": { "name": "scene.node.set", "args": { … } } }
]
```
- 批量内**顺序执行**（不是并行），因为写操作有依赖
- 上限 64（`specs/capabilities.toml` 的 `max_batch_size`）
- 批量内每个请求**独立成败**：一条失败（含工具名写错回 `-32005`）不影响其余，
  响应数组里按 `id` 一一对应（真机实测）
- **没有跨请求回滚**：第 3 条失败不会撤掉前 2 条。要原子性用 `tools.batch`（见下）；
  顶层数组批量只做"少一次往返"，不做事务。这是刻意写清的边界

### `tools.batch`（一次请求里串行执行多条调用，可原子回滚）

顶层数组批量（上一节）只省往返，**没有事务**。要回滚就用这个方法——它不是工具，是 RPC 方法。

```
tools.batch { calls: [{name, args?, dry_run?}, …], atomic?: bool = true }
         → { results, applied, rolled_back, rolled_back_count, non_undoable, stopped_at, partial }
```

| 字段 | 形状 |
|---|---|
| `calls` | 数组，**1..32** 条。`name`（必填，工具全名）、`args`（选填，走与 `tools.call` 同一套 schema 校验）、`dry_run`（选填，逐条透传） |
| `atomic` | bool，默认 `true`；`false` 时只跑不回滚 |
| `results[i]` | 与单次 `tools.call` 回包**同形**（`ok` / `ms` / `undo_seq` / `result` / `error`） |
| `stopped_at` | fail-fast 停下的下标；全部成功时等于 `calls` 长度 |
| `applied` | 回滚前成功生效的条数；净生效 = `applied - rolled_back_count` |
| `rolled_back` / `rolled_back_count` | 回滚是否成功、撤掉了几条 |
| `non_undoable` | 撤不回来的下标数组（`rolled_back=false` 时非空） |
| `partial` | 批里既有生效又有失败；用来区分"没东西可回滚"与"回滚被否决" |

三条限制（都是刻意的，别当成待修）：

1. **fail-fast**：第一条失败就停，后面的**不执行**，`stopped_at` 给出下标。没有"跳过继续"。
2. **回滚靠 `editor.undo` 工具**：批处理按名字调它，不走 dispatch 直连撤销服务——因为要复跑
   整条 `tools.call` 路径才能复用确认门与撤销栈。所以只有声明 `undo = true`、且真产生了撤销
   步骤的调用撤得回来。**`undo = false` 的工具（如 `fs.write`、`script.test_run`）不可回滚**：
   已成功步骤里只要有一条撤不回来，整次回滚就被否决——`rolled_back = false`、
   `rolled_back_count = 0`、下标进 `non_undoable`、`partial = true`，**不做尽力回滚**
   （"撤一半"比不撤更难收拾）。
3. **批内元素没有 `confirm` 键**：确认门靠 `tools.call` 信封层的 `params.confirm` 与 `-32012`
   往返，批里没地方放 token。所以需要确认门的工具在批里**必然**以 `-32012` 失败，
   **不会中途停下来等签字**。要签字的操作单独走一次 `tools.call`。

错误面只有一条：信封或参数本身不成立（`calls` 为空或超 32、缺 `name`、`args` 不是对象）→
`-32602`，**整批不执行**。**某条工具调用失败不是 RPC 错误**——顶层仍然成功回包，
失败细节在 `results[i].error` 里。

## 6. 取消与进度

### 取消（通知）
```json
{ "jsonrpc": "2.0", "method": "$/cancel", "params": { "id": 42 } }
```
被取消的请求最终回 `-32004 cancelled`。

### 进度（通知，服务端 → 客户端）
```json
{ "jsonrpc": "2.0", "method": "$/progress", "params": { "id": 42, "done": 300, "total": 1000, "note": "creating nodes" } }
```

长任务（导入资源、批量生成、build）**必须**发进度。没有进度的事件流在 agent 那边
等价于卡死——它会超时重试，然后你收到两次半成品。

## 6.1 引擎内 LLM 循环（`agent.llm.*`）

引擎**自己**能跑一个模型循环：取工具列表 → 请求模型 → 执行模型点名的工具 → 把结果
喂回去 → 直到模型不再调用工具。实现在 `engine/modules/agenthost/dispatch/dispatcher_llm.cpp`，
HTTP/SSE 在 `dispatch/llm_stream.cpp`（用 `core/io/http_client.h` + `TLSOptions`，**零新增依赖**）。

为什么要放进引擎而不是外部进程：外部进程要自己解决 HTTPS/TLS（控制面是零第三方依赖的
Rust，没有 TLS 代码），还多一跳 WebSocket 序列化；而引擎的模块构建里已经有 mbedtls 与
`HTTPClient`，编辑器本身也在四处用 `HTTPRequest`。

四条方法，`theme=llm`：

| 方法 | 参数 | 回包 |
|---|---|---|
| `agent.llm.config` | `endpoint` / `model` / `api_key`（字符串，可只给其中几个）/ `max_steps`（1..50）/ `max_tokens` / `timeout_sec` / `vision_mode`（`auto|always|never`）/ `max_images_per_step`（1..16） | `{config}`，形状见下 |
| `agent.llm.start` | `prompt`（必填、非空）/ `max_steps`（可选，覆盖配置）/ `allow_danger`（bool） | `{run_id, steps}` |
| `agent.llm.state` | `limit`（transcript 条数，默认 40） | `{running, run_id, step, max_steps, transcript, final_text, error, usage, images_sent, config}` |
| `agent.llm.cancel` | `run_id`（可选，只作校验） | `{cancelled}` |

`config` 的回包**永不含 api_key 明文**，只有 `api_key_set`：

```json
{"configured": true, "api_key_set": true, "endpoint": "https://…/v1/chat/completions",
 "model": "…", "max_steps": 12, "max_tokens": 4096, "timeout_sec": 120.0,
 "vision_mode": "auto", "max_images_per_step": 4}
```

几条契约：

- **每帧只推一步**。`llm_tick()` 挂在 `Dispatcher::on_frame` 里，每帧最多处理 8 个 socket
  步骤（`kMaxPollStepsPerFrame`），一帧读 4096 字节。所以模型慢的时候编辑器不会卡——
  循环是"帧驱动的状态机"，不是阻塞调用。
- **配置三件套缺一不可**（`endpoint`/`model`/`api_key`）。缺了 `agent.llm.start` 回
  `-32011 precondition_failed` + `data.fix` 指向该改哪里。
- **工具列表按调用方能力位过滤**。`agent.llm.start` 要求发起方有 15 个写/危险能力位之一，
  否则 `-32003 capability_denied` + `data.need_any_of`。T3 工具只在 `allow_danger=true`
  且发起方有危险位时才进模型可见列表——**未授权的工具名模型根本看不到**，不是看到了再拒。
- **危险工具由循环自己签字**。模型点名 T3 工具时，`_llm_execute_tool` 会拿到
  `-32012 confirmation_required`，然后调 `_issue_confirm` 签一张票、带上 `params.confirm`
  重试一次。这是唯一允许绕过确认门的路径，前提是 `allow_danger=true` 且能力位齐——等于
  "用户把危险档交给了模型"。
- **工具名在模型侧是下划线**（`scene.node.create` → `scene_node_create`），回程走
  `llm_fn_map_` 查表，不靠字符串反推（`editor_ui.selection.get` 反推会变成不存在的
  `editor.ui.selection.get`）。
- **上下文裁剪**：保留 system + 首条 user + 最近 12 条消息；transcript 上限 200 条。
- **视觉路由与预算**：`vision_mode=auto`（默认）只把两个截图工具的结果转 `image_url`；
  `always` 对任何带 `base64`+`width`+`height` 的结果都转；`never` 一律不转，工具消息里
  只留 `image_omitted` 原因。每步最多 `max_images_per_step` 张，超出同样留原因、不静默丢。
  无论发不发图，base64 都会从文本消息里摘掉。
- **工具结果有两条通道**。文本结果照旧 `JSON::stringify` 后在 6000 字符处截断
  （`llm_protocol.cpp`）。截图类结果（回包同时有 `base64` + `width` + `height`，
  两个截图工具都满足）走视觉通道：文本里摘掉 base64（只留尺寸与"见图片块"），
  base64 作为**下一条 user 消息**的 `image_url` 内容块发给模型。为什么不塞进
  `role=tool`：OpenAI 的 tool 消息只收文本，图片放 tool 里是各家兼容实现的私约，
  标准端点会直接 400（真机验证过两种形状，标准形状可用）。
- **图片只活一轮**：模型看过之后（下一轮响应到达时）`image_url` 立刻被换成一行
  占位文本。否则每一步都会把整张 base64 重发一遍，几轮就把上下文与 token 烧穿。
  `agent.llm.state` 的 `images_sent` 是本轮真正发出去的图片张数——测"模型看得到
  截图"时它是独立判据，不看模型自述。
- **配置落盘由 runtime 负责**（`dispatch/` 碰不到 `EditorSettings`，它的 forbidden 里有
  editor）。面板或 `agent.llm.config` 改动 30 帧后写进
  `EditorSettings` 的 `agenthost/llm/{endpoint,model,api_key,max_steps,max_tokens,timeout_sec,vision_mode,max_images_per_step}`，
  **api_key 是明文的**（用户级设置文件，不进仓库、不进 dist）。

编辑器面板（右下角 "Agent" dock）就是这个循环的前端：输入框 + 危险授权勾选框 + 对话区。

## 7. MCP 映射（控制面负责）

MCP 是 JSON-RPC 2.0 的一个子集 + 约定。映射是机械的：

| MCP | 引擎侧 |
|---|---|
| `initialize` | `agent.hello`（stdio 在进程启动时已握手；SSE 每个 MCP 会话复用同一条已握手连接） |
| `tools/list` | `tools.list {detail:"params"}`，参数数组直接转 JSON Schema；带 etag 时用本地缓存 |
| `tools/call {name, arguments}` | `tools.call {name, args}` |
| `notifications/message` | `scene.changed` / `scene.file_changed` / `editor.selection_changed` / `editor.state_changed` / `log` / `task.*` 等事件，按已授予能力位过滤 |
| `resources/list` | `resource.list {path:"res://", recursive:true, limit:500}` |
| `resources/read {uri}` | `fs.read {path}`；文本进 `contents[].text`，二进制进 `contents[].blob`（base64） |

传输有两种：stdio（一行一条 JSON）与 SSE（`GET /sse` 建流、`POST /messages?session_id=…`
送请求、结果与事件从流里回）。SSE 的 uri 用 `godot://res/...` / `godot://user/...`，
解码后仍走引擎的路径沙箱；`..`、反斜杠、绝对路径一律在 MCP 层就拒绝。

所以引擎**不需要知道 MCP**。控制面是唯一知道两边的地方。
这也是为什么引擎侧的工具名（当前 spec 已登记 78 个）在 MCP 侧看起来"就是 MCP"。

## 8. 二进制帧（大块数据）

WebSocket 二进制帧，**17 字节固定头 + payload**：

```
byte 0     : u8  kind     0x01 blob_start  0x02 blob_chunk  0x03 blob_end  0x04 screenshot
byte 1-8   : u64 stream_id
byte 9-12  : u32 total_len      整块数据的字节数（blob_start 时给出，chunk 帧沿用）
byte 13-16 : u32 chunk_offset   本帧 payload 在整块里的偏移
byte 17..  : payload
```

字节布局的权威定义在 `specs/protocol.toml` 的 `[binary] header_layout`——别在这里"顺手改个字段名"。
多字节整数一律大端；`total_len` 是整块字节数，`chunk_offset` 是本帧 payload 在整块里的偏移。

配套约定：请求时 `params` 里加 `"blob": true`（`specs/protocol.toml` 的 `tools.call` 参数表已登记），
结果里放 `{ "__bin__": 7, "bytes": 204800 }`，客户端按 `__bin__` 的流 id 收
`blob_start` / `blob_chunk` / `blob_end`，到 `blob_end` 拼装完整。
**超过 64 KiB 一律走二进制**（`binary_threshold = 65536`），不要 base64。
多字节整数一律**大端**（网络字节序）；非 `blob=true` 的旧路径不变，仍返回 base64。

> **实现状态：已接。** `tools.call` 的 `blob=true` 会把结果里超过阈值的
> `base64`（截图）或 `content` + `encoding=base64`（`fs.read` 二进制）替换成
> `__bin__` / `bytes`，JSON 先发、随后按 64 KiB 发二进制帧；工具本身不再放
> 空串占位。Rust 客户端有 `take_binary_stream` / `read_binary_stream`，
> Python 测试客户端有 `read_binary`。

理由：base64 膨胀 33%，且解析要额外一遍拷贝。截图 1920×1080 PNG 约 2–4 MB，
base64 后 3–6 MB 字符串，Godot 的 `JSON` 解析这种量级会很痛。

## 9. 心跳与超时

三个超时都写死在 `specs/protocol.toml` 的 `[connection]` 里，不要凭印象改：

- **握手超时 5 s**（`handshake_timeout_ms`）：连上后不完成 `agent.hello` 就断开
- **心跳 60 s**（`heartbeat_ms`）：任意方向任意帧都算活着；客户端用任意请求保活即可。
  为什么是 60 s 而不是 15 s：心跳判定跑在 `wslay_event_recv()` **之前**
  （`D:\Godot\modules\websocket\wsl_peer.cpp:709-731`，`recv` 在 `:732`），而 `poll()` 挂在主线程每帧——
  主线程只要停顿超过 2×心跳（加载大场景、导入资源、调试器断点），活着的客户端就会被当成死连接硬关。
  15 s 只给 30 s 容错窗口，实测不够。**M4 把 IO 搬进独立线程后回落到 15000。**
- **空闲超时 120 s**（`idle_timeout_ms`）无任何帧 → 服务端关闭 peer
- 心跳不消耗序号，不进事件流

协议**没有** `agent.ping` 方法：保活用任意请求（`agent.stats` 最省），少一个方法就少一处状态要维护。

### 握手期违规怎么处理

规范原来只说"`agent.hello` 必须是第一个请求"，没说违规了怎么回——写测试时这条空白立刻变成分歧（有的实现直接断连，有的回错误）。现在定死，机器可读版本在 `specs/protocol.toml` 的 `[connection]`：

| 项 | 值 | 含义 |
|---|---|---|
| `unauthenticated_methods` | `["agent.hello"]` | 未握手的连接只允许调这个 |
| `pre_handshake_error` | `-32003` | 违规时的错误码（`capability_denied`） |
| `pre_handshake_policy` | `reply_then_close` | **先回错误，再断开** |

为什么不是"直接断连"：直接断连时客户端拿不到原因，agent 会以为是网络抖动并重试；回 `-32003` 它才知道自己漏了握手。这是"错误信息要能改变下一次行为"这条原则的具体应用。

## 10. 参数校验语义

`specs/tools/*.toml` 给每个参数写了 `min`/`max`，但"超界怎么办"原来也是空白。现在定死（`specs/protocol.toml` 的 `[params]`）：

| 情况 | 行为 | 为什么 |
|---|---|---|
| 数值超出 `min`/`max` | 回 `-32602 invalid_params`，**不夹取** | 静默夹取会让 agent 以为自己看到了完整场景树（`depth=99` 实际给 8 层），基于不完整数据的后续判断会连错一串 |
| **例外：`limit` 超出上限** | 截断结果并置 `truncated=true` | "结果太多"是有效信息，不是调用方的错误 |
| 未知参数名 | 回 `-32602`，**不忽略** | 忽略会让 `{ "node": 12 }` 这种拼写错误静默变成"用默认值"，比报错难查得多 |
| 显式 `null` | 等同省略，取默认值 | `null` 在 JSON 里通常表示"我没有这个值"，不该被当作非法 |

`reject` 而不是 `clamp` 是刻意的：**agent 的失败要失败得明显**。一次明确的 `-32602` 加一句 hint，比一个"看起来成功但数据不全"的响应便宜得多。

### 10.1 数字归一化（实现细节泄漏进协议的地方）

Godot 的 JSON 解析器把**每一个** JSON 数字都存成 `Variant::FLOAT`
（`D:\Godot\core\io\json.cpp:391-396` 用 `String::to_float()` 读成 double，随后直接塞进 Variant，
全程没有"这个数字没有小数点所以它是整数"的判断）。所以客户端发：

```json
{ "jsonrpc": "2.0", "id": 1, "method": "tools.call",
  "params": { "name": "scene.tree.get", "args": { "depth": 2 } } }
```

到校验层时 `id` 是 `FLOAT 1.0`、`depth` 是 `FLOAT 2.0`。如果校验层写 `v.type == INT` 就拒绝，
那么**每一个合法的整数参数都会被判成类型错误**，包括 JSON-RPC 的 `id` 本身——那时连错误响应都发不回去，
客户端只会看到 5 秒后连接被关。

所以协议在**分类之前**先归一化一次：

> 恰好是整数、且 `|v| ≤ 2^53` 的浮点，归一化成 INT；其余浮点仍是浮点（`2.5` 照旧按类型错误拒绝）。

- 因此 `"id": 1`、`"depth": 2` 能像原生整数一样工作；`"depth": 2.5` 仍然被 `-32602` 拒绝。
- 边界取 **2^53**（`9007199254740992`）：这是 double 能精确表示连续整数的上限，超过它就有精度风险，
  一律按"不是整数"处理。
- 输出侧对称处理：把"看起来是整数的 FLOAT"归一化回 INT，线上看到的是 `"id": 1` 而不是 `"id": 1.0`；
  带小数部分的原样返回（JSON-RPC §4 允许 Number 型 `id`，我们不该改写它的值，只该去掉无意义的 `.0`）。
- 机器可读版本在 `specs/protocol.toml` 的 `[params]`：`json_numbers_parse_as_float` 与
  `json_integral_float_max`。

**这是实现细节泄漏进协议的地方**：客户端不必知道这条（它照常发 JSON 数字就行），
但**写协议的人必须知道**——任何"服务端收到的数字是 INT 还是 FLOAT"的断言都会错，别据此写规范。
引擎侧实现见 `dispatch/tool_registry.h` 的 `coerce_int()` / `normalize_json_integer()`：
凡语义是整数的入参一律过 `coerce_int()`，不许直接比 `INT`。

## 11. 事件（引擎 → 客户端，通知）

```json
{ "jsonrpc": "2.0", "method": "scene.changed",
  "params": { "seq": 10231, "kind": "node_added", "path": "/root/Main/Enemy", "handle": 2345678 } }
```

**共 9 个事件，与 `specs/protocol.toml` 的 `[[event]]` 一一对应**：

| 事件 | 何时 | 可丢弃 |
|---|---|---|
| `scene.changed` | 节点增删/改名/换父（同一 action 内的属性变更可合并进来） | 否 |
| `scene.file_changed` | 场景文件在磁盘上被外部改动 | 否 |
| `editor.selection_changed` | 编辑器选择变化 | 是 |
| `editor.state_changed` | 编辑器状态变化（打开/保存/运行/退出） | 是 |
| `engine.ready` | 引擎初始化完成、工具可用 | 否 |
| `engine.shutting_down` | 引擎即将退出 | 否 |
| `log` | 引擎日志 / `print` | 是（限量） |
| `task.progress` | 长任务进度（分片任务每片一次） | 是（可合并） |
| `task.finished` | 长任务结束（成功/失败/取消） | 否 |

**九条事件在 2026-11-17 都有采集源**，`agent.subscribe` 回包的 `unavailable`
正常是空数组。最后两条补齐的是 `task.progress` / `task.finished`：它们由
`event/task_queue.cpp` 的帧切片队列产生（不是工作线程——模块要碰的 `Node*`、
`EditorFileSystem`、撤销栈只有主线程安全，"异步"在这里指不阻塞单次调用返回）。
首位生产者是 `resource.reimport` 的 `params.async = true`：立刻回
`{task_id, queued, count, chunks}`，随后每推进一片发一条 `task.progress`
（`id/done/total/phase`），结束发一条 `task.finished`（`id/ok/ms`，失败才带
`error`）。队列上限 8 个任务、每帧 2 ms 预算；满了新的 `async` 请求回
`-32013 quota_exceeded` 并在 `data.fix` 里说明。

订阅用 `agent.subscribe {events: [...]}`，退订用 `agent.unsubscribe`。
不认识的事件名不报错，进回包的 `ignored`；订阅了但没有采集源才进 `unavailable`。
事件通知帧**没有 `id`**：`{"jsonrpc":"2.0","method":"<事件名>","params":{...}}`。

> `params` 里带 `seq` 单调递增——这是 `specs/protocol.toml` 的**设计目标**，
> 当前实现（`event/event_hub.cpp`）在 `scene.changed` 上给了 `seq`，其它事件
> 的形状各自不同（例如 `task.progress` 用 `id/done/total`、`engine.ready` 用
> `version/mode/port`）。把 `seq` 当成所有事件都有的字段会读不到。

**断线重连的补发尚未进入 spec**：`resume_from_seq` + 环形缓冲是设计目标，
`specs/protocol.toml` 里还没有对应字段。M0 先按"重连后重新全量拉状态"实现；
补发字段落进 spec 前，不要对外承诺增量补发。**不要假装同步成功。**

## 12. 版本化纪律

1. 新增字段 → 可选，不升 minor。
2. 新增方法 → 升 minor。
3. 改字段语义 / 删字段 / 改名 → 升 major，且旧 major 保留一个大版本周期。
4. `specs/protocol.toml` 是唯一事实来源；文档是它的解释。
5. 任何协议改动必须附带 `tests/golden/protocol/*.json` 的请求/响应样本，
   两端 CI 都拿它跑。

## 13. 为什么不用 gRPC / Cap'n Proto / 自定义二进制

| 方案 | 为什么不用 |
|---|---|
| gRPC | 要 protobuf 工具链 + HTTP/2；引擎侧没有现成 HTTP/2 服务端；MCP 也不用它 |
| Cap'n Proto / FlatBuffers | 零拷贝很香，但 schema 要单独维护一套 IDL，和 ClassDB 反射打架 |
| 纯自定义二进制 | 调试成本爆炸；agent 看不到明文就没法自我纠正 |
| msgpack | 好，但 MCP 不用；作为 §8 的将来选项保留 |

**JSON 的"慢"在这个场景不是瓶颈**：控制消息 < 8KB，解析在几十微秒量级；
真正的瓶颈是 LLM 往返。所以选**可读、可调试、MCP 原生**。