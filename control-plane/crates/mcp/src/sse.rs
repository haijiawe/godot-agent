//! 最小 HTTP/1.1 + SSE 传输（MCP 的旧式 SSE 绑定）。
//!
//! 为什么手写而不是引 axum/tokio：这个 crate 的依赖策略是"换台没网的机器也能
//! `cargo test`"（见 Cargo.toml）。SSE 协议本体只有三种东西：
//!
//! ```text
//! GET  /sse                     → text/event-stream，先发 endpoint 事件
//! POST /messages?session_id=…   → 收一条 JSON-RPC，202 立即回，结果从 SSE 推回
//! ```
//!
//! 没有 WebSocket 分片、没有 HTTP/2、没有 TLS——MCP 客户端连的是本机回环，
//! 真需要跨机时前面放反向代理。这个取舍写在 docs/05 §7，不在这里重复。
//!
//! # 并发模型
//!
//! 一条 SSE 连接 = 一个 `McpServer`（名字表、etag、统计各自独立），但底层
//! WebSocket 用 [`SharedEngine`] 串行化。POST 处理线程只做两件事：解析 HTTP、
//! 调 `handle`；响应通过 mpsc 交给 SSE 写线程。事件广播线程拿另一条引擎连接
//! 的通知通道，往所有活跃会话推 `notifications/message`。
//!
//! 这条边界很重要：SSE 写线程**绝不**碰引擎，POST 线程**绝不**碰 socket 写，
//! 否则一个慢客户端会把工具调用堵死。

use std::collections::HashMap;
use std::io::{Read, Write};
use std::net::{SocketAddr, TcpListener, TcpStream};
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{mpsc, Arc, Mutex};
use std::thread::{self, JoinHandle};
use std::time::Duration;

use agenthost_client::json::Json;

use crate::server::{McpServer, ServerConfig};

const MAX_HEADER_BYTES: usize = 64 * 1024;
const MAX_BODY_BYTES: usize = 8 * 1024 * 1024;
const CLIENT_IDLE_PING: Duration = Duration::from_secs(15);

#[derive(Clone)]
struct Session {
    server: Arc<Mutex<McpServer>>,
    tx: mpsc::Sender<Json>,
}

type Sessions = Arc<Mutex<HashMap<String, Session>>>;

/// 起 SSE 服务。返回实际监听地址与后台线程句柄（测试用；`serve_sse` 会 join）。
pub fn start_sse<E>(
    engine: E,
    cfg: ServerConfig,
    events: mpsc::Receiver<Json>,
) -> std::io::Result<(SocketAddr, JoinHandle<()>)>
where
    E: crate::engine::EngineLike + Clone + 'static,
{
    let listener = TcpListener::bind("127.0.0.1:0")?;
    let addr = listener.local_addr()?;
    let sessions: Sessions = Arc::new(Mutex::new(HashMap::new()));

    {
        let sessions = Arc::clone(&sessions);
        thread::spawn(move || broadcast_events(events, sessions));
    }

    let handle = thread::spawn(move || {
        for incoming in listener.incoming() {
            match incoming {
                Ok(stream) => {
                    let sessions = Arc::clone(&sessions);
                    let engine = engine.clone();
                    let cfg = cfg.clone();
                    thread::spawn(move || {
                        if let Err(e) = handle_connection(stream, sessions, engine, cfg) {
                            eprintln!("[agenthost-mcp] SSE 连接结束：{e}");
                        }
                    });
                }
                Err(e) => eprintln!("[agenthost-mcp] SSE accept 失败：{e}"),
            }
        }
    });
    Ok((addr, handle))
}

/// 在指定地址起 SSE 并阻塞。`bind` 形如 `127.0.0.1:8765`。
pub fn serve_sse<E>(
    bind: &str,
    engine: E,
    cfg: ServerConfig,
    events: mpsc::Receiver<Json>,
) -> std::io::Result<()>
where
    E: crate::engine::EngineLike + Clone + 'static,
{
    let listener = TcpListener::bind(bind)?;
    let addr = listener.local_addr()?;
    eprintln!("[agenthost-mcp] SSE 监听 http://{addr}/sse（POST 回 /messages）");
    let sessions: Sessions = Arc::new(Mutex::new(HashMap::new()));

    {
        let sessions = Arc::clone(&sessions);
        thread::spawn(move || broadcast_events(events, sessions));
    }

    for incoming in listener.incoming() {
        match incoming {
            Ok(stream) => {
                let sessions = Arc::clone(&sessions);
                let engine = engine.clone();
                let cfg = cfg.clone();
                thread::spawn(move || {
                    if let Err(e) = handle_connection(stream, sessions, engine, cfg) {
                        eprintln!("[agenthost-mcp] SSE 连接结束：{e}");
                    }
                });
            }
            Err(e) => eprintln!("[agenthost-mcp] SSE accept 失败：{e}"),
        }
    }
    Ok(())
}

