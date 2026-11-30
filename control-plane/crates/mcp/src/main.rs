//! `agenthost-mcp` 可执行文件：连引擎、开 stdio 的 MCP 服务端。
//!
//! 用法：
//! ```text
//! agenthost-mcp --addr 127.0.0.1:4141 --log info
//! agenthost-mcp --capabilities scene.read,engine.read --max-result-chars 50000
//! ```
//!
//! 典型接法（Claude Desktop / 任何 MCP 客户端）：
//! ```json
//! {
//!   "mcpServers": {
//!     "godot": {
//!       "command": "control-plane/target/release/agenthost-mcp.exe",
//!       "args": ["--addr", "127.0.0.1:4141", "--log", "error"]
//!     }
//!   }
//! }
//! ```
//! `command` 要写**这台机器上的**可执行文件绝对位置——MCP 客户端不认相对路径，
//! 也不继承你的 shell 工作目录。上面写成相对形式只是为了不把本机盘符写进仓库。
//! 引擎那边要先起来：`godot --editor --path <项目> --agent-port 4141`
//! （只读会话）或加 `--agent-write`（写会话）。

use std::process::ExitCode;
use std::sync::mpsc;
use std::thread;
use std::time::Duration;

use agenthost_client::json::Json;
use agenthost_client::{Client, ClientError, HelloParams};
use agenthost_protocol::{ErrorCode, PROTOCOL_VERSION};
use agenthost_mcp::engine::ClientEngine;
use agenthost_mcp::server::{McpServer, ServerConfig};
use agenthost_mcp::sse::{serve_sse, subscribed_events};
use agenthost_mcp::stdio::serve_stdio;

/// 命令行参数。手写解析（不引 clap）：参数就 6 个，多一个依赖不值得。
#[derive(Debug, Clone)]
struct Args {
    addr: String,
    token: Option<String>,
    capabilities: Vec<String>,
    max_result_chars: usize,
    log_level: u8,
    client_name: String,
    /// Some = 起 SSE HTTP 服务；None = stdio。
    sse: Option<String>,
}

impl Default for Args {
    fn default() -> Self {
        Args {
            addr: "127.0.0.1:4141".to_string(),
            token: None,
            capabilities: agenthost_mcp::DEFAULT_READ_CAPABILITIES
                .iter()
                .map(|s| s.to_string())
                .collect(),
            max_result_chars: 200_000,
            log_level: 1,
            client_name: "agenthost-mcp".to_string(),
            sse: None,
        }
    }
}

const HELP: &str = "\
agenthost-mcp — 把 Godot 编辑器的 agent 工具面暴露成 MCP（stdio / SSE）

选项：
  --addr <host:port>          引擎地址，默认 127.0.0.1:4141
  --token <t>                 鉴权令牌（引擎 --agent-token 启用时必须给）
  --capabilities <a,b>        申请的能力位，逗号分隔
                              默认 scene.read,resource.read,fs.read,render.read,script.read,engine.read
  --max-result-chars <n>      单个结果的最大字符数，默认 200000，超出按 JSON 结构压缩
  --sse <host:port>           起 SSE 传输（GET /sse + POST /messages），不给则走 stdio
  --log <off|error|info|debug>  stderr 日志级别，默认 info
  --client-name <name>        握手时自报的名字，默认 agenthost-mcp
  -h, --help                  显示本帮助

环境变量（命令行优先）：
  AGENTHOST_ADDR              同 --addr
  AGENTHOST_TOKEN             同 --token

注意：stdio 模式下 stdout 是 MCP 协议通道，所有日志都走 stderr。
SSE 模式下没有 stdout 协议通道，日志同样只走 stderr。
写工具（scene.node.create 之类）要引擎以 --agent-write 启动才可见，本程序不替你打开。
";

