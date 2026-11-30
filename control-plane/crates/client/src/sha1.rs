//! SHA-1 与 Base64：只为了 WebSocket 握手那一行。
//!
//! RFC 6455 §4.1 要求客户端算出
//! `Sec-WebSocket-Accept = base64(sha1(Sec-WebSocket-Key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"))`
//! 并校验服务端回的值。依赖表只有 `agenthost-protocol`，所以这两样得自己实现。
//!
//! **安全边界（重要）**：这里的 SHA-1 与 Base64 **只用于握手校验**，
//! 不用于任何机密性/完整性目的。SHA-1 早已不适合做签名，本文件也不打算改变这一点；
//! 握手用它是协议规定的，与安全强度无关。Base64 同理，不是加密。
//!
//! Base64 只做标准字母表（`+` `/` `=`），不做 URL-safe——WS 握手按 RFC 4648 §4。

use std::fmt;

/// WebSocket 握手 GUID（RFC 6455 §1.3，固定值，不是密钥）。
pub const WS_GUID: &str = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

// ===========================================================================
// SHA-1
// ===========================================================================

/// 计算 SHA-1 摘要（RFC 3174）。
pub fn sha1(data: &[u8]) -> [u8; 20] {
    let mut h: [u32; 5] = [0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0];

    // 填充：0x80，然后补零到 56 (mod 64)，最后 8 字节大端比特长度。
    let bit_len = (data.len() as u64).wrapping_mul(8);
    let mut block: Vec<u8> = Vec::with_capacity(data.len() + 72);
    block.extend_from_slice(data);
    block.push(0x80);
    while block.len() % 64 != 56 {
        block.push(0);
    }
    block.extend_from_slice(&bit_len.to_be_bytes());

    for chunk in block.chunks_exact(64) {
        let mut w = [0u32; 80];
        for i in 0..16 {
            w[i] = u32::from_be_bytes([
                chunk[i * 4],
                chunk[i * 4 + 1],
                chunk[i * 4 + 2],
                chunk[i * 4 + 3],
            ]);
        }
        for i in 16..80 {
            w[i] = (w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16]).rotate_left(1);
        }

        let (mut a, mut b, mut c, mut d, mut e) = (h[0], h[1], h[2], h[3], h[4]);
        for (i, wi) in w.iter().enumerate() {
            let (f, k) = if i < 20 {
                ((b & c) | ((!b) & d), 0x5A82_7999u32)
            } else if i < 40 {
                (b ^ c ^ d, 0x6ED9_EBA1u32)
            } else if i < 60 {
                ((b & c) | (b & d) | (c & d), 0x8F1B_BCDCu32)
            } else {
                (b ^ c ^ d, 0xCA62_C1D6u32)
            };
            let tmp = a
                .rotate_left(5)
                .wrapping_add(f)
                .wrapping_add(e)
                .wrapping_add(k)
                .wrapping_add(*wi);
            e = d;
            d = c;
            c = b.rotate_left(30);
            b = a;
            a = tmp;
        }

        h[0] = h[0].wrapping_add(a);
        h[1] = h[1].wrapping_add(b);
        h[2] = h[2].wrapping_add(c);
        h[3] = h[3].wrapping_add(d);
        h[4] = h[4].wrapping_add(e);
    }

    let mut out = [0u8; 20];
    for (i, v) in h.iter().enumerate() {
        out[i * 4..i * 4 + 4].copy_from_slice(&v.to_be_bytes());
    }
    out
}

/// 算 WebSocket 握手应答值：`base64(sha1(key + GUID))`。
pub fn websocket_accept(key: &str) -> String {
    let mut joined = Vec::with_capacity(key.len() + WS_GUID.len());
    joined.extend_from_slice(key.as_bytes());
    joined.extend_from_slice(WS_GUID.as_bytes());
    base64_encode(&sha1(&joined))
}

// ===========================================================================
// Base64
// ===========================================================================

const B64_ALPHABET: &[u8; 64] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

/// 标准 Base64 编码（带 `=` 填充）。
pub fn base64_encode(input: &[u8]) -> String {
    let mut out = String::with_capacity(input.len().div_ceil(3) * 4);
    for chunk in input.chunks(3) {
        let b0 = chunk[0] as u32;
        let b1 = *chunk.get(1).unwrap_or(&0) as u32;
        let b2 = *chunk.get(2).unwrap_or(&0) as u32;
        let n = (b0 << 16) | (b1 << 8) | b2;
        out.push(B64_ALPHABET[(n >> 18) as usize & 0x3f] as char);
        out.push(B64_ALPHABET[(n >> 12) as usize & 0x3f] as char);
        if chunk.len() > 1 {
            out.push(B64_ALPHABET[(n >> 6) as usize & 0x3f] as char);
        } else {
            out.push('=');
        }
        if chunk.len() > 2 {
            out.push(B64_ALPHABET[n as usize & 0x3f] as char);
        } else {
            out.push('=');
        }
    }
    out
}

