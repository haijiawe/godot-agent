//! `agenthost-client`——引擎侧 agent 主机（`agenthost` 模块）的 Rust 客户端。
//!
//! # 它是什么
//!
//! 一个**同步、零第三方依赖**的 WebSocket + JSON-RPC 2.0 客户端。
//! 说话的对象是 Godot 编辑器里的 `AgentHost` 单例（默认 `ws://127.0.0.1:4141/agent`）。
//!
//! ```no_run
//! use agenthost_client::{Client, Call, HelloParams};
//! use agenthost_client::json::Json;
//!
//! # fn main() -> Result<(), Box<dyn std::error::Error>> {
//! let hello = HelloParams::read_only("agentctl", "0.1.0");
//! let mut client = Client::connect("127.0.0.1:4141", &hello)?;
//!
//! let tree = client.call("scene.tree.get", None)?;
//! println!("{}", tree.stringify());
//!
//! // 批量：一次往返拿多个结果，按输入顺序返回。
//! let results = client.batch(&[
//!     Call::new("scene.node.get"),
//!     Call::with_params("scene.tree.get", Json::obj([("depth", Json::int(2))])),
//! ])?;
//! for item in results {
//!     match item {
//!         Ok(value) => println!("ok: {}", value.stringify()),
//!         Err(err) => eprintln!("failed: {}", err),
//!     }
//! }
//! # Ok(())
//! # }
//! ```
//!
//! # 为什么要自己写 JSON 和 SHA-1
//!
//! 控制面要能在一个干净的工具链上 `cargo build`（不需要 `pkg-config`、openssl，
//! 也不需要能访问 crates.io）。依赖越少，"换台机器就能编"的概率越高。
//! `agenthost-protocol` 是唯一依赖，它也是零依赖的。
//!
//! # 线程模型
//!
//! 单连接、单线程、阻塞调用。控制面的典型节奏是"问一句、想一想、再问一句"，
//! 同步写起来最直白；要并发就用 `batch`，协议本来就是为减少往返设计的。
//! 需要多连接时开多个 `Client`，它们互不影响。
//!
//! # 模块地图
//!
//! | 模块 | 职责 |
//! |---|---|
//! | [`json`] | 手写 JSON 解析/序列化（保序对象、整数不丢精度） |
//! | [`sha1`] | SHA-1 与 Base64（握手用） |
//! | [`frame`] | RFC 6455 帧编解码、分片重组、控制帧 |
//! | [`ws`] | TCP + 客户端握手 + 文本/二进制消息 |
//! | [`rpc`] | JSON-RPC 信封、错误码映射、入站帧分类 |
//! | [`client`] | [`Client`]：连接、握手、调用、批量、取消、重连 |
//!
//! [`testing`] 里有一个手写的假服务端，只给测试用（`#[doc(hidden)]`）。

pub mod client;
pub mod frame;
pub mod json;
pub mod rpc;
pub mod sha1;
#[doc(hidden)]
pub mod testing;
pub mod ws;

pub use client::{
    connect_with_retry, connect_with_retry_opts, protocol_version_string, Call, Client,
    ClientError, ConnectOptions, EngineInfo, HelloParams, Limits, ReconnectError, ReconnectPolicy,
    ServerInfo, ALL_EVENTS, DEFAULT_CALL_TIMEOUT,
};
pub use frame::{
    close_payload, parse_close, read_frame, read_message, Frame, FrameError, Message, OpCode,
};
pub use json::{Json, JsonError};
pub use rpc::{classify_incoming, Incoming, RpcError, MAX_BATCH};
pub use sha1::{base64_decode, base64_encode, sha1, websocket_accept, Base64Error, WS_GUID};
pub use ws::{parse_handshake_response, WsError, WsStream, DEFAULT_PATH};
