//! 假服务端：只用标准库实现的 WebSocket 服务端，替代真引擎跑测试。
//!
//! 为什么要有它：`cargo test` 必须在没有 Godot 二进制、没有图形环境的 CI 上也能跑。
//! 真引擎的端到端测试在 `tests/integration/`（Python 那套），这里只验证**协议层**：
//! 握手、帧、分片、批量、错误码、超时、退避。
//!
//! # 它能故意做错什么
//!
//! 客户端的价值一半在"对端不正常时我怎么办"。所以这个假服务端可以：
//! - 把一条消息拆成 `text(fin=0)` + `continuation(fin=1)` 两帧（`fragment_replies`）；
//! - 发一个算错的 `Sec-WebSocket-Accept`（`bad_accept`）；
//! - 不回 101 而回 403（`status_line`）；
//! - 收下请求但一个字都不回（`silent`），用来逼客户端走超时路径。
//!
//! 它自己遵守协议（读带掩码的帧、发不带掩码的帧）——如果客户端发错了掩码，
//! 这里会读不出东西，测试自然失败。

use std::io::{Read, Write};
use std::net::{TcpListener, TcpStream};
use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering};
use std::sync::{Arc, Mutex};
use std::thread::{self, JoinHandle};
use std::time::Duration;

use crate::frame::{read_message, Frame, FrameError, OpCode};
use crate::json::Json;
use crate::sha1::{base64_encode, websocket_accept};

/// 假服务端的行为开关。
///
/// 默认值就是"一个完全守规矩的服务端"，所以测试里 `FakeServerOptions::default()`
/// 表示正常对端，只有需要它做错事时才改某个字段。
#[derive(Debug, Clone, Default)]
pub struct FakeServerOptions {
    /// 把每条响应拆成两帧：`text(fin=0)` + `continuation(fin=1)`。
    /// 这是客户端最容易写错的地方（不少实现只在 `fin=1` 时才拼）。
    pub fragment_replies: bool,
    /// 发一个错误的 `Sec-WebSocket-Accept`，模拟"对端不是我们的服务端"。
    pub bad_accept: bool,
    /// 用这一整行替换 §1 的响应行，例如 `"HTTP/1.1 403 Forbidden"`。
    pub status_line: Option<String>,
    /// 握手成功后一个字都不回。
    pub silent: bool,
    /// 正常回答 `agent.hello`，之后对一切业务调用装死。
    ///
    /// 和 `silent` 的区别：那个连握手都不回，只能测"握手超时"；
    /// 这个先让握手成功，才能测"业务调用超时"这条更常见的路径。
    pub silent_after_hello: bool,
    /// 每条响应发出前等这么久（模拟慢引擎）。
    pub reply_delay: Option<Duration>,
    /// 每条响应之前先插一条通知（原样文本），用来验证"等响应时不能丢事件"。
    pub prelude: Option<String>,
    /// 最多接受多少个连接（重连测试用）。`0` 表示不限。
    pub max_connections: usize,
    /// 让自定义处理器也接管 `agent.hello`。
    ///
    /// 默认**不**接管：绝大多数测试想验证的是"某个业务调用被怎么拒"，
    /// 而那些测试都得先握手成功才能走到业务调用。如果自定义处理器一视同仁地
    /// 对每个请求回错误，握手就先失败了，测的就不是原本那件事了。
    /// 只有专门测"握手本身被拒"时才打开这个开关。
    pub handler_owns_hello: bool,
    /// 业务响应发出后紧跟的二进制帧（已含 17 字节头）。用于验 `__bin__` 聚合；
    /// 只对非 hello 请求发，否则会污染握手。
    pub binary_frames: Vec<Vec<u8>>,
}

impl FakeServerOptions {
    pub fn fragmenting() -> Self {
        FakeServerOptions {
            fragment_replies: true,
            ..Default::default()
        }
    }

    pub fn silent() -> Self {
        FakeServerOptions {
            silent: true,
            ..Default::default()
        }
    }