fn parse_args() -> Result<Option<Args>, String> {
    let mut args = Args::default();
    if let Ok(v) = std::env::var("AGENTHOST_ADDR") {
        if !v.is_empty() {
            args.addr = v;
        }
    }
    if let Ok(v) = std::env::var("AGENTHOST_TOKEN") {
        if !v.is_empty() {
            args.token = Some(v);
        }
    }

    let argv: Vec<String> = std::env::args().skip(1).collect();
    let mut i = 0;
    while i < argv.len() {
        let a = argv[i].as_str();
        let mut next = |what: &str| -> Result<String, String> {
            i += 1;
            argv.get(i)
                .cloned()
                .ok_or_else(|| format!("{what} 后面要跟一个值"))
        };
        match a {
            "-h" | "--help" => return Ok(None),
            "--addr" => args.addr = next("--addr")?,
            "--token" => args.token = Some(next("--token")?),
            "--capabilities" => {
                let v = next("--capabilities")?;
                let list: Vec<String> = v
                    .split(',')
                    .map(str::trim)
                    .filter(|s| !s.is_empty())
                    .map(str::to_string)
                    .collect();
                if list.is_empty() {
                    return Err("--capabilities 不能为空".to_string());
                }
                args.capabilities = list;
            }
            "--max-result-chars" => {
                let v = next("--max-result-chars")?;
                args.max_result_chars = v
                    .parse()
                    .map_err(|_| format!("--max-result-chars 要正整数，实际 {v:?}"))?;
            }
            "--sse" => args.sse = Some(next("--sse")?),
            "--log" => {
                let v = next("--log")?;
                args.log_level = match v.as_str() {
                    "off" => 0,
                    "error" => 0,
                    "info" => 1,
                    "debug" => 2,
                    other => return Err(format!("--log 只能是 off/error/info/debug，实际 {other:?}")),
                };
            }
            "--client-name" => args.client_name = next("--client-name")?,
            other => return Err(format!("不认识的参数：{other}（--help 看用法）")),
        }
        i += 1;
    }
    Ok(Some(args))
}

