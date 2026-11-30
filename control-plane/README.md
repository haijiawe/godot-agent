<!--
dir
purpose: Rust 控制面：协议客户端、MCP 适配、schema 生成、agentctl CLI
owner: control-plane
layer: 4
depends: [specs]
forbidden: [engine, docs]
-->
# control-plane/ — 引擎外的控制面

一个**独立进程**，把引擎里的 agent 模块接给外部世界（主要是 LLM 和 MCP 客户端）。

## 为什么它不在引擎里

| 理由 | 说明 |
|---|---|
| 崩溃隔离 | 控制面 panic 时编辑器还活着，用户的工作不丢 |
| 可替换 | 协议不变的前提下，可以整个用 Go 重写（见 [../adr/0004](../adr/0004-rust-control-plane.md)） |
| 不用重编译引擎 | 改 MCP 适配层不需要重新编译 200MB 的编辑器 |
| 输入不可信 | HTTP/WS/stdio 的解析放在引擎进程外，攻击面与编辑器隔离 |

**注意：不是因为性能。** 控制面的性能从来不是瓶颈——瓶颈是"是否在主线程 C++ 直调"
和"一次往返能不能干完"。任何声称"控制面要用 Go/Rust 才快"的说法都要先看
[../docs/08](../docs/08-performance.md) 的三段时间模型。

## crate 划分

| crate | 职责 | 依赖 |
|---|---|---|
| `protocol` | 从 `specs/protocol.toml` **生成**的类型镜像 | 无 |
| `client` | WS 连接、重连、批量、取消、结果聚合 | `protocol` |
| `schema` | 工具定义 → LLM function-calling JSON Schema | `protocol` |
| `mcp` | MCP server：`tools/list`、`tools/call`，stdio / SSE | `protocol`、`client`、`schema` |
| `agentctl` | 命令行调试：`ping`/`list`/`call`/`watch`/`batch` | `protocol`、`client` |

**`protocol` 是生成物，不允许手写逻辑。** 生成器读 `specs/protocol.toml`，
输出 `crates/protocol/src/generated.rs`。这样错误码、方法名在两侧天然一致。

## 数据流

```
LLM / MCP 客户端
      │  MCP: tools/list, tools/call（stdio 或 SSE）
      ▼
   crates/mcp  ── schema 化 ──▶  crates/schema
      │
      │  JSON-RPC 2.0 over WebSocket（默认 ws://127.0.0.1:4141）
      ▼
   crates/client
      │
      ▼
   引擎内 agenthost 模块
```

## 常用命令

```powershell
cargo build --release                    # 全部 crate
cargo test -p schema                     # 工具定义语义检查
cargo run -p agentctl -- ping            # 探活
cargo run -p agentctl -- list            # 列工具
cargo run -p agentctl -- call scene.tree.get --depth 2
cargo run -p mcp -- --transport stdio    # 起 MCP server
```

## 硬约束

- **不直接读写项目文件。** 文件操作一律走引擎侧的 `fs.*` 工具——
  否则路径沙箱、撤销、审计都会绕过。
- **不实现业务逻辑。** 这里只做协议转换和 schema 生成。想加功能先去
  `specs/tools/` 定义工具，在引擎侧实现。
- **`forbidden: engine`** 指不 `include`/不链接引擎侧代码；两侧只通过协议耦合。
- **错误码不能硬编码**，从 `protocol` 生成物取（`check-layout.py` 会扫）。

## 状态

⬜ 尚未开始（M5）。先做 [../docs/11-roadmap.md](../docs/11-roadmap.md) 的 M0–M4。