    pub fn rejecting(status: &str) -> Self {
        FakeServerOptions {
            status_line: Some(status.to_string()),
            ..Default::default()
        }
    }

    pub fn bad_accept() -> Self {
        FakeServerOptions {
            bad_accept: true,
            ..Default::default()
        }
    }

    pub fn delayed(delay: Duration) -> Self {
        FakeServerOptions {
            reply_delay: Some(delay),
            ..Default::default()
        }
    }

    /// 每条响应之前先插一条通知（例如 `scene.changed` 或 `$/progress`）。
    pub fn with_prelude(mut self, text: &str) -> Self {
        self.prelude = Some(text.to_string());
        self
    }

    /// 让自定义处理器接管 `agent.hello`（默认不接管，见字段文档）。
    pub fn with_hello_handled_by_handler(mut self) -> Self {
        self.handler_owns_hello = true;
        self
    }

    pub fn with_binary_frames(mut self, frames: Vec<Vec<u8>>) -> Self {
        self.binary_frames = frames;
        self
    }

    /// 握手正常、业务调用装死（测"调用超时"而不是"握手超时"）。
    pub fn business_silent() -> Self {
        FakeServerOptions {
            silent_after_hello: true,
            ..Default::default()
        }
    }
}

/// 处理一条入站消息。返回 `None` 表示"不回"。
pub type Handler = Box<dyn Fn(&Json) -> Option<String> + Send + Sync + 'static>;

/// 已经跑起来的假服务端。`Drop` 时自动停线程。
pub struct FakeServer {
    addr: String,
    stop: Arc<AtomicBool>,
    connections: Arc<AtomicUsize>,
    requests: Arc<Mutex<Vec<Json>>>,
    handle: Option<JoinHandle<()>>,
}

impl FakeServer {
    /// 用默认处理器启动：`agent.hello` 回一个完整的 hello 结果，
    /// 其它方法回 `{"ok":true,"method":...}`。
    pub fn start() -> FakeServer {
        FakeServer::start_with(FakeServerOptions::default(), default_handler())
    }

    pub fn start_with(opts: FakeServerOptions, handler: Handler) -> FakeServer {
        let listener = TcpListener::bind("127.0.0.1:0").expect("绑定本地端口失败");
        let addr = format!("{}", listener.local_addr().expect("取本地地址失败"));
        let stop = Arc::new(AtomicBool::new(false));
        let connections = Arc::new(AtomicUsize::new(0));
        let requests = Arc::new(Mutex::new(Vec::new()));

        let stop2 = Arc::clone(&stop);
        let conns2 = Arc::clone(&connections);
        let reqs2 = Arc::clone(&requests);
        let addr2 = addr.clone();
        let handler = Arc::new(handler);

        let handle = thread::spawn(move || {
            for stream in listener.incoming() {
                if stop2.load(Ordering::SeqCst) {
                    break;
                }
                // max_connections 只在"限流"时生效：0 = 不限。
                if opts.max_connections > 0 {
                    let served = conns2.load(Ordering::SeqCst);
                    if served >= opts.max_connections {
                        // 已经服务够了：把连接接进来又立刻关掉，
                        // 让客户端的下一次连接表现为"连上了但马上断"。
                        drop(stream);
                        continue;
                    }
                }
                let Ok(stream) = stream else { continue };
                conns2.fetch_add(1, Ordering::SeqCst);
                let _ = serve_one(
                    stream,
                    &opts,
                    Arc::clone(&handler),
                    Arc::clone(&reqs2),
                    &addr2,
                );
            }
        });

        FakeServer {
            addr,
            stop,
            connections,
            requests,
            handle: Some(handle),
        }
    }

    /// `127.0.0.1:PORT`，直接喂给 `Client::connect`。
    pub fn addr(&self) -> String {
        self.addr.clone()
    }

    /// 已建立的连接数（重连测试用）。
    pub fn connections(&self) -> usize {
        self.connections.load(Ordering::SeqCst)
    }

    /// 收到过的请求（按到达顺序）。
    pub fn requests(&self) -> Vec<Json> {
        self.requests.lock().map(|v| v.clone()).unwrap_or_default()
    }