fn handle_connection<E>(
    mut stream: TcpStream,
    sessions: Sessions,
    engine: E,
    cfg: ServerConfig,
) -> std::io::Result<()>
where
    E: crate::engine::EngineLike + Clone + 'static,
{
    let req = match read_request(&mut stream)? {
        Some(r) => r,
        None => return Ok(()),
    };
    let (path, query) = split_target(&req.target);

    match (req.method.as_str(), path) {
        ("GET", "/sse") => handle_sse(stream, sessions, engine, cfg),
        ("POST", "/messages") => handle_message(stream, sessions, &query, &req.body),
        ("GET", "/") => {
            let n = sessions.lock().map(|s| s.len()).unwrap_or(0);
            let mut body = Json::object();
            body.set("name", Json::string(cfg.server_name.clone()));
            body.set("transport", Json::string("sse"));
            body.set("sessions", Json::int(n as i64));
            write_http(&mut stream, "200 OK", "application/json", &body.stringify().into_bytes())
        }
        _ => write_http(
            &mut stream,
            "404 Not Found",
            "text/plain; charset=utf-8",
            b"not found\r\n",
        ),
    }
}

fn handle_sse<E>(
    mut stream: TcpStream,
    sessions: Sessions,
    engine: E,
    cfg: ServerConfig,
) -> std::io::Result<()>
where
    E: crate::engine::EngineLike + 'static,
{
    static NEXT_ID: AtomicU64 = AtomicU64::new(1);
    let id = format!(
        "s{}-{}",
        NEXT_ID.fetch_add(1, Ordering::Relaxed),
        std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .map(|d| d.as_nanos())
            .unwrap_or(0)
    );
    let (tx, rx) = mpsc::channel::<Json>();
    let server = McpServer::new(Box::new(engine), cfg);
    sessions.lock().map_err(|_| {
        std::io::Error::other("SSE 会话表被 poisoned")
    })?.insert(
        id.clone(),
        Session {
            server: Arc::new(Mutex::new(server)),
            tx,
        },
    );

    stream.set_nodelay(true)?;
    stream.write_all(
        b"HTTP/1.1 200 OK\r\n\
          Content-Type: text/event-stream\r\n\
          Cache-Control: no-cache\r\n\
          Connection: keep-alive\r\n\
          Access-Control-Allow-Origin: *\r\n\r\n",
    )?;
    // MCP SSE 规范：endpoint 事件的 data 是 POST 路径（客户端自己拼 host）。
    write!(stream, "event: endpoint\ndata: /messages?session_id={id}\n\n")?;
    stream.flush()?;

    loop {
        match rx.recv_timeout(CLIENT_IDLE_PING) {
            Ok(msg) => {
                let text = msg.stringify();
                if write!(stream, "event: message\ndata: {text}\n\n").is_err() {
                    break;
                }
                if stream.flush().is_err() {
                    break;
                }
            }
            Err(mpsc::RecvTimeoutError::Timeout) => {
                if stream.write_all(b": ping\n\n").is_err() || stream.flush().is_err() {
                    break;
                }
            }
            Err(mpsc::RecvTimeoutError::Disconnected) => break,
        }
    }

    if let Ok(mut map) = sessions.lock() {
        map.remove(&id);
    }
    Ok(())
}

