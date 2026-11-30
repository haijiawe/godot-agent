<!-- dir
purpose: crate 源码：JSON、帧、握手、RPC、Client 门面与假服务端
owner: control-plane
layer: 3
depends: []
forbidden: [mcp, agentctl, editor, undo]
file_types: [.rs, .md]
max_files: 20
-->
# client/src — 按"从字节到调用"的顺序排

读这个 crate 最好的顺序就是文件名的顺序，每一层只依赖它上面那层：

| 层 | 文件 | 只用标准库做什么 |
|---|---|---|
| 1 | `json.rs` | 解析/序列化协议里会出现的 JSON 子集 |
| 2 | `sha1.rs` | 算 `Sec-WebSocket-Accept`（SHA-1 + Base64） |
| 3 | `frame.rs` | RFC 6455 帧、分片重组、ping/pong |
| 4 | `ws.rs` | `TcpStream` 上的握手与收发 |
| 5 | `rpc.rs` | JSON-RPC 信封、id 配对、错误映射 |
| 6 | `client.rs` | `Client` 门面：调用、批量、通知、超时、重连 |
| — | `testing.rs` | 假服务端（`#[doc(hidden)]`，生产代码不需要它） |
| — | `lib.rs` | 只做 re-export，不放逻辑 |

依赖方向是**单向**的：`client.rs` 可以 `use crate::frame`，`frame.rs` 绝不能 `use crate::client`。`lib.rs` 谁也不依赖。

`testing.rs` 放在 `src/` 而不是 `tests/` 的理由：`tests/` 下每个文件是独立 crate，假服务端要被多条用例共用，放那儿就得复制或另建 helper crate。

改代码前先看 `../README.md` 的"这里刻意没做什么"——那张表说明了为什么这个目录里没有 async 运行时、没有 TLS、没有 serde。