    /// 等后台线程结束。`Drop` 不 join，所以需要"确认处理完了"时调这个。
    pub fn join(&mut self) {
        self.stop.store(true, Ordering::SeqCst);
        if let Some(handle) = self.handle.take() {
            let _ = handle.join();
        }
    }
}

impl Drop for FakeServer {
    fn drop(&mut self) {
        self.stop.store(true, Ordering::SeqCst);
        // 用一个自连接把阻塞在 accept 上的线程叫醒，否则 join 会等到超时。
        let _ = TcpStream::connect(&self.addr);
        if let Some(handle) = self.handle.take() {
            let _ = handle.join();
        }
    }
}

// ===========================================================================
// 默认处理器
// ===========================================================================

fn default_handler() -> Handler {
    Box::new(|request: &Json| {
        // 批量：逐条回，包成一个数组。
        if let Some(items) = request.as_array() {
            let parts: Vec<String> = items.iter().map(handle_one).collect();
            return Some(format!("[{}]", parts.join(",")));
        }
        Some(handle_one(request))
    })
}

fn handle_one(request: &Json) -> String {
    let id = request.get("id").cloned();
    let method = request.get_str("method").unwrap_or("");
    let id_text = match &id {
        Some(v) => match v.stringify().as_str() {
            // id 必须是数字或字符串，原样回。
            s if !s.is_empty() => s.to_string(),
            _ => "null".to_string(),
        },
        None => "null".to_string(),
    };

    if method == agenthost_protocol::METHOD_AGENT_HELLO {
        let result = hello_result();
        return format!(
            r#"{{"jsonrpc":"2.0","id":{},"result":{}}}"#,
            id_text, result
        );
    }

    let result = Json::obj([
        ("ok", Json::Bool(true)),
        ("method", Json::string(method.to_string())),
    ]);
    format!(
        r#"{{"jsonrpc":"2.0","id":{},"result":{}}}"#,
        id_text,
        result.stringify()
    )
}

/// 一个"看起来像真引擎"的 hello 结果（字段与 docs/05 §1 一致）。
pub fn hello_result() -> String {
    format!(
        r#"{{"protocol_version":"{}","session_id":"fake-session","mode":"read-only","capabilities":["read"],"tool_count":3,"tools_etag":"fake-etag","engine":{{"version":"4.8.beta.fake","status":"beta","build":"fake","platform":"test","headless":true}},"limits":{{"max_batch_size":{},"max_frame_bytes":8388608,"max_request_timeout_ms":30000}}}}"#,
        crate::client::protocol_version_string(),
        crate::rpc::MAX_BATCH
    )
}

// ===========================================================================
// 单连接处理
// ===========================================================================