fn handle_message(
    mut stream: TcpStream,
    sessions: Sessions,
    query: &HashMap<String, String>,
    body: &[u8],
) -> std::io::Result<()> {
    let Some(id) = query.get("session_id") else {
        return write_http(
            &mut stream,
            "400 Bad Request",
            "text/plain; charset=utf-8",
            b"missing session_id\r\n",
        );
    };
    let session = {
        let map = sessions.lock().map_err(|_| {
            std::io::Error::other("SSE 会话表被 poisoned")
        })?;
        map.get(id).cloned()
    };
    let Some(session) = session else {
        return write_http(
            &mut stream,
            "404 Not Found",
            "text/plain; charset=utf-8",
            b"unknown session_id\r\n",
        );
    };

    let text = std::str::from_utf8(body).unwrap_or("");
    let msg = match Json::parse(text) {
        Ok(v) => v,
        Err(e) => {
            let text = format!("bad json: {e}\n");
            return write_http(
                &mut stream,
                "400 Bad Request",
                "text/plain; charset=utf-8",
                text.as_bytes(),
            );
        }
    };

    let response = {
        let mut server = session.server.lock().map_err(|_| {
            std::io::Error::other("McpServer 被 poisoned")
        })?;
        server.handle(&msg)
    };
    if let Some(resp) = response {
        // 写线程已退出（客户端断开）时 send 会失败；这不是 POST 的错误。
        let _ = session.tx.send(resp);
    }
    write_http(&mut stream, "202 Accepted", "text/plain", b"")
}

fn broadcast_events(rx: mpsc::Receiver<Json>, sessions: Sessions) {
    for note in rx {
        let method = note.get_str("method").unwrap_or("");
        let params = note.get("params").cloned().unwrap_or(Json::Null);
        let msg = mcp_event_notification(method, params);
        let map = match sessions.lock() {
            Ok(m) => m,
            Err(_) => return,
        };
        for session in map.values() {
            let _ = session.tx.send(msg.clone());
        }
    }
}

/// 事件与能力的对应。`None` = 不按能力过滤（引擎生命周期事件人人可见）。
pub fn event_capability(event: &str) -> Option<&'static str> {
    match event {
        "scene.changed" | "scene.file_changed" => Some("scene.read"),
        "editor.selection_changed" => Some("editor.select"),
        "editor.state_changed" => Some("editor.scene"),
        "log" => Some("engine.read"),
        "task.progress" | "task.finished" => Some("engine.read"),
        "engine.ready" | "engine.shutting_down" => None,
        _ => None,
    }
}

/// 按已授予能力位挑出可订阅的事件。默认 MCP 会话只申请只读能力位，
/// 因此只拿到 scene/file/log/task 与引擎生命周期；编辑器选择/场景事件
/// 只有在显式申请 `editor.select` / `editor.scene` 后才会出现。
pub fn subscribed_events(caps: &[String]) -> Vec<&'static str> {
    const ALL: [&str; 9] = [
        "scene.changed",
        "scene.file_changed",
        "editor.selection_changed",
        "editor.state_changed",
        "engine.ready",
        "engine.shutting_down",
        "log",
        "task.progress",
        "task.finished",
    ];
    ALL.into_iter()
        .filter(|e| match event_capability(e) {
            None => true,
            Some(cap) => caps.iter().any(|c| c == cap),
        })
        .collect()
}

/// 引擎事件 → MCP `notifications/message`。
///
/// 保留原始事件名与 params：MCP 没有"Godot 事件"这个标准形状，硬拆成
/// level/text 会丢掉 `task.progress` 的 done/total。客户端要结构化数据时
/// 直接读 data.params。
fn mcp_event_notification(event: &str, params: Json) -> Json {
    let level = params
        .get_str("level")
        .filter(|_| event == "log")
        .unwrap_or("info")
        .to_string();
    let mut data = Json::object();
    data.set("event", Json::string(event));
    data.set("params", params);
    let mut p = Json::object();
    p.set("level", Json::string(level));
    p.set("logger", Json::string("godot"));
    p.set("data", data);
    let mut msg = Json::object();
    msg.set("jsonrpc", Json::string("2.0"));
    msg.set("method", Json::string("notifications/message"));
    msg.set("params", p);
    msg
}

// ===========================================================================
// 极简 HTTP
// ===========================================================================

struct Request {
    method: String,
    target: String,
    body: Vec<u8>,
}

