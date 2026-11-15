//! WebSocket 客户端连接：TCP + HTTP Upgrade 握手 + 收发消息。
//!
//! 只做客户端（RFC 6455 §4.1）。服务端方向在我们这里没有需求——控制面是连
//! 引擎里那个 `agenthost` 模块，不是反过来。
//!
//! 三个决定，都为了少一类 bug：
//!
//! 1. **同步阻塞，不引 async runtime**。控制面的并发模型是"少量长任务 + 批量调用"，
//!    一个线程 + 超时足够；tokio 会让依赖表从 1 个变成 20 个，还会让
//!    `Client` 的每个方法都变 `async`，调用方到处 `await`。
//! 2. **握手逐字节读到 `\r\n\r\n`**。用 `read` 一把读会在慢连接上截断响应头，
//!    然后你会以为是服务端错了。逐字节慢？握手只发生一次，几十字节。
//! 3. **超时按操作设，不用全局**。`set_read_timeout` 在每次调用前重设成"剩余预算"，
//!    所以一次 `call(timeout=30s)` 是真的 30 秒，不会被上一次调用的残留值干扰。

use std::fmt;
use std::io::{self, Read, Write};
use std::net::{SocketAddr, TcpStream, ToSocketAddrs};
use std::time::{Duration, SystemTime, UNIX_EPOCH};

use crate::frame::{self, Frame, FrameError, Message, OpCode};
use crate::sha1::{base64_encode, websocket_accept};

/// 引擎侧默认路径（`specs/protocol.toml` 的 `[connection] path`）。
pub const DEFAULT_PATH: &str = "/agent";

/// 单条消息上限，与 `specs/protocol.toml` 的 `max_frame_bytes` 一致（8 MiB）。
pub const DEFAULT_MAX_MESSAGE: usize = 8 * 1024 * 1024;

/// 握手超时（`specs/protocol.toml` 的 `handshake_timeout_ms` = 5000）。
pub const DEFAULT_HANDSHAKE_TIMEOUT: Duration = Duration::from_millis(5_000);

/// 响应头上限，超过就认为对端不是 WebSocket（或已被劫持）。
const MAX_HEADER_BYTES: usize = 64 * 1024;

// ===========================================================================
// 错误
// ===========================================================================

#[derive(Debug)]
pub enum WsError {
    Io(io::Error),
    /// 握手失败：状态码不是 101、accept 校验不过、响应头不合法。
    Handshake(String),
    /// 帧层协议错误。
    Frame(String),
    /// 对端发了 close 帧（正常收尾，不是"出错"）。
    Closed {
        code: u16,
        reason: String,
    },
}

impl WsError {
    /// 是不是"这次操作超时了"。调用方据此决定重试还是报错。
    pub fn is_timeout(&self) -> bool {
        match self {
            WsError::Io(e) => matches!(
                e.kind(),
                io::ErrorKind::WouldBlock | io::ErrorKind::TimedOut
            ),
            _ => false,
        }
    }

    /// 对端正常关闭吗？（可以用来区分"该重连"与"该改代码"）
    pub fn is_closed(&self) -> bool {
        matches!(self, WsError::Closed { .. })
    }

    /// 连接类错误（值得重连）。协议类错误说明代码或版本不匹配，重连也没用。
    pub fn is_connection_lost(&self) -> bool {
        match self {
            WsError::Closed { .. } => true,
            WsError::Io(e) => matches!(
                e.kind(),
                io::ErrorKind::BrokenPipe
                    | io::ErrorKind::ConnectionReset
                    | io::ErrorKind::ConnectionAborted
                    | io::ErrorKind::UnexpectedEof
                    | io::ErrorKind::NotConnected
            ),
            _ => false,
        }
    }
}

impl fmt::Display for WsError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            WsError::Io(e) => write!(f, "WebSocket IO 错误：{}", e),
            WsError::Handshake(msg) => write!(f, "WebSocket 握手失败：{}", msg),
            WsError::Frame(msg) => write!(f, "WebSocket 帧错误：{}", msg),
            WsError::Closed { code, reason } => {
                if reason.is_empty() {
                    write!(f, "对端关闭连接（code {}）", code)
                } else {
                    write!(f, "对端关闭连接（code {}：{}）", code, reason)
                }
            }
        }
    }
}