fn main() -> ExitCode {
    let args = match parse_args() {
        Ok(Some(a)) => a,
        Ok(None) => {
            // --help 走 stdout：这是人直接跑的，不是 MCP 通道。
            print!("{HELP}");
            return ExitCode::SUCCESS;
        }
        Err(e) => {
            eprintln!("[agenthost-mcp] 参数错误：{e}");
            eprint!("{HELP}");
            return ExitCode::from(2);
        }
    };

    eprintln!(
        "[agenthost-mcp] 启动：引擎 {}，申请 {} 个能力位，结果上限 {} 字符",
        args.addr,
        args.capabilities.len(),
        args.max_result_chars
    );
    if args.log_level >= 1 {
        eprintln!("[agenthost-mcp] 能力位：{}", args.capabilities.join(", "));
    }

    let caps: Vec<&str> = args.capabilities.iter().map(String::as_str).collect();
    let mut hello = HelloParams::new(&args.client_name, env!("CARGO_PKG_VERSION"), &caps);
    // 协议版本显式写成整数字面（"1"），不用 `client` crate 的默认值。
    //
    // 实测事实：`agenthost_client::protocol_version_string()` 返回 `"1.0"`
    // （`format!("{}.0", PROTOCOL_VERSION)`），而 `specs/protocol.toml:11` 是
    // `version = 1`，测试用的契约模型（`tests/integration/ws_client.py:848`）
    // 按 `str(...) == "1"` 严格比对 → "1.0" 被判 -32010 version_mismatch。
    // 值一律从生成物取，不在本文件写死。
    hello.protocol_version = Some(PROTOCOL_VERSION.to_string());
    if let Some(t) = &args.token {
        hello = hello.with_token(t);
    }

    // 建连失败要给出**可操作**的错误：最常见的两种原因是引擎没起、
    // 或者引擎没带 --agent-port（那时端口上没人监听）。
    let engine = match ClientEngine::connect(&args.addr, hello) {
        Ok(e) => e,
        Err(e) => {
            eprintln!("[agenthost-mcp] 连不上引擎 {}：{}", args.addr, e);
            match &e {
                ClientError::Ws(_) => eprintln!(
                    "[agenthost-mcp] 检查：编辑器是否已启动，且命令行带了 --agent-port {}",
                    args.addr.rsplit(':').next().unwrap_or("4141")
                ),
                ClientError::Rpc(err) => eprintln!(
                    "[agenthost-mcp] 引擎拒绝了握手：{}（{}）",
                    err.message,
                    err.hint.as_deref().unwrap_or("无提示")
                ),
            }
            return ExitCode::from(1);
        }
    };

    if args.log_level >= 1 {
        if let Some(info) = engine.server_info() {
            eprintln!(
                "[agenthost-mcp] 已握手：引擎 {}，模式 {}，工具 {} 个，能力位 {}",
                info.engine.version,
                info.mode,
                info.tool_count,
                info.capabilities.join(",")
            );
        }
    }

    let granted = engine.granted_capabilities();
    // stdio 没有向客户端推事件的通道；SSE 才有必要单开一条订阅连接。
    let event_client = if args.sse.is_some() {
        let subscribed = subscribed_events(&granted);
        match engine.connect_event_client(&subscribed) {
            Ok(c) => Some(c),
            Err(e) => {
                // 事件是增强，不是工具面的一部分：连不上事件连接时工具仍可用。
                // 但必须吼一声，否则客户端会以为"订阅了却永远没事件"是引擎 bug。
                eprintln!("[agenthost-mcp] 事件订阅失败（工具仍可用）：{e}");
                None
            }
        }
    } else {
        None
    };

    let cfg = ServerConfig {
        server_name: args.client_name.clone(),
        server_version: env!("CARGO_PKG_VERSION").to_string(),
        max_result_chars: args.max_result_chars,
        log_level: args.log_level,
        capabilities: granted,
    };

    if let Some(bind) = &args.sse {
        let (tx, rx) = mpsc::channel();
        if let Some(client) = event_client {
            spawn_event_reader(client, tx);
        }
        let shared = agenthost_mcp::engine::SharedEngine::new(engine);
        return match serve_sse(bind, shared, cfg, rx) {
            Ok(()) => ExitCode::SUCCESS,
            Err(e) => {
                eprintln!("[agenthost-mcp] SSE 监听失败（{bind}）：{e}");
                ExitCode::from(1)
            }
        };
    }

    let shared = agenthost_mcp::engine::SharedEngine::new(engine);
    let mut server = McpServer::new(Box::new(shared), cfg);
    match serve_stdio(&mut server) {
        Ok(()) => ExitCode::SUCCESS,
        Err(e) => {
            eprintln!("[agenthost-mcp] 传输层失败：{e}");
            ExitCode::from(1)
        }
    }
}

fn spawn_event_reader(mut client: Client, tx: mpsc::Sender<Json>) {
    thread::spawn(move || loop {
        match client.recv_notification(Duration::from_secs(1)) {
            Ok(note) => {
                if tx.send(note).is_err() {
                    return;
                }
            }
            Err(e) if e.local && e.code == ErrorCode::Timeout.wire_code() => continue,
            Err(e) => {
                eprintln!("[agenthost-mcp] 事件连接结束：{e}");
                return;
            }
        }
    });
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn defaults_are_read_only() {
        let a = Args::default();
        assert_eq!(a.addr, "127.0.0.1:4141");
        assert_eq!(a.capabilities.len(), 6);
        // 一个写能力都不许默认带上
        assert!(
            !a.capabilities.iter().any(|c| c.ends_with(".write")),
            "默认能力位里不能有写能力：{:?}",
            a.capabilities
        );
        assert_eq!(a.max_result_chars, 200_000);
    }

    #[test]
    fn help_text_mentions_stdout_rule() {
        assert!(HELP.contains("stderr"));
        assert!(HELP.contains("--agent-write"));
    }
}