<!-- dir
purpose: MCP 服务端实现：stdio/SSE 传输、工具名映射、JSON Schema 生成、resources 与事件转发
owner: control-plane
layer: 4
depends: [protocol, client, schema]
forbidden: [engine, tools, specs, docs]
file_types: [.rs, .md]
max_files: 20
-->
# mcp/src/ — 按"一件事一个文件"切

| 文件 | 一件事 | 关键类型 |
|---|---|---|
| `lib.rs` | 门面与默认能力位 | `DEFAULT_READ_CAPABILITIES`、`default_capabilities()` |
| `names.rs` | 点分名 ↔ MCP 名的双向表 | `NameMap`、`to_mcp()` |
| `engine.rs` | 引擎调用抽象与实现 | `EngineLike`、`ClientEngine`、`RawTool`、`ToolsPage` |
| `schema.rs` | 参数数组 → JSON Schema | `input_schema()`、`description()` |
| `truncate.rs` | 结果长度管理 | `fit()`、`Truncation` |
| `server.rs` | MCP 方法分发（与传输无关） | `McpServer`、`ServerConfig`、`McpError` |
| `stdio.rs` | stdio 传输 | `serve_stdio()` |
| `sse.rs` | SSE 传输（HTTP/1.1 手写） | `serve_sse()`、`start_sse()`、`subscribed_events()` |
| `main.rs` | 命令行入口 | `Args`、`parse_args()` |

拆分理由：`server.rs` 是唯一知道"MCP 有哪些方法"的文件，其余都是**被它调用、可单独测试**的纯函数或小类型。
`stdio.rs` 只负责"读一行、写一行"，不含任何协议语义——这样换 SSE 传输时，`server.rs` 一行不用改。

## 两条不能违反的约定

1. **stdout 只有协议帧**。所有日志走 `eprintln!`。一旦有别的输出，客户端立刻报解析错误，
   而且错因看起来在协议上、实际在调试输出里。
2. **错误码取 `agenthost_protocol::ErrorCode`，不写字面量**。`-32602` 与 `-32002` 长得像、
   含义完全不同；生成物里的常量改名时能一起编译失败，字面量不会。

## 测试为什么不连真引擎

`server.rs` 与 `engine.rs` 都通过 `EngineLike` 隔离，测试用 `FakeEngine` 直接给回包。
真引擎测试在 `tests/integration/`（Python），分两层是为了让 crate 测试
不依赖 150MB 的编辑器二进制和 3 秒启动时间。

跑：`cargo test -p agenthost-mcp --offline`