//! RFC 6455 帧编解码与消息重组。
//!
//! 分两层，故意分开：
//!
//! - **帧层**（[`Frame`]）只管 2–14 字节头 + 载荷。这里不认语义，坏帧就报错。
//! - **消息层**（[`read_message`]）把分片拼成一条消息，自动处理 ping/pong，
//!   遇到 close 抛 [`FrameError::Closed`]。
//!
//! 为什么必须自己处理分片：引擎侧的服务端会把一条响应拆成
//! `text(fin=0)` + `continuation(fin=1)` 两帧（见 `tests/integration/ws_client.py`
//! 的 `FakeServer`，那个 Python 客户端已按同样规则跑通）。只读单帧的实现
//! 在真实连接上会读到一个不完整的 JSON——然后报"解析失败"，排查半天。
//!
//! 掩码方向：客户端发出的帧**必须**带掩码（RFC 6455 §5.3），服务端发出的帧
//! **不该**带。解码时两边都接受——多包容一点，比因为对端多发一个掩码位就断线好。

use std::fmt;
use std::io::{self, Read, Write};

/// 控制帧载荷上限（RFC 6455 §5.5：125 字节，且不得分片）。
pub const MAX_CONTROL_PAYLOAD: usize = 125;

/// WebSocket opcode。
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum OpCode {
    Continuation,
    Text,
    Binary,
    Close,
    Ping,
    Pong,
}

impl OpCode {
    pub const fn as_u8(self) -> u8 {
        match self {
            OpCode::Continuation => 0x0,
            OpCode::Text => 0x1,
            OpCode::Binary => 0x2,
            OpCode::Close => 0x8,
            OpCode::Ping => 0x9,
            OpCode::Pong => 0xA,
        }
    }

    pub const fn from_u8(v: u8) -> Option<OpCode> {
        match v {
            0x0 => Some(OpCode::Continuation),
            0x1 => Some(OpCode::Text),
            0x2 => Some(OpCode::Binary),
            0x8 => Some(OpCode::Close),
            0x9 => Some(OpCode::Ping),
            0xA => Some(OpCode::Pong),
            _ => None,
        }
    }

    /// 控制帧（close/ping/pong）可插在分片中间，且不得分片。
    pub const fn is_control(self) -> bool {
        matches!(self, OpCode::Close | OpCode::Ping | OpCode::Pong)
    }
}

/// 一帧。`mask` 为 `None` 表示不带掩码（服务端方向）。
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Frame {
    pub fin: bool,
    pub opcode: OpCode,
    pub payload: Vec<u8>,
    pub mask: Option<[u8; 4]>,
}

impl Frame {
    pub fn new(opcode: OpCode, payload: Vec<u8>, fin: bool) -> Frame {
        Frame {
            fin,
            opcode,
            payload,
            mask: None,
        }
    }

    /// 带掩码的帧（客户端发出的所有帧都走这里）。
    pub fn masked(opcode: OpCode, payload: Vec<u8>, fin: bool, key: [u8; 4]) -> Frame {
        Frame {
            fin,
            opcode,
            payload,
            mask: Some(key),
        }
    }

    /// 序列化成一帧字节。
    pub fn encode(&self) -> Vec<u8> {
        let len = self.payload.len();
        let mut out = Vec::with_capacity(len + 14);
        out.push((if self.fin { 0x80 } else { 0 }) | self.opcode.as_u8());
        let mask_bit: u8 = if self.mask.is_some() { 0x80 } else { 0 };
        if len < 126 {
            out.push(mask_bit | len as u8);
        } else if len < 65536 {
            out.push(mask_bit | 126);
            out.extend_from_slice(&(len as u16).to_be_bytes());
        } else {
            out.push(mask_bit | 127);
            out.extend_from_slice(&(len as u64).to_be_bytes());
        }
        match self.mask {
            None => out.extend_from_slice(&self.payload),
            Some(key) => {
                out.extend_from_slice(&key);
                out.extend(self.payload.iter().enumerate().map(|(i, b)| b ^ key[i % 4]));
            }
        }
        out
    }
}

/// 消息层产出：一条完整消息（Text 或 Binary）。
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Message {
    pub opcode: OpCode,
    pub payload: Vec<u8>,
}