fn read_request(stream: &mut TcpStream) -> std::io::Result<Option<Request>> {
    let mut buf: Vec<u8> = Vec::with_capacity(4096);
    let mut tmp = [0u8; 4096];
    let header_end;
    loop {
        let n = stream.read(&mut tmp)?;
        if n == 0 {
            return Ok(None);
        }
        buf.extend_from_slice(&tmp[..n]);
        if buf.len() > MAX_HEADER_BYTES {
            return Err(std::io::Error::new(
                std::io::ErrorKind::InvalidData,
                "HTTP 头超过 64 KiB",
            ));
        }
        if let Some(pos) = find_subslice(&buf, b"\r\n\r\n") {
            header_end = pos;
            break;
        }
    }

    let head = String::from_utf8_lossy(&buf[..header_end]);
    let mut lines = head.split("\r\n");
    let request_line = lines.next().unwrap_or("");
    let mut parts = request_line.split_whitespace();
    let method = parts.next().unwrap_or("").to_string();
    let target = parts.next().unwrap_or("").to_string();

    let mut content_length = 0usize;
    for line in lines {
        if let Some((k, v)) = line.split_once(':') {
            if k.eq_ignore_ascii_case("content-length") {
                content_length = v.trim().parse().unwrap_or(0);
            }
        }
    }
    if content_length > MAX_BODY_BYTES {
        return Err(std::io::Error::new(
            std::io::ErrorKind::InvalidData,
            "HTTP body 超过 8 MiB",
        ));
    }

    let body_start = header_end + 4;
    let mut body = buf[body_start..].to_vec();
    while body.len() < content_length {
        let n = stream.read(&mut tmp)?;
        if n == 0 {
            break;
        }
        body.extend_from_slice(&tmp[..n]);
    }
    body.truncate(content_length);
    Ok(Some(Request {
        method,
        target,
        body,
    }))
}

fn split_target(target: &str) -> (&str, HashMap<String, String>) {
    let (path, query) = match target.split_once('?') {
        Some((p, q)) => (p, q),
        None => (target, ""),
    };
    let mut map = HashMap::new();
    for pair in query.split('&') {
        if pair.is_empty() {
            continue;
        }
        let (k, v) = pair.split_once('=').unwrap_or((pair, ""));
        map.insert(percent_decode_str(k), percent_decode_str(v));
    }
    (path, map)
}

fn percent_decode_str(s: &str) -> String {
    let mut out = String::with_capacity(s.len());
    let bytes = s.as_bytes();
    let mut i = 0;
    while i < bytes.len() {
        if bytes[i] == b'%' && i + 2 < bytes.len() {
            let hi = (bytes[i + 1] as char).to_digit(16);
            let lo = (bytes[i + 2] as char).to_digit(16);
            if let (Some(hi), Some(lo)) = (hi, lo) {
                out.push((hi * 16 + lo) as u8 as char);
                i += 3;
                continue;
            }
        }
        out.push(bytes[i] as char);
        i += 1;
    }
    out
}

fn find_subslice(haystack: &[u8], needle: &[u8]) -> Option<usize> {
    haystack
        .windows(needle.len())
        .position(|window| window == needle)
}

