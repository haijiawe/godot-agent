<!-- dir
purpose: WS 客户端：连接、重连、批量、取消、结果聚合
owner: control-plane
layer: 2
depends: [protocol]
forbidden: [mcp, agentctl]
file_types: [.rs, .toml, .md]
max_files: 20
-->
# client/ — 连上引擎的那个客户端

一句话：**只用标准库，把 WebSocket + JSON-RPC 2.0 讲到能用的程度，好让上层（MCP 适配、CLI、测试脚本）不必关心帧和分片。**

依赖表里只有 `agenthost-protocol`（路径依赖）。没有 `tokio`、没有 `tungstenite`、没有 `serde_json`——理由见最后一节。

## 怎么用

```rust
use agenthost_client::{Call, Client, HelloParams};
use agenthost_client::json::Json;

// 1. 连上并握手（默认 localhost:4141，路径 /agent）
let mut hello = HelloParams::read_only("my-agent", "0.1.0");
let mut client = Client::connect("127.0.0.1:4141", &hello)?;

// 握手结果里有工具数量、上限、以及引擎版本
let info = client.server().expect("握手后必有");
println!("引擎 {}，模式 {}，工具 {} 个", info.engine.version, info.mode, info.tool_count);

// 2. 单个调用：params 是 JSON 对象（全部具名）
let mut params = Json::object();
params.set("depth", Json::int(3));
let tree = client.call("scene.tree.get", Some(&params))?;

// 3. 批量：顺序执行，逐条成败互不影响，返回顺序与输入一致
let results = client.batch(&[
    Call::new("scene.tree.get"),
    Call::new("editor.selection.get"),
])?;
for r in results {
    match r {
        Ok(v) => println!("ok {v}"),
        Err(e) => println!("失败 [{}] {}", e.code, e.message),
    }
}

// 4. 取消一个还在跑的调用（通知，不等响应）
client.cancel(client.last_request_id());

client.close();
```

出错时拿到的是 `RpcError`：

| 字段 | 含义 |
|---|---|
| `code` | 线上错误码，**未知码也原样保留**（未来引擎加了第 20 个码，老客户端不会把它变成 0） |
| `name()` | `snake_case` 名，未知码给 `"unknown_error"` |
| `message` / `hint` | 都来自服务端；已知码的 hint 优先用协议表里的（稳定、可翻译） |
| `retry()` | `never` / `after_fix` / `after_refresh` / `with_token` / `with_backoff` / `maybe` / `once` / `later` |
| `is_retryable()` | **只有原样重发可能成功才为真**（见下） |
| `needs_handshake` | 这条错误是不是"你还没握手" |
| `local` | 是不是客户端自己在本地判定的（没发出去） |

### 两个容易搞混的错误码

| 码 | 什么时候出现 | 上层该怎么做 |
|---|---|---|
| `capability_denied` | 当前档位不允许这个能力（默认只读档就是一个能力很窄的档） | **不要重试**。要么请用户升档，要么换一个只读工具 |
| `stale_handle` | 句柄指向的对象已经不存在（节点被删、场景被换） | **不要重试同一个句柄**。重新 `scene.node.find` 拿新句柄再来 |

这两条正是 `is_retryable()` 要说清楚的事：`stale_handle` 的 `retry()` 是 `after_refresh`，`capability_denied` 是 `never`；两者都返回 `false`。如果调用方（尤其是 LLM）把"可重试"理解成"再试一次"，它会在一个永远不会成功的调用上转到超时为止。

### 重连

```rust
use agenthost_client::{connect_with_retry, HelloParams, ReconnectPolicy};

let policy = ReconnectPolicy::default(); // 250ms 起，×2，封顶 30s，最多重试 8 次
match connect_with_retry("127.0.0.1:4141", &HelloParams::read_only("a", "0.1"), &policy) {
    Ok(client) => { /* 连上了 */ }
    Err(e) => eprintln!("放弃：试了 {} 次，最后一次是 {}", e.attempts, e.last),
}
```

放弃判据有两条，满足任一就停：**次数用完**，或**错误本身不值得重试**（握手被拒、版本不匹配、能力不足——这些再试一万次也一样）。

## 文件分工

| 文件 | 干什么 |
|---|---|
| `src/json.rs` | 最小 JSON：解析 + 序列化。整数**保持整数**（id 配对依赖这一点），对象保序，深度上限 128 |
| `src/sha1.rs` | SHA-1 + Base64，只为算 `Sec-WebSocket-Accept` |
| `src/frame.rs` | RFC 6455 帧编解码、**分片重组**、ping/pong、close 码解析 |
| `src/ws.rs` | `TcpStream` 上的客户端握手与收发，读超时可调 |
| `src/rpc.rs` | JSON-RPC 信封、id 配对、错误对象 → `RpcError` |
| `src/client.rs` | `Client` 门面、批量、通知、超时、重连策略 |
| `src/testing.rs` | 假服务端（`#[doc(hidden)]`），让测试不依赖真引擎 |
| `tests/client_integration.rs` | 19 条端到端用例，跑在假服务端上 |

## 分片为什么值得单独测

服务端完全可以把一条 300 字节的响应拆成 `text(fin=0)` + `continuation(fin=1)` 两帧发出来——RFC 允许，而且真实实现常这么干（缓冲边界）。只在 `fin=1` 时才拼的实现，在假服务端上一切正常，接到真引擎就随机拿到半条 JSON。

所以假服务端有 `fragment_replies` 开关，所有协议用例都可以在"分片模式"下再跑一遍；`frame::tests::reassembles_fragmented_message` 则直接断言三帧（含中间夹一个 ping）能拼回原文。

## 这里刻意没做什么

| 没做 | 为什么 |
|---|---|
| 异步运行时（tokio 等） | 控制面的并发是"一个客户端一个线程"，同步阻塞代码短得多；引 tokio 会把依赖树从 1 个变成几十个，还要处理 `Send`/`'static` 传染 |
| TLS | 只连本机 loopback。要跨机器必须另开一条 ADR，因为那时候"给 agent 开写权限"的性质就变了 |
| 第三方 JSON / 序列化库 | 只需要解析"我们自己的协议"这一种形状；手写 500 行换来零依赖、可离线构建、错误信息全中文可定制 |
| 二进制帧的语义解析 | 帧层能收能发，但 `__bin__` 引用与 blob 分块的重组留给上层（M1 不用二进制） |
| 自动重连（连接中途断开） | 现在只做"建连时重试"。运行中重连要处理"已发出的请求算不算失败"，等 M3 有了撤销事务再定 |
| 连接池 / 多路复用 | 一个进程一条连接就够；`max_peers` 是 4，多开没有收益 |

## 一个实测的环境坑

向 loopback 上"确定没人监听"的端口建连，在这台机器上单次就要约 **2 秒**（系统先试 IPv4-mapped 地址再回落，每次约 1 秒）。这不影响正确性，但会让"退避策略"的测试看起来像是退避失控——实际上 3 次尝试里有 6 秒是操作系统的连接尝试，退避只占 15 毫秒。写超时/重连相关的断言时要把这个算进去。

## 验证

```powershell
cargo test -p agenthost-client
```

预期：`56 passed`（单元）+ `19 passed`（集成）+ `1 passed`（文档示例），全绿且不联网、不需要引擎、不需要图形环境。