impl Message {
    /// 按 UTF-8 解释为文本。Text 帧在消息层已校验过 UTF-8，这里只在类型不对时失败。
    pub fn as_text(&self) -> Result<&str, FrameError> {
        if self.opcode != OpCode::Text {
            return Err(FrameError::Protocol(format!(
                "期望 TEXT 帧，实际是 {:?}",
                self.opcode
            )));
        }
        std::str::from_utf8(&self.payload)
            .map_err(|_| FrameError::Protocol("TEXT 帧不是合法 UTF-8".into()))
    }
}

#[derive(Debug)]
pub enum FrameError {
    Io(io::Error),
    /// 对端违反了帧规则（分片错序、控制帧过大、未知 opcode…）。
    Protocol(String),
    /// 载荷超过上限。在**分配内存之前**就报，避免被一个 8 GiB 的长度字段打爆。
    TooLarge {
        limit: usize,
        got: u64,
    },
    /// 收到 close 帧。`code` 为 1005 表示对端没给状态码。
    Closed {
        code: u16,
        reason: String,
    },
}

impl fmt::Display for FrameError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            FrameError::Io(e) => write!(f, "帧 IO 错误：{}", e),
            FrameError::Protocol(msg) => write!(f, "帧协议错误：{}", msg),
            FrameError::TooLarge { limit, got } => {
                write!(f, "载荷 {} 字节超过上限 {} 字节", got, limit)
            }
            FrameError::Closed { code, reason } => {
                if reason.is_empty() {
                    write!(f, "对端关闭连接（code {}）", code)
                } else {
                    write!(f, "对端关闭连接（code {}：{}）", code, reason)
                }
            }
        }
    }
}

impl std::error::Error for FrameError {}

impl From<io::Error> for FrameError {
    fn from(e: io::Error) -> Self {
        FrameError::Io(e)
    }
}

/// 读满 `buf`；对端中途断开时给出比 `io::Error` 更像人话的错误。
fn read_full(r: &mut dyn Read, buf: &mut [u8]) -> Result<(), FrameError> {
    match r.read_exact(buf) {
        Ok(()) => Ok(()),
        Err(e) if e.kind() == io::ErrorKind::UnexpectedEof => {
            Err(FrameError::Protocol("连接在帧中间断开".into()))
        }
        Err(e) => Err(FrameError::Io(e)),
    }
}

/// 读一帧。`max_payload` 是单帧载荷上限（用来提前拒绝荒谬的长度字段）。
pub fn read_frame(r: &mut dyn Read, max_payload: usize) -> Result<Frame, FrameError> {
    let mut head = [0u8; 2];
    read_full(r, &mut head)?;

    let fin = head[0] & 0x80 != 0;
    let rsv = head[0] & 0x70;
    if rsv != 0 {
        // 我们从不协商扩展，收到非零 RSV 说明对端以为有扩展。
        return Err(FrameError::Protocol(format!(
            "RSV 位非零（0x{:02x}），本实现不支持扩展",
            rsv
        )));
    }
    let opcode_raw = head[0] & 0x0F;
    let opcode = OpCode::from_u8(opcode_raw)
        .ok_or_else(|| FrameError::Protocol(format!("未知 opcode 0x{:x}", opcode_raw)))?;
    let masked = head[1] & 0x80 != 0;
    let len7 = head[1] & 0x7F;

    let len: u64 = match len7 {
        126 => {
            let mut ext = [0u8; 2];
            read_full(r, &mut ext)?;
            u16::from_be_bytes(ext) as u64
        }
        127 => {
            let mut ext = [0u8; 8];
            read_full(r, &mut ext)?;
            u64::from_be_bytes(ext)
        }
        n => n as u64,
    };

    if opcode.is_control() {
        if len > MAX_CONTROL_PAYLOAD as u64 {
            return Err(FrameError::Protocol(format!(
                "控制帧载荷 {} 字节超过 125",
                len
            )));
        }
        if !fin {
            return Err(FrameError::Protocol("控制帧不得分片".into()));
        }
    }
    if len > max_payload as u64 {
        return Err(FrameError::TooLarge {
            limit: max_payload,
            got: len,
        });
    }

    let mask = if masked {
        let mut key = [0u8; 4];
        read_full(r, &mut key)?;
        Some(key)
    } else {
        None
    };

    let mut payload = vec![0u8; len as usize];
    read_full(r, &mut payload)?;
    if let Some(key) = mask {
        for (i, b) in payload.iter_mut().enumerate() {
            *b ^= key[i % 4];
        }
    }

    Ok(Frame {
        fin,
        opcode,
        payload,
        mask,
    })
}