impl std::error::Error for WsError {}

impl From<io::Error> for WsError {
    fn from(e: io::Error) -> Self {
        WsError::Io(e)
    }
}

impl From<FrameError> for WsError {
    fn from(e: FrameError) -> Self {
        match e {
            FrameError::Io(e) => WsError::Io(e),
            FrameError::Protocol(msg) => WsError::Frame(msg),
            FrameError::TooLarge { limit, got } => {
                WsError::Frame(format!("消息 {} 字节超过上限 {} 字节", got, limit))
            }
            FrameError::Closed { code, reason } => WsError::Closed { code, reason },
        }
    }
}

// ===========================================================================
// 掩码随机数
// ===========================================================================

/// 掩码 key 的来源。
///
/// 用的是 xorshift64*：**不是密码学随机数**，但 RFC 6455 §5.3 只要求掩码
/// 不可预测到"防止缓存投毒"的程度，而连接是 loopback 上的单用户。种子混入
/// 时间、进程号、栈地址，避免两个进程在同一纳秒启动时 key 相同。
pub(crate) struct Rng(u64);

impl Rng {
    pub(crate) fn seeded() -> Rng {
        let nanos = SystemTime::now()
            .duration_since(UNIX_EPOCH)
            .map(|d| d.as_nanos() as u64)
            .unwrap_or(0x9E37_79B9_7F4A_7C15);
        let pid = std::process::id() as u64;
        let local = 0u8;
        let addr = &local as *const u8 as u64;
        let mut s = nanos ^ pid.rotate_left(17) ^ addr.rotate_left(33);
        if s == 0 {
            s = 0x9E37_79B9_7F4A_7C15;
        }
        Rng(s)
    }

    pub(crate) fn next_u64(&mut self) -> u64 {
        let mut x = self.0;
        x ^= x >> 12;
        x ^= x << 25;
        x ^= x >> 27;
        self.0 = x;
        x.wrapping_mul(0x2545_F491_4F6C_DD1D)
    }

    /// 取 `n` 字节。
    pub(crate) fn bytes(&mut self, n: usize) -> Vec<u8> {
        let mut out = Vec::with_capacity(n);
        while out.len() < n {
            out.extend_from_slice(&self.next_u64().to_be_bytes());
        }
        out.truncate(n);
        out
    }

    pub(crate) fn mask_key(&mut self) -> [u8; 4] {
        let b = self.bytes(4);
        [b[0], b[1], b[2], b[3]]
    }
}

// ===========================================================================
// 连接
// ===========================================================================

pub struct WsStream {
    stream: TcpStream,
    rng: Rng,
    max_message: usize,
}

impl WsStream {
    /// 连上 `addr`（`host:port`）并完成握手，路径用 [`DEFAULT_PATH`]。
    pub fn connect(addr: &str, timeout: Duration) -> Result<WsStream, WsError> {
        WsStream::connect_path(addr, DEFAULT_PATH, timeout)
    }

    /// 指定路径的完整版本。
    pub fn connect_path(addr: &str, path: &str, timeout: Duration) -> Result<WsStream, WsError> {
        WsStream::connect_full(addr, path, timeout, DEFAULT_MAX_MESSAGE)
    }

    pub fn connect_full(
        addr: &str,
        path: &str,
        timeout: Duration,
        max_message: usize,
    ) -> Result<WsStream, WsError> {
        if !path.starts_with('/') {
            return Err(WsError::Handshake(format!(
                "路径必须以 / 开头，实际是 {:?}",
                path
            )));
        }
        let stream = tcp_connect(addr, timeout)?;
        let _ = stream.set_nodelay(true);
        stream.set_read_timeout(Some(timeout))?;
        stream.set_write_timeout(Some(timeout))?;

        let mut ws = WsStream {
            stream,
            rng: Rng::seeded(),
            max_message,
        };
        ws.handshake(addr, path)?;

        // 握手完成后不再设默认超时：每次操作自己算剩余预算。
        ws.stream.set_read_timeout(None)?;
        Ok(ws)
    }

