//! `agenthost-mcp`——把 Godot 编辑器里的 agent 工具面，翻译成 MCP。
//!
//! # 它解决什么问题
//!
//! 引擎侧讲的是自有 JSON-RPC 2.0（`agent.hello` / `tools.list` / `tools.call`），
//! 这是为了少一层解析、少一次往返。但所有 LLM 客户端讲的是 MCP。
//! 这个 crate 就是那台翻译机，**引擎完全不需要知道 MCP 存在**
//! （`docs/05-protocol.md` §7：控制面是唯一知道两边的地方）。
//!
//! ```text
//!   LLM 客户端  ──stdio(逐行 JSON)──▶  agenthost-mcp  ──WS/JSON-RPC──▶  Godot 编辑器
//!              ◀────────────────────                 ◀───────────────
//! ```
//!
//! # 三个翻译动作
//!
//! | 方向 | 动作 |
//! |---|---|
//! | 名字 | `scene.tree.get`（引擎点分） ↔ `scene_tree_get`（MCP 要求 `^[a-zA-Z0-9_-]{1,64}$`） |
//! | 形状 | `tools.list{detail:"params"}` 的参数数组 → JSON Schema（`inputSchema`） |
//! | 错误 | 引擎 `RpcError` → MCP `isError:true` 结果，**保留 `code`/`hint`**（否则 LLM 只能瞎试） |
//!
//! # 模块地图
//!
//! | 模块 | 职责 |
//! |---|---|
//! | [`names`] | 双向名表 + 撞名检测（撞名会让调用静默打到别的工具上） |
//! | [`engine`] | `EngineLike` 抽象与 WebSocket 实现（含断线重连） |
//! | [`schema`] | 参数数组 → JSON Schema（引擎为准，spec 表补边界） |
//! | [`truncate`] | 结果长度管理（在 JSON 结构上压缩，绝不切出半截 JSON） |
//! | [`server`] | MCP 方法分发（与传输无关，全部可单测） |
//! | [`stdio`] | stdio 传输：读行、写行、错误不污染协议 |
//! | [`sse`] | SSE 传输：`GET /sse` + `POST /messages` + 事件转发 |
//!
//! # 为什么依赖只有三个本地 crate
//!
//! 没有 `serde`、没有 `tokio`、没有 `mcp` SDK。理由与 `agenthost-client` 一致：
//! 构建机可能上不了网，而 MCP 的 stdio 传输是"一行一条 JSON"，
//! 同步 std 线程足够了。要理解协议就别包一层现成 SDK。

pub mod engine;
pub mod names;
pub mod schema;
pub mod server;
pub mod sse;
pub mod stdio;
pub mod truncate;

pub use engine::{ClientEngine, EngineLike, RawParam, RawTool, SharedEngine, ToolsPage};
pub use names::{NameMap, to_mcp};
pub use server::{McpServer, McpTool, ServerConfig, SUPPORTED_PROTOCOL_VERSIONS};
pub use sse::{serve_sse, start_sse, subscribed_events};
pub use truncate::{Truncation, fit};

/// 默认申请的能力位：六个只读能力，**绝不申请写能力**。
///
/// 写工具（`scene.node.create` 等）在引擎侧要求 `*.write` 能力位，
/// 而拿到能力位的前提是引擎用 `--agent-write` 启动。MCP 这一层不替用户做这个决定：
/// 让一个 LLM 默认就能改你的场景，是一件必须显式开启的事。
pub const DEFAULT_READ_CAPABILITIES: [&str; 6] = [
    "scene.read",
    "resource.read",
    "fs.read",
    "render.read",
    "script.read",
    "engine.read",
];

/// 把默认能力位转成 `HelloParams` 需要的 `&[&str]`。
pub fn default_capabilities() -> Vec<&'static str> {
    DEFAULT_READ_CAPABILITIES.to_vec()
}