fn write_http(
    stream: &mut TcpStream,
    status: &str,
    content_type: &str,
    body: &[u8],
) -> std::io::Result<()> {
    write!(
        stream,
        "HTTP/1.1 {status}\r\nContent-Type: {content_type}\r\nContent-Length: {}\r\nConnection: close\r\n\r\n",
        body.len()
    )?;
    stream.write_all(body)?;
    stream.flush()
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::engine::{EngineLike, ToolsPage};
    use agenthost_client::RpcError;

    #[derive(Clone)]
    struct SseFake;

    impl EngineLike for SseFake {
        fn tools(&mut self, _etag: Option<&str>) -> Result<ToolsPage, RpcError> {
            Ok(ToolsPage::default())
        }

        fn call(&mut self, _name: &str, _args: &Json) -> Result<Json, RpcError> {
            let mut result = Json::object();
            result.set("ok", Json::bool(true));
            let mut env = Json::object();
            env.set("ok", Json::bool(true));
            env.set("result", result);
            Ok(env)
        }

        fn label(&self) -> String {
            "sse-fake".into()
        }
    }

    fn read_until(stream: &mut TcpStream, marker: &[u8]) -> Vec<u8> {
        let mut out = Vec::new();
        let mut byte = [0u8; 1];
        while !out.ends_with(marker) {
            let n = stream.read(&mut byte).expect("读 SSE");
            if n == 0 {
                break;
            }
            out.push(byte[0]);
        }
        out
    }

    fn event_data(event: &[u8]) -> String {
        let text = String::from_utf8_lossy(event);
        text.lines()
            .find_map(|l| l.strip_prefix("data: "))
            .unwrap_or("")
            .to_string()
    }

    #[test]
    fn sse_end_to_end_initialize_and_event() {
        let (tx, rx) = mpsc::channel();
        let cfg = ServerConfig {
            log_level: 0,
            capabilities: vec!["scene.read".into()],
            ..Default::default()
        };
        let (addr, _handle) = start_sse(SseFake, cfg, rx).expect("起 SSE");
        let mut stream = TcpStream::connect(addr).expect("连 SSE");
        stream
            .set_read_timeout(Some(Duration::from_secs(5)))
            .unwrap();

        stream
            .write_all(b"GET /sse HTTP/1.1\r\nHost: localhost\r\n\r\n")
            .unwrap();
        let head = String::from_utf8_lossy(&read_until(&mut stream, b"\r\n\r\n")).to_string();
        assert!(head.starts_with("HTTP/1.1 200"), "实际：{head}");
        assert!(head.contains("text/event-stream"));
        let endpoint = String::from_utf8_lossy(&read_until(&mut stream, b"\n\n")).to_string();
        assert!(endpoint.contains("event: endpoint"), "实际：{endpoint}");
        let path = event_data(endpoint.as_bytes());
        assert!(path.starts_with("/messages?session_id="), "实际：{path}");

        let body = r#"{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2024-11-05"}}"#;
        let req = format!(
            "POST {path} HTTP/1.1\r\nHost: localhost\r\nContent-Type: application/json\r\nContent-Length: {}\r\n\r\n{body}",
            body.len()
        );
        let mut post = TcpStream::connect(addr).expect("连 POST");
        post.set_read_timeout(Some(Duration::from_secs(5))).unwrap();
        post.write_all(req.as_bytes()).unwrap();
        let post_head = String::from_utf8_lossy(&read_until(&mut post, b"\r\n\r\n")).to_string();
        assert!(post_head.starts_with("HTTP/1.1 202"), "实际：{post_head}");

        let reply = String::from_utf8_lossy(&read_until(&mut stream, b"\n\n")).to_string();
        assert!(reply.contains("event: message"), "实际：{reply}");
        let parsed = Json::parse(&event_data(reply.as_bytes())).expect("响应应是 JSON");
        assert_eq!(parsed.get_i64("id"), Some(1));
        assert!(parsed.get("result").is_some());

        // 事件通道：引擎事件 → notifications/message。
        tx.send(Json::parse(r#"{"jsonrpc":"2.0","method":"scene.changed","params":{"seq":3}}"#).unwrap())
            .unwrap();
        let note = String::from_utf8_lossy(&read_until(&mut stream, b"\n\n")).to_string();
        let parsed = Json::parse(&event_data(note.as_bytes())).expect("通知应是 JSON");
        assert_eq!(parsed.get_str("method"), Some("notifications/message"));
        let data = parsed
            .get("params")
            .unwrap()
            .get("data")
            .expect("通知应带 data");
        assert_eq!(data.get_str("event"), Some("scene.changed"));
        assert_eq!(data.get("params").unwrap().get_i64("seq"), Some(3));
    }

    #[test]
    fn unknown_session_post_is_404() {
        let (_tx, rx) = mpsc::channel();
        let (addr, _handle) = start_sse(
            SseFake,
            ServerConfig {
                log_level: 0,
                ..Default::default()
            },
            rx,
        )
        .unwrap();
        let mut stream = TcpStream::connect(addr).unwrap();
        stream
            .set_read_timeout(Some(Duration::from_secs(5)))
            .unwrap();
        let body = "{}";
        let req = format!(
            "POST /messages?session_id=nope HTTP/1.1\r\nHost: localhost\r\nContent-Length: {}\r\n\r\n{body}",
            body.len()
        );
        stream.write_all(req.as_bytes()).unwrap();
        let head = String::from_utf8_lossy(&read_until(&mut stream, b"\r\n\r\n")).to_string();
        assert!(head.starts_with("HTTP/1.1 404"), "实际：{head}");
    }

    #[test]
    fn event_filter_respects_capabilities() {
        let caps = vec!["scene.read".to_string(), "engine.read".to_string()];
        let events = subscribed_events(&caps);
        assert!(events.contains(&"scene.changed"));
        assert!(events.contains(&"log"));
        assert!(!events.contains(&"editor.selection_changed"));
        assert!(events.contains(&"engine.ready"));
    }
}