/// 读一条完整消息。
///
/// - 自动回 pong（这是心跳唯一能落地的地方：协议里没有 `agent.ping` 方法，
///   保活全靠任意帧，所以绝不能忽略 ping）。
/// - 忽略 pong。
/// - 收到 close 返回 [`FrameError::Closed`]，由上层决定是重连还是报错。
/// - `max_message` 是重组后的总长上限；分片累加超限立刻报错。
pub fn read_message(
    r: &mut dyn Read,
    w: &mut dyn Write,
    max_message: usize,
) -> Result<Message, FrameError> {
    let mut frag_opcode: Option<OpCode> = None;
    let mut frag_buf: Vec<u8> = Vec::new();

    loop {
        // 单帧不可能超过整条消息上限。
        let frame = read_frame(r, max_message)?;
        match frame.opcode {
            OpCode::Ping => {
                let pong = Frame::new(OpCode::Pong, frame.payload, true);
                w.write_all(&pong.encode())?;
                w.flush()?;
                continue;
            }
            OpCode::Pong => continue,
            OpCode::Close => {
                let (code, reason) = parse_close(&frame.payload);
                return Err(FrameError::Closed { code, reason });
            }
            OpCode::Text | OpCode::Binary => {
                if frag_opcode.is_some() {
                    return Err(FrameError::Protocol(
                        "上一条消息还没结束，又收到新的数据帧".into(),
                    ));
                }
                if frame.fin {
                    let msg = Message {
                        opcode: frame.opcode,
                        payload: frame.payload,
                    };
                    validate(&msg)?;
                    return Ok(msg);
                }
                frag_opcode = Some(frame.opcode);
                frag_buf = frame.payload;
            }
            OpCode::Continuation => {
                let Some(op) = frag_opcode else {
                    return Err(FrameError::Protocol(
                        "收到 continuation 帧，但前面没有未完成的数据帧".into(),
                    ));
                };
                if frag_buf.len() + frame.payload.len() > max_message {
                    return Err(FrameError::TooLarge {
                        limit: max_message,
                        got: (frag_buf.len() + frame.payload.len()) as u64,
                    });
                }
                frag_buf.extend_from_slice(&frame.payload);
                if frame.fin {
                    let msg = Message {
                        opcode: op,
                        payload: std::mem::take(&mut frag_buf),
                    };
                    validate(&msg)?;
                    return Ok(msg);
                }
            }
        }
    }
}

/// TEXT 消息必须是合法 UTF-8（RFC 6455 §5.6）。在这里一次性校验，
/// 上层拿到 `&str` 就不必再容错。
fn validate(msg: &Message) -> Result<(), FrameError> {
    if msg.opcode == OpCode::Text {
        std::str::from_utf8(&msg.payload)
            .map_err(|_| FrameError::Protocol("TEXT 消息不是合法 UTF-8".into()))?;
    }
    Ok(())
}

/// 解析 close 帧载荷：`[u16 code][reason utf-8]`。
/// 空载荷按 RFC 记为 1005（"没有状态码"）。
pub fn parse_close(payload: &[u8]) -> (u16, String) {
    if payload.is_empty() {
        return (1005, String::new());
    }
    if payload.len() == 1 {
        // 1 字节载荷本身违法；不给状态码更安全。
        return (1002, String::new());
    }
    let code = u16::from_be_bytes([payload[0], payload[1]]);
    let reason = String::from_utf8_lossy(&payload[2..]).into_owned();
    (code, reason)
}

/// 构造 close 帧载荷。
pub fn close_payload(code: u16, reason: &str) -> Vec<u8> {
    // 控制帧上限 125 字节，减 2 字节状态码后给原因留 123 字节。
    let mut out = Vec::with_capacity(2 + reason.len());
    out.extend_from_slice(&code.to_be_bytes());
    let mut budget = MAX_CONTROL_PAYLOAD - 2;
    for ch in reason.chars() {
        let n = ch.len_utf8();
        if n > budget {
            break;
        }
        budget -= n;
        let mut tmp = [0u8; 4];
        out.extend_from_slice(ch.encode_utf8(&mut tmp).as_bytes());
    }
    out
}