/// 标准 Base64 解码。严格：非法字符、错误的填充位置都报错。
pub fn base64_decode(input: &str) -> Result<Vec<u8>, Base64Error> {
    let bytes = input.as_bytes();
    let mut out = Vec::with_capacity(bytes.len() / 4 * 3);
    let mut acc: u32 = 0;
    let mut nbits = 0u32;
    let mut padding = 0usize;

    for (i, &b) in bytes.iter().enumerate() {
        let val = match b {
            b'A'..=b'Z' => b - b'A',
            b'a'..=b'z' => b - b'a' + 26,
            b'0'..=b'9' => b - b'0' + 52,
            b'+' => 62,
            b'/' => 63,
            b'=' => {
                padding += 1;
                continue;
            }
            other => {
                return Err(Base64Error::InvalidChar {
                    byte: other,
                    offset: i,
                })
            }
        };
        if padding > 0 {
            return Err(Base64Error::DataAfterPadding { offset: i });
        }
        acc = (acc << 6) | val as u32;
        nbits += 6;
        if nbits >= 8 {
            nbits -= 8;
            out.push((acc >> nbits) as u8);
        }
    }

    // 剩余位必须为零且不足一个字节；填充总数只能是 0/1/2。
    if nbits >= 6 {
        return Err(Base64Error::InvalidLength);
    }
    if nbits > 0 && (acc & ((1 << nbits) - 1)) != 0 {
        return Err(Base64Error::NonZeroTrailingBits);
    }
    // 长度必须是 4 的倍数（`bytes` 已含 `=`），且填充数必须与实际剩余位匹配：
    // 剩 0 位无需填充、剩 2 位填 1 个、剩 4 位填 2 个。
    if bytes.len() % 4 != 0 {
        return Err(Base64Error::InvalidLength);
    }
    let expected_padding = match nbits {
        0 => 0,
        2 => 1,
        4 => 2,
        _ => return Err(Base64Error::InvalidLength),
    };
    if padding != expected_padding {
        return Err(Base64Error::InvalidLength);
    }
    Ok(out)
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Base64Error {
    InvalidChar { byte: u8, offset: usize },
    DataAfterPadding { offset: usize },
    NonZeroTrailingBits,
    InvalidLength,
}

impl fmt::Display for Base64Error {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Base64Error::InvalidChar { byte, offset } => {
                write!(f, "偏移 {} 处非法 Base64 字节 0x{:02x}", offset, byte)
            }
            Base64Error::DataAfterPadding { offset } => {
                write!(f, "偏移 {} 处填充符后面还有数据", offset)
            }
            Base64Error::NonZeroTrailingBits => write!(f, "尾部多余位不为零"),
            Base64Error::InvalidLength => write!(f, "Base64 长度不是 4 的倍数"),
        }
    }
}

impl std::error::Error for Base64Error {}

// ===========================================================================
// 测试
// ===========================================================================

#[cfg(test)]
mod tests {
    use super::*;

    fn hex(bytes: &[u8]) -> String {
        bytes.iter().map(|b| format!("{:02x}", b)).collect()
    }

    #[test]
    fn sha1_rfc3174_vectors() {
        // RFC 3174 §7.3 附录里的标准测试向量。
        assert_eq!(hex(&sha1(b"")), "da39a3ee5e6b4b0d3255bfef95601890afd80709");
        assert_eq!(
            hex(&sha1(b"abc")),
            "a9993e364706816aba3e25717850c26c9cd0d89d"
        );
        assert_eq!(
            hex(&sha1(
                b"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"
            )),
            "84983e441c3bd26ebaae4aa1f95129e5e54670f1"
        );
        // 一百万个 'a'：跨多块 + 边界填充。
        let million = vec![b'a'; 1_000_000];
        assert_eq!(
            hex(&sha1(&million)),
            "34aa973cd4c4daa4f61eeb2bdbad27316534016f"
        );
    }

    #[test]
    fn base64_rfc4648_vectors() {
        assert_eq!(base64_encode(b""), "");
        assert_eq!(base64_encode(b"f"), "Zg==");
        assert_eq!(base64_encode(b"fo"), "Zm8=");
        assert_eq!(base64_encode(b"foo"), "Zm9v");
        assert_eq!(base64_encode(b"foob"), "Zm9vYg==");
        assert_eq!(base64_encode(b"fooba"), "Zm9vYmE=");
        assert_eq!(base64_encode(b"foobar"), "Zm9vYmFy");

        for v in [&b""[..], b"f", b"fo", b"foo", b"foob", b"fooba", b"foobar"] {
            let enc = base64_encode(v);
            assert_eq!(base64_decode(&enc).unwrap(), v, "往返失败: {:?}", v);
        }
    }

    #[test]
    fn base64_rejects_garbage() {
        assert!(matches!(
            base64_decode("Zm9v!"),
            Err(Base64Error::InvalidChar { .. })
        ));
        assert_eq!(
            base64_decode("Zg==Zg=="),
            Err(Base64Error::DataAfterPadding { offset: 4 })
        );
        assert_eq!(base64_decode("Zg="), Err(Base64Error::InvalidLength));
        assert_eq!(base64_decode("Z"), Err(Base64Error::InvalidLength));
    }

    #[test]
    fn websocket_accept_rfc6455_example() {
        // RFC 6455 §1.3 的原例：key 与 accept 都是协议原文。
        assert_eq!(
            websocket_accept("dGhlIHNhbXBsZSBub25jZQ=="),
            "s3pPLMBiTxaQ9kYGzzhZRbK+xOo="
        );
    }

    #[test]
    fn websocket_accept_matches_independent_formula() {
        // 换一个 key，用 sha1+base64 分两步算，确认组合没错。
        let key = "AQIDBAUGBwgJCgsMDQ4PEC==";
        let manual = base64_encode(&sha1(format!("{}{}", key, WS_GUID).as_bytes()));
        assert_eq!(websocket_accept(key), manual);
        assert_eq!(base64_decode(&manual).unwrap().len(), 20);
    }
}
