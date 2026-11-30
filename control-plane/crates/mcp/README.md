<!-- dir
purpose: MCP 适配层：tools/list、tools/call、resources、事件转发；stdio + SSE 已实现
owner: control-plane
layer: 4
depends: [protocol, client, schema]
forbidden: []
file_types: [.rs, .toml, .md]
max_files: 20
-->
# mcp/ — 把引擎的工具面翻译成 MCP

一句话：**引擎讲 JSON-RPC，LLM 客户端讲 MCP，这个 crate 是中间的翻译机。**

```text
LLM 客户端 ──stdio 逐行 JSON──▶ agenthost-mcp ──WebSocket JSON-RPC──▶ Godot 编辑器
           ◀──────────────────                ◀──────────────────────
```

引擎侧**完全不知道 MCP 存在**。这是有意的分层：引擎只认自己的 10 个方法，
换掉 MCP 版本、加 SSE 传输、接别的协议，都只动这一层。

## 三个翻译动作

| 方向 | 引擎侧 | MCP 侧 | 规则在哪 |
|---|---|---|---|
| 名字 | `scene.tree.get` | `scene_tree_get` | `[mcp] tool_name_style = "snake_case"` |
| 形状 | `tools.list{detail:"params"}` 的参数数组 | `inputSchema`（JSON Schema） | `docs/05-protocol.md` §7 |
| 错误 | `RpcError{code,hint}` | `isError:true` + 保留 `code`/`hint` | 见下"为什么错误不塞进 JSON-RPC error" |

## 我做了什么、没做什么

| 项 | 状态 | 说明 |
|---|---|---|
| stdio 传输 | ✅ 已实现 | `src/stdio.rs`，一行一条 JSON，日志全部走 stderr |
| SSE 传输 | ✅ 已实现 | `src/sse.rs`：`GET /sse` 建流、`POST /messages?session_id=…` 收请求；标准库 HTTP/1.1，不引 tokio |
| `initialize` | ✅ | 回 `serverInfo` + `capabilities.tools` + `capabilities.resources`（只读，不支持 subscribe） |
| `tools/list` | ✅ | 调引擎 `tools.list{detail:"params"}`，etag 命中时用本地缓存 |
| `tools/call` | ✅ | MCP 名反查点分名 → 引擎 `tools.call` → 信封整段序列化成文本 |
| 结果截断 | ✅ | 在 JSON 结构上压缩（截长字符串 → 裁长数组 → 兜底包裹），不切半截 JSON |
| 断线重连 | ✅ | `ClientEngine` 最多重连 5 次，指数退避，日志写 stderr |
| 事件转发 | ✅ | 独立引擎连接订阅；`scene.changed` / `log` / `task.*` 等映射成 `notifications/message`，按已授予能力位过滤 |
| `resources/*` | ✅ | `resources/list` → `resource.list`；`resources/read` → `fs.read`；只读，uri 为 `godot://res/...`，拒绝 `..` 穿越 |

## 为什么错误不塞进 JSON-RPC error

MCP 客户端（以及包在它上面的 LLM 应用）看到 JSON-RPC 层 error，普遍理解成
**"服务器有 bug"**，然后把整段错误弹给用户或直接放弃；而引擎侧错误里
最有价值的是 `hint`（"先调 tools/list 看可用工具"这类下一步提示）。

所以只有**调用方把协议用错了**（未知工具名、`arguments` 不是对象）才用
JSON-RPC error `-32602`；**工具执行失败**一律回 `result` + `isError:true`，
文本里保留 `code`/`name`/`message`/`hint`/`retry`。

## 能力位：默认只给读

`DEFAULT_READ_CAPABILITIES` 是六个只读能力（scene/resource/fs/render/script/engine 的 `.read`）。
写工具需要引擎带 `--agent-write` 启动，MCP 这一层**不替你决定**这件事——
让一个 LLM 默认能改你的场景，必须是显式选择。

## 依赖

只依赖三个本地 crate（`agenthost-protocol`、`agenthost-client`、`agenthost-schema`），
**零第三方 crate**：没有 `serde`、没有 `tokio`、没有 MCP SDK。
理由与 `crates/client` 相同——构建机可能上不了网，而 stdio 传输是同步阻塞的，
一行读、一行写、`flush`，不需要异步运行时。

## 跑起来

```text
# 1. 起引擎（另一个终端）
godot --editor --path <项目目录> --agent-port 4141

# 2. 编这个 crate
cd control-plane
cargo build -p agenthost-mcp --release

# 3a. stdio（Claude Desktop 等）
control-plane/target/release/agenthost-mcp.exe --addr 127.0.0.1:4141

# 3b. SSE（浏览器/远程 MCP 客户端）
control-plane/target/release/agenthost-mcp.exe --addr 127.0.0.1:4141 --sse 127.0.0.1:8765
# 客户端先 GET http://127.0.0.1:8765/sse 拿 endpoint，再 POST /messages?session_id=…
```

SSE 模式下每个客户端会话有独立的 `McpServer`（工具名表/etag/统计各自一份），
底层 WebSocket 共享一条；事件用第二条引擎连接订阅，不跟工具调用抢读循环。

排查顺序（按出问题概率排）：

1. `--addr` 的端口对不对（引擎日志里搜 `agenthost: listening on`）；
2. 引擎是不是 `.console.exe` 起的（GUI 版没有 stdout，看不到日志）；
3. 客户端报"Unexpected token"→ 说明有东西写了 stdout，而我们只写协议帧。