// ===========================================================================
// 测试
// ===========================================================================

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::Cursor;

    fn read_all(bytes: &[u8], max: usize) -> Result<Message, FrameError> {
        let mut r = Cursor::new(bytes.to_vec());
        let mut w: Vec<u8> = Vec::new();
        read_message(&mut r, &mut w, max)
    }

    #[test]
    fn encodes_and_decodes_text_frame() {
        let f = Frame::new(OpCode::Text, b"hello".to_vec(), true);
        let wire = f.encode();
        assert_eq!(wire[0], 0x81, "FIN + TEXT");
        assert_eq!(wire[1], 5, "无掩码、长度 5");
        let mut r = Cursor::new(wire);
        let back = read_frame(&mut r, 1024).unwrap();
        assert!(back.fin, "解出来的帧必须是 fin=1");
        assert_eq!(back.opcode, OpCode::Text);
        assert_eq!(back.payload, b"hello");
        assert_eq!(back.mask, None);
    }

    #[test]
    fn handles_extended_length_forms() {
        // 126 载荷 → 126 + u16
        let p = vec![b'x'; 126];
        let wire = Frame::new(OpCode::Binary, p.clone(), true).encode();
        assert_eq!(&wire[..4], &[0x82, 126, 0x00, 126]);
        let mut r = Cursor::new(wire);
        assert_eq!(read_frame(&mut r, 1 << 20).unwrap().payload, p);

        // 70000 载荷 → 127 + u64
        let p = vec![b'y'; 70_000];
        let wire = Frame::new(OpCode::Binary, p.clone(), true).encode();
        assert_eq!(wire[1], 127);
        let mut r = Cursor::new(wire);
        assert_eq!(read_frame(&mut r, 1 << 20).unwrap().payload, p);
    }

    #[test]
    fn decodes_masked_frame() {
        // 客户端方向：必须带掩码。用固定 key 方便断言。
        let key = [0x37, 0xfa, 0x21, 0x3d];
        let wire = Frame::masked(OpCode::Text, b"Hello".to_vec(), true, key).encode();
        assert_eq!(wire[1] & 0x80, 0x80, "MASK 位必须置位");
        let mut r = Cursor::new(wire);
        let f = read_frame(&mut r, 1024).unwrap();
        assert_eq!(f.payload, b"Hello", "解掩码后必须是原文");
        assert_eq!(f.mask, Some(key));
    }

    #[test]
    fn reassembles_fragmented_message() {
        // 这就是服务端真实会做的事：text(fin=0) + continuation(fin=1)。
        // Python 参考客户端与引擎侧 FakeServer 都这么发。
        let mut wire = Vec::new();
        wire.extend(Frame::new(OpCode::Text, "你好".as_bytes().to_vec(), false).encode());
        wire.extend(Frame::new(OpCode::Continuation, "，".as_bytes().to_vec(), false).encode());
        wire.extend(Frame::new(OpCode::Continuation, "世界".as_bytes().to_vec(), true).encode());

        let msg = read_all(&wire, 1024).expect("应当拼成一条消息");
        assert_eq!(msg.opcode, OpCode::Text);
        assert_eq!(msg.as_text().unwrap(), "你好，世界");
    }

    #[test]
    fn answers_ping_even_between_fragments() {
        let mut wire = Vec::new();
        wire.extend(Frame::new(OpCode::Text, b"ab".to_vec(), false).encode());
        wire.extend(Frame::new(OpCode::Ping, b"ping!".to_vec(), true).encode());
        wire.extend(Frame::new(OpCode::Continuation, b"cd".to_vec(), true).encode());

        let mut r = Cursor::new(wire);
        let mut w: Vec<u8> = Vec::new();
        let msg = read_message(&mut r, &mut w, 1024).unwrap();
        assert_eq!(msg.payload, b"abcd");
        // 写出去的那一帧必须是 PONG 且回原样载荷。
        let mut rr = Cursor::new(w);
        let pong = read_frame(&mut rr, 1024).unwrap();
        assert_eq!(pong.opcode, OpCode::Pong);
        assert_eq!(pong.payload, b"ping!", "pong 必须带回原载荷");
    }

    #[test]
    fn close_frame_becomes_closed_error() {
        let wire = Frame::new(OpCode::Close, close_payload(1000, "bye"), true).encode();
        match read_all(&wire, 1024) {
            Err(FrameError::Closed { code, reason }) => {
                assert_eq!(code, 1000);
                assert_eq!(reason, "bye");
            }
            other => panic!("期望 Closed，实际 {:?}", other),
        }
    }

    #[test]
    fn close_without_payload_is_1005() {
        let wire = Frame::new(OpCode::Close, Vec::new(), true).encode();
        match read_all(&wire, 1024) {
            Err(FrameError::Closed { code, .. }) => assert_eq!(code, 1005),
            other => panic!("期望 Closed，实际 {:?}", other),
        }
    }

    #[test]
    fn rejects_fragment_protocol_violations() {
        // continuation 没有起始帧
        let wire = Frame::new(OpCode::Continuation, b"x".to_vec(), true).encode();
        assert!(matches!(
            read_all(&wire, 1024),
            Err(FrameError::Protocol(_))
        ));

        // 分片未结束又来新数据帧
        let mut wire = Vec::new();
        wire.extend(Frame::new(OpCode::Text, b"a".to_vec(), false).encode());
        wire.extend(Frame::new(OpCode::Text, b"b".to_vec(), true).encode());
        assert!(matches!(
            read_all(&wire, 1024),
            Err(FrameError::Protocol(_))
        ));

        // 控制帧分片
        let mut wire = Vec::new();
        wire.extend(Frame::new(OpCode::Ping, b"p".to_vec(), false).encode());
        assert!(matches!(
            read_all(&wire, 1024),
            Err(FrameError::Protocol(_))
        ));

        // 控制帧超过 125 字节
        let wire = Frame::new(OpCode::Ping, vec![0u8; 200], true).encode();
        assert!(matches!(
            read_all(&wire, 1 << 20),
            Err(FrameError::Protocol(_))
        ));

        // 未知 opcode
        let mut wire = vec![0x85u8, 0];
        wire.truncate(2);
        assert!(matches!(
            read_all(&wire, 1024),
            Err(FrameError::Protocol(_))
        ));
    }

    #[test]
    fn rejects_oversized_payload_before_allocating() {
        // 手工造一个声称 8 GiB 的帧头：必须在分配内存前就拒绝。
        let mut wire = vec![0x82u8, 127];
        wire.extend_from_slice(&(8u64 * 1024 * 1024 * 1024).to_be_bytes());
        let mut r = Cursor::new(wire);
        match read_frame(&mut r, 1024) {
            Err(FrameError::TooLarge { limit, got }) => {
                assert_eq!(limit, 1024);
                assert_eq!(got, 8 * 1024 * 1024 * 1024);
            }
            other => panic!("期望 TooLarge，实际 {:?}", other),
        }
    }

    #[test]
    fn rejects_nonzero_rsv_bits() {
        let wire = vec![0xF1u8, 0]; // RSV1..3 全置位 + TEXT
        let mut r = Cursor::new(wire);
        assert!(matches!(
            read_frame(&mut r, 1024),
            Err(FrameError::Protocol(_))
        ));
    }

    #[test]
    fn rejects_invalid_utf8_text() {
        // 0xFF 不是合法 UTF-8 起始字节。
        let wire = Frame::new(OpCode::Text, vec![0xff, 0xfe], true).encode();
        assert!(matches!(
            read_all(&wire, 1024),
            Err(FrameError::Protocol(_))
        ));
        // 同样的字节放在 Binary 里就合法。
        let wire = Frame::new(OpCode::Binary, vec![0xff, 0xfe], true).encode();
        assert!(read_all(&wire, 1024).is_ok());
    }

    #[test]
    fn rejects_truncated_frame() {
        let wire = Frame::new(OpCode::Text, b"hello".to_vec(), true).encode();
        for cut in 1..wire.len() {
            let mut r = Cursor::new(wire[..cut].to_vec());
            assert!(
                read_frame(&mut r, 1024).is_err(),
                "截到 {} 字节必须报错",
                cut
            );
        }
    }
}