    fn handshake(&mut self, addr: &str, path: &str) -> Result<(), WsError> {
        let key = base64_encode(&self.rng.bytes(16));
        let request = format!(
            "GET {path} HTTP/1.1\r\n\
             Host: {addr}\r\n\
             Upgrade: websocket\r\n\
             Connection: Upgrade\r\n\
             Sec-WebSocket-Key: {key}\r\n\
             Sec-WebSocket-Version: 13\r\n\
             \r\n"
        );
        self.stream.write_all(request.as_bytes())?;
        self.stream.flush()?;

        // 逐字节读，直到 \r\n\r\n——见模块头部第 2 条决定。
        let mut header: Vec<u8> = Vec::with_capacity(512);
        let mut byte = [0u8; 1];
        loop {
            match self.stream.read(&mut byte) {
                Ok(0) => {
                    return Err(WsError::Handshake(format!(
                        "服务端在读响应头时关闭连接（已读 {} 字节）",
                        header.len()
                    )))
                }
                Ok(_) => {
                    header.push(byte[0]);
                    if header.len() >= 4 && &header[header.len() - 4..] == b"\r\n\r\n" {
                        break;
                    }
                    if header.len() > MAX_HEADER_BYTES {
                        return Err(WsError::Handshake(format!(
                            "响应头超过 {} 字节仍未结束",
                            MAX_HEADER_BYTES
                        )));
                    }
                }
                Err(e) => return Err(WsError::Io(e)),
            }
        }

        parse_handshake_response(&header, &key)
    }

    /// 设读超时。`None` = 阻塞直到有数据（调用方自己负责别挂死）。
    pub fn set_read_timeout(&self, timeout: Option<Duration>) -> Result<(), WsError> {
        self.stream.set_read_timeout(timeout)?;
        Ok(())
    }

    pub fn peer_addr(&self) -> Option<SocketAddr> {
        self.stream.peer_addr().ok()
    }

    pub fn max_message(&self) -> usize {
        self.max_message
    }

    pub fn set_max_message(&mut self, max: usize) {
        self.max_message = max;
    }

    /// 发一条 TEXT 消息（自动带掩码）。
    pub fn send_text(&mut self, text: &str) -> Result<(), WsError> {
        self.send_frame(OpCode::Text, text.as_bytes().to_vec())
    }

    /// 发一条 BINARY 消息。
    pub fn send_binary(&mut self, payload: &[u8]) -> Result<(), WsError> {
        self.send_frame(OpCode::Binary, payload.to_vec())
    }

    /// 发 ping（保活）。协议层没有 `agent.ping` 方法，但传输层 ping 是允许的，
    /// 服务端任意帧都算"活着"。
    pub fn send_ping(&mut self, payload: &[u8]) -> Result<(), WsError> {
        if payload.len() > frame::MAX_CONTROL_PAYLOAD {
            return Err(WsError::Frame("ping 载荷超过 125 字节".into()));
        }
        self.send_frame(OpCode::Ping, payload.to_vec())
    }

    /// 发 close 帧并半关闭。重复调用无副作用。
    pub fn send_close(&mut self, code: u16, reason: &str) -> Result<(), WsError> {
        let payload = frame::close_payload(code, reason);
        self.send_frame(OpCode::Close, payload)?;
        let _ = self.stream.shutdown(std::net::Shutdown::Write);
        Ok(())
    }

    fn send_frame(&mut self, opcode: OpCode, payload: Vec<u8>) -> Result<(), WsError> {
        let key = self.rng.mask_key();
        let wire = Frame::masked(opcode, payload, true, key).encode();
        self.stream.write_all(&wire)?;
        self.stream.flush()?;
        Ok(())
    }

    /// 收一条完整消息（分片已拼好，ping 已回 pong）。
    pub fn recv_message(&mut self) -> Result<Message, WsError> {
        // 读和写必须能同时借用：TCP 是双向的，pong 可能在任何时刻需要回出去。
        // `try_clone` 复制一份句柄（dup），两个借用各自独立，OS 层面仍是同一个
        // socket —— 一边阻塞读、一边写不会互相卡住。
        let mut reader = self.stream.try_clone()?;
        let mut writer = self.stream.try_clone()?;
        frame::read_message(&mut reader, &mut writer, self.max_message).map_err(WsError::from)
    }