fn serve_one(
    mut stream: TcpStream,
    opts: &FakeServerOptions,
    handler: Arc<Handler>,
    requests: Arc<Mutex<Vec<Json>>>,
    _addr: &str,
) -> std::io::Result<()> {
    let _ = stream.set_read_timeout(Some(Duration::from_secs(10)));
    let _ = stream.set_write_timeout(Some(Duration::from_secs(10)));

    // ---- 1. 读 HTTP 升级请求 -------------------------------------------
    let mut buf = Vec::new();
    let mut chunk = [0u8; 1024];
    loop {
        let n = stream.read(&mut chunk)?;
        if n == 0 {
            return Ok(());
        }
        buf.extend_from_slice(&chunk[..n]);
        if find_double_crlf(&buf).is_some() {
            break;
        }
        if buf.len() > 64 * 1024 {
            // 头部过大：直接拒。
            return Ok(());
        }
    }

    // ---- 2. 回 101（或故意回错） ---------------------------------------
    if let Some(line) = &opts.status_line {
        let resp = format!("{}\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", line);
        stream.write_all(resp.as_bytes())?;
        stream.flush()?;
        return Ok(());
    }

    let key = header_value(&buf, "Sec-WebSocket-Key").unwrap_or_default();
    let accept = websocket_accept(&key);
    let accept = if opts.bad_accept {
        // 换一个字符，制造"算错了"的效果。
        let mut wrong = accept.clone();
        if let Some(first) = wrong.chars().next() {
            let replacement = if first == 'A' { 'B' } else { 'A' };
            wrong = format!("{}{}", replacement, &wrong[first.len_utf8()..]);
        }
        wrong
    } else {
        accept
    };
    let resp = format!(
        "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: {}\r\n\r\n",
        accept
    );
    stream.write_all(resp.as_bytes())?;
    stream.flush()?;

    if opts.silent {
        // 握手成功但装死：客户端应当超时，而不是挂在这里永远等。
        // 保持连接直到对端关闭。
        let mut sink = [0u8; 4096];
        while let Ok(n) = stream.read(&mut sink) {
            if n == 0 {
                break;
            }
        }
        return Ok(());
    }

    // ---- 3. 收帧、分发、回包 -------------------------------------------
    let mut writer = stream.try_clone()?;
    loop {
        let message = match read_message(&mut stream, &mut writer, 8 * 1024 * 1024) {
            Ok(m) => m,
            Err(FrameError::Closed { .. }) => return Ok(()),
            Err(FrameError::Io(_)) => return Ok(()),
            Err(e) => {
                // 客户端发错帧：告诉它然后退出。
                let _ = writer.write_all(
                    &Frame::new(
                        OpCode::Close,
                        crate::frame::close_payload(1002, &e.to_string()),
                        true,
                    )
                    .encode(),
                );
                let _ = writer.flush();
                return Ok(());
            }
        };

        let text = match message.as_text() {
            Ok(t) => t.to_string(),
            Err(_) => continue,
        };
        let parsed = match Json::parse(&text) {
            Ok(v) => v,
            Err(_) => {
                // 回一个 parse error，保持连接继续跑。
                // 码值从生成物里取，不在客户端代码里手写数字。
                let reply = format!(
                    r#"{{"jsonrpc":"2.0","id":null,"error":{{"code":{},"message":"parse error"}}}}"#,
                    agenthost_protocol::ErrorCode::ParseError.wire_code()
                );
                send_reply(&mut writer, &reply, opts)?;
                continue;
            }
        };

        if let Ok(mut log) = requests.lock() {
            log.push(parsed.clone());
        }

        // 通知（无 id）：不回包。
        let is_notification = parsed.get("id").is_none();
        if is_notification && parsed.as_array().is_none() {
            continue;
        }

        // 握手请求默认由内置处理器回答：多数测试要先握手成功才能测业务错误。
        let is_hello = !parsed.is_array()
            && parsed.get_str("method") == Some(agenthost_protocol::METHOD_AGENT_HELLO);
        let reply = if is_hello && !opts.handler_owns_hello {
            default_handler()(&parsed)
        } else {
            (handler)(&parsed)
        };
        let Some(reply) = reply else {
            continue;
        };

        // 只对业务调用装死：握手已经回过了，接下来一个字都不发。
        if opts.silent_after_hello && !is_hello {
            continue;
        }

        if let Some(note) = &opts.prelude {
            // 先插一条通知：客户端在等响应时收到它，必须缓存而不是丢弃。
            send_reply(&mut writer, note, opts)?;
        }
        if let Some(delay) = opts.reply_delay {
            thread::sleep(delay);
        }
        send_reply(&mut writer, &reply, opts)?;
        if !is_hello {
            for frame in &opts.binary_frames {
                writer.write_all(&Frame::new(OpCode::Binary, frame.clone(), true).encode())?;
            }
            writer.flush()?;
        }
    }
}

fn send_reply(writer: &mut TcpStream, text: &str, opts: &FakeServerOptions) -> std::io::Result<()> {
    if opts.fragment_replies {
        // 拆成两帧：第一帧 fin=0，第二帧 continuation fin=1。
        let bytes = text.as_bytes();
        let mid = bytes.len() / 2;
        let (head, tail) = bytes.split_at(mid);
        let f1 = Frame::new(OpCode::Text, head.to_vec(), false);
        let f2 = Frame::new(OpCode::Continuation, tail.to_vec(), true);
        writer.write_all(&f1.encode())?;
        writer.write_all(&f2.encode())?;
    } else {
        let frame = Frame::new(OpCode::Text, text.as_bytes().to_vec(), true);
        writer.write_all(&frame.encode())?;
    }
    writer.flush()
}