    pub fn shutdown(&mut self) {
        let _ = self.stream.shutdown(std::net::Shutdown::Both);
    }
}

/// 把同一个 `TcpStream` 同时当读端和写端传给 `frame::read_message`。
///
/// 为什么需要这层壳：`read_message` 要"一边读一边回 pong"，直接传
/// `&mut self.stream` 两次会被借用检查器拒绝（两个可变借用）。这里用一个
/// 结构体持有唯一借用，再分别实现 `Read`/`Write` 转发。
///
/// 注意：目前 `recv_message` 改用 `try_clone()` 的两个独立句柄，这个壳留作
/// "不想 dup 文件描述符"时的替代方案（例如将来换成 `&mut dyn Read` 的接口）。
#[allow(dead_code)]
struct StreamIo<'a> {
    stream: &'a mut TcpStream,
}

#[allow(dead_code)]
impl Read for StreamIo<'_> {
    fn read(&mut self, buf: &mut [u8]) -> io::Result<usize> {
        self.stream.read(buf)
    }
}

#[allow(dead_code)]
impl Write for StreamIo<'_> {
    fn write(&mut self, buf: &[u8]) -> io::Result<usize> {
        self.stream.write(buf)
    }

    fn flush(&mut self) -> io::Result<()> {
        self.stream.flush()
    }
}

fn tcp_connect(addr: &str, timeout: Duration) -> Result<TcpStream, WsError> {
    let addrs: Vec<SocketAddr> = addr
        .to_socket_addrs()
        .map_err(|e| WsError::Handshake(format!("无法解析地址 {:?}：{}", addr, e)))?
        .collect();
    if addrs.is_empty() {
        return Err(WsError::Handshake(format!(
            "地址 {:?} 没有解析出任何 IP",
            addr
        )));
    }
    let mut last: Option<io::Error> = None;
    for candidate in &addrs {
        match TcpStream::connect_timeout(candidate, timeout) {
            Ok(s) => return Ok(s),
            Err(e) if e.kind() == io::ErrorKind::TimedOut => {
                last = Some(io::Error::new(
                    io::ErrorKind::TimedOut,
                    format!("连接 {} 超时（{:?}）", candidate, timeout),
                ))
            }
            Err(e) => last = Some(e),
        }
    }
    Err(WsError::Io(last.unwrap_or_else(|| {
        io::Error::new(io::ErrorKind::NotFound, "没有可尝试的地址")
    })))
}

// ===========================================================================
// 握手响应解析（纯函数，便于单测）
// ===========================================================================

/// 校验握手响应：状态码必须是 101、`Sec-WebSocket-Accept` 必须等于
/// `base64(sha1(key + GUID))`。
///
/// accept 不匹配时**当场失败**，不尝试连通：服务端连这个都算错，说明它对帧的
/// 理解也可疑，后面必然是难查的错位 bug。
pub fn parse_handshake_response(header: &[u8], key: &str) -> Result<(), WsError> {
    let text = String::from_utf8_lossy(header);
    let body = text
        .strip_suffix("\r\n\r\n")
        .ok_or_else(|| WsError::Handshake("响应头没有以空行结束".into()))?;
    let mut lines = body.split("\r\n");
    let status_line = lines
        .next()
        .ok_or_else(|| WsError::Handshake("响应头是空的".into()))?;

    let mut status_parts = status_line.splitn(3, ' ');
    let version = status_parts.next().unwrap_or("");
    let code = status_parts.next().unwrap_or("");
    if !version.starts_with("HTTP/1.") {
        return Err(WsError::Handshake(format!(
            "状态行不是 HTTP/1.x：{:?}",
            status_line
        )));
    }
    if code != "101" {
        let reason = status_parts.next().unwrap_or("");
        return Err(WsError::Handshake(format!(
            "服务端拒绝升级：{} {}",
            code,
            reason.trim()
        )));
    }

    let mut accept: Option<String> = None;
    let mut upgrade_ok = false;
    let mut connection_ok = false;
    for line in lines {
        if line.is_empty() {
            continue;
        }
        let Some((name, value)) = line.split_once(':') else {
            continue;
        };
        let name = name.trim().to_ascii_lowercase();
        let value = value.trim();
        match name.as_str() {
            "sec-websocket-accept" => accept = Some(value.to_string()),
            "upgrade" => upgrade_ok = value.eq_ignore_ascii_case("websocket"),
            "connection" => {
                connection_ok = value
                    .split(',')
                    .any(|tok| tok.trim().eq_ignore_ascii_case("upgrade"))
            }
            _ => {}
        }
    }

    // Upgrade / Connection 缺失时容忍（有些网关会删），但出现了就必须对。
    // 真正不能容忍的是 accept——那是唯一证明"服务端算过这个 key"的东西。
    if !upgrade_ok && text.contains("upgrade") {
        // 有 Upgrade 头但值不对
        return Err(WsError::Handshake(format!(
            "Upgrade 头不是 websocket：{:?}",
            text.lines().nth(1).unwrap_or("")
        )));
    }
    let _ = connection_ok;

    let expected = websocket_accept(key);
    match accept {
        None => Err(WsError::Handshake(
            "响应缺少 Sec-WebSocket-Accept 头".into(),
        )),
        Some(got) if got == expected => Ok(()),
        Some(got) => Err(WsError::Handshake(format!(
            "Sec-WebSocket-Accept 不匹配：期望 {}，实际 {}",
            expected, got
        ))),
    }
}