// ===========================================================================
// 小工具
// ===========================================================================

fn find_double_crlf(buf: &[u8]) -> Option<usize> {
    buf.windows(4).position(|w| w == b"\r\n\r\n")
}

/// 大小写不敏感地取一个 HTTP 头的值。
fn header_value(head: &[u8], name: &str) -> Option<String> {
    let text = String::from_utf8_lossy(head);
    let lower_name = name.to_ascii_lowercase();
    for line in text.split("\r\n") {
        let Some((k, v)) = line.split_once(':') else {
            continue;
        };
        if k.trim().to_ascii_lowercase() == lower_name {
            return Some(v.trim().to_string());
        }
    }
    None
}

/// 供测试用：把任意字符串编成一帧（服务端视角，不掩码）。
pub fn text_frame(text: &str) -> Vec<u8> {
    Frame::new(OpCode::Text, text.as_bytes().to_vec(), true).encode()
}

/// 供测试用：手工拼一个 Accept-Key 响应头（验证算法用）。
pub fn accept_header_for(key: &str) -> String {
    base64_encode(&websocket_accept(key).into_bytes())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn default_handler_replies_to_hello() {
        let request =
            Json::parse(r#"{"jsonrpc":"2.0","id":1,"method":"agent.hello","params":{}}"#).unwrap();
        let reply = handle_one(&request);
        let parsed = Json::parse(&reply).unwrap();
        assert_eq!(parsed.get("id").unwrap().as_i64(), Some(1));
        let result = parsed.get("result").unwrap();
        assert_eq!(result.get_str("mode"), Some("read-only"));
        assert!(result.get("engine").unwrap().get_bool("headless") == Some(true));
    }

    #[test]
    fn default_handler_keeps_string_ids() {
        // id 是字符串时不能变成 null，否则客户端配不上对。
        let request = Json::parse(r#"{"jsonrpc":"2.0","id":"req-7","method":"x"}"#).unwrap();
        let reply = handle_one(&request);
        assert!(reply.contains(r#""id":"req-7""#), "实际：{}", reply);
    }

    #[test]
    fn header_lookup_is_case_insensitive() {
        let head = b"GET /agent HTTP/1.1\r\nsec-websocket-key: abc\r\n\r\n";
        assert_eq!(
            header_value(head, "Sec-WebSocket-Key").as_deref(),
            Some("abc")
        );
        assert_eq!(header_value(head, "missing"), None);
    }

    #[test]
    fn finds_end_of_headers() {
        assert_eq!(find_double_crlf(b"a\r\n\r\nbody"), Some(1));
        assert_eq!(find_double_crlf(b"no end"), None);
    }

    #[test]
    fn fragmented_reply_still_parses_as_one_message() {
        // 这条测试守住"两帧拼一条消息"的核心假设：
        // 把 fragmenting 选项产出的字节流喂回 read_message，必须还原成原文。
        let text = r#"{"jsonrpc":"2.0","id":1,"result":{"ok":true}}"#;
        let bytes = text.as_bytes();
        let mid = bytes.len() / 2;
        let (head, tail) = bytes.split_at(mid);
        let mut wire = Vec::new();
        wire.extend_from_slice(&Frame::new(OpCode::Text, head.to_vec(), false).encode());
        wire.extend_from_slice(&Frame::new(OpCode::Continuation, tail.to_vec(), true).encode());

        let mut reader = std::io::Cursor::new(wire);
        let mut sink: Vec<u8> = Vec::new();
        let message = read_message(&mut reader, &mut sink, 1024 * 1024).unwrap();
        assert_eq!(message.as_text().unwrap(), text);
    }
}