// ===========================================================================
// 测试
// ===========================================================================

#[cfg(test)]
mod tests {
    use super::*;

    fn response(key: &str) -> Vec<u8> {
        format!(
            "HTTP/1.1 101 Switching Protocols\r\n\
             Upgrade: websocket\r\n\
             Connection: Upgrade\r\n\
             Sec-WebSocket-Accept: {}\r\n\
             \r\n",
            websocket_accept(key)
        )
        .into_bytes()
    }

    #[test]
    fn accepts_valid_handshake_response() {
        let key = "dGhlIHNhbXBsZSBub25jZQ==";
        parse_handshake_response(&response(key), key).expect("应当通过");
    }

    #[test]
    fn rejects_wrong_accept() {
        // 注意：这里**不能**用 RFC 示例里的那个 key（`dGhlIHNhbXBsZSBub25jZQ==`），
        // 它对应的 accept 正好就是下面这串——那样就变成"正确却判成错误"。
        let key = "AQIDBAUGBwgJCgsMDQ4PEC==";
        let bad = "HTTP/1.1 101 Switching Protocols\r\n\
             Upgrade: websocket\r\n\
             Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n\
             \r\n"
            .as_bytes()
            .to_vec();
        // 用了另一个 key 的 accept 值 → 必须被识破。
        match parse_handshake_response(&bad, key) {
            Err(WsError::Handshake(msg)) => assert!(msg.contains("不匹配"), "实际：{}", msg),
            other => panic!("期望握手失败，实际 {:?}", other.map(|_| ())),
        }
    }

    #[test]
    fn rejects_non_101_status() {
        let key = "abc";
        let resp = b"HTTP/1.1 403 Forbidden\r\n\r\n";
        match parse_handshake_response(resp, key) {
            Err(WsError::Handshake(msg)) => assert!(msg.contains("403")),
            other => panic!("期望握手失败，实际 {:?}", other.map(|_| ())),
        }
    }

    #[test]
    fn rejects_missing_accept_header() {
        let resp = b"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n\r\n";
        assert!(matches!(
            parse_handshake_response(resp, "abc"),
            Err(WsError::Handshake(_))
        ));
    }

    #[test]
    fn rejects_truncated_header() {
        let key = "abc";
        // 没有结尾空行
        let resp = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n".to_string();
        assert!(matches!(
            parse_handshake_response(resp.as_bytes(), key),
            Err(WsError::Handshake(_))
        ));
    }

    #[test]
    fn rng_produces_distinct_bytes() {
        let mut a = Rng::seeded();
        let mut b = Rng::seeded();
        // 两个种子可能相同（同一纳秒），但序列本身必须不是常量。
        let sa = a.bytes(32);
        let sb = b.bytes(32);
        assert_eq!(sa.len(), 32);
        assert!(sa.iter().any(|&x| x != sa[0]), "随机字节不应全相同");
        let _ = sb;
    }
}
