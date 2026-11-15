//! 最小 JSON 实现：解析、序列化、取值。
//!
//! 为什么自己写而不用 serde：本 crate 的依赖表只有 `agenthost-protocol` 一项
//! （见同目录 Cargo.toml，理由是控制面要能单二进制分发、不引 crates.io 的树）。
//! 协议用到的 JSON 形状很窄——请求/响应信封、params 对象、数组、整数、字符串、
//! null——手写解析器够用，而且能精确控制两件 serde 默认不管的事：
//!
//!   1. **数字不被悄悄改型**。`id`、`bytes`、`done/total` 必须是整数，
//!      序列化回来还得是 `7` 而不是 `7.0`，否则服务端按 id 配对会失配。
//!   2. **错误可定位**。解析失败带字节偏移，回 `-32700` 时能写进日志。
//!
//! 刻意不做：`&str` 零拷贝（协议单帧 ≤ 8 MiB，拷一次无所谓）、流式解析。
//!
//! 取舍说明：`Json` 不实现 `Eq`，因为 `Float(f64)` 含 NaN——但序列化时 NaN/Inf
//! 一律写成 `null`（JSON 没有这两个值），所以从线上读回来的值永远是合法的。

use std::fmt;

/// JSON 值。
#[derive(Debug, Clone, PartialEq)]
pub enum Json {
    Null,
    Bool(bool),
    /// 整数。`id`、`bytes`、`done`/`total` 这类字段必须落在这里。
    Int(i64),
    /// 浮点数。保持原样，不参与 id 比较。
    Float(f64),
    Str(String),
    Arr(Vec<Json>),
    /// 对象。**保持插入顺序**：参数按构造顺序输出，日志与 diff 才稳定。
    Obj(Vec<(String, Json)>),
}

impl Json {
    // ---- 构造 ----------------------------------------------------------

    pub fn object() -> Json {
        Json::Obj(Vec::new())
    }

    pub fn string<S: Into<String>>(s: S) -> Json {
        Json::Str(s.into())
    }

    pub fn int(v: i64) -> Json {
        Json::Int(v)
    }

    pub fn float(v: f64) -> Json {
        Json::Float(v)
    }

    pub fn bool(v: bool) -> Json {
        Json::Bool(v)
    }

    /// 从键值对构造对象。`Json::obj([("id", Json::int(7))])`
    pub fn obj<I, S>(pairs: I) -> Json
    where
        I: IntoIterator<Item = (S, Json)>,
        S: Into<String>,
    {
        Json::Obj(pairs.into_iter().map(|(k, v)| (k.into(), v)).collect())
    }

    /// 追加一个键（用于边构造边加字段）。
    pub fn set<S: Into<String>>(&mut self, key: S, value: Json) {
        if let Json::Obj(pairs) = self {
            pairs.push((key.into(), value));
        }
    }

    // ---- 取值 ----------------------------------------------------------

    pub fn get(&self, key: &str) -> Option<&Json> {
        match self {
            Json::Obj(pairs) => pairs.iter().find(|(k, _)| k == key).map(|(_, v)| v),
            _ => None,
        }
    }

    /// 便捷：取字符串字段。缺失或类型不对都返回 `None`（协议里两者同罪）。
    pub fn get_str(&self, key: &str) -> Option<&str> {
        self.get(key).and_then(Json::as_str)
    }

    pub fn get_i64(&self, key: &str) -> Option<i64> {
        self.get(key).and_then(Json::as_i64)
    }

    pub fn get_bool(&self, key: &str) -> Option<bool> {
        self.get(key).and_then(Json::as_bool)
    }

    pub fn get_array(&self, key: &str) -> Option<&[Json]> {
        self.get(key).and_then(Json::as_array)
    }

    pub fn as_str(&self) -> Option<&str> {
        match self {
            Json::Str(s) => Some(s),
            _ => None,
        }
    }

    /// 取整数。整型直接给；浮点只在"数学上是整数"时给（`1.0` → `1`），
    /// 其余返回 `None`——宁可判失败，也不要悄悄截断后配错 id。
    pub fn as_i64(&self) -> Option<i64> {
        match self {
            Json::Int(v) => Some(*v),
            Json::Float(f) => {
                if f.fract() == 0.0 && *f >= -(2f64.powi(63)) && *f < 2f64.powi(63) {
                    Some(*f as i64)
                } else {
                    None
                }
            }
            _ => None,
        }
    }

    pub fn as_f64(&self) -> Option<f64> {
        match self {
            Json::Int(v) => Some(*v as f64),
            Json::Float(f) => Some(*f),
            _ => None,
        }
    }

    pub fn as_bool(&self) -> Option<bool> {
        match self {
            Json::Bool(b) => Some(*b),
            _ => None,
        }
    }

    pub fn as_array(&self) -> Option<&[Json]> {
        match self {
            Json::Arr(v) => Some(v),
            _ => None,
        }
    }

    pub fn as_object(&self) -> Option<&[(String, Json)]> {
        match self {
            Json::Obj(pairs) => Some(pairs),
            _ => None,
        }
    }

    pub fn is_null(&self) -> bool {
        matches!(self, Json::Null)
    }

    pub fn is_object(&self) -> bool {
        matches!(self, Json::Obj(_))
    }

    pub fn is_array(&self) -> bool {
        matches!(self, Json::Arr(_))
    }

    // ---- 序列化 --------------------------------------------------------

    /// 紧凑序列化（协议线上格式）。
    pub fn stringify(&self) -> String {
        let mut out = String::with_capacity(64);
        self.write_to(&mut out);
        out
    }

    fn write_to(&self, out: &mut String) {
        match self {
            Json::Null => out.push_str("null"),
            Json::Bool(true) => out.push_str("true"),
            Json::Bool(false) => out.push_str("false"),
            Json::Int(v) => out.push_str(&v.to_string()),
            Json::Float(f) => {
                if f.is_finite() {
                    // `{:?}` 是 Rust 的最短往返表示：1.0 → "1.0"，0.1 → "0.1"，
                    // 1e300 → "1e300"。都合法 JSON。
                    out.push_str(&format!("{:?}", f));
                } else {
                    // JSON 没有 NaN / Infinity。
                    out.push_str("null");
                }
            }
            Json::Str(s) => write_escaped(out, s),
            Json::Arr(items) => {
                out.push('[');
                for (i, item) in items.iter().enumerate() {
                    if i > 0 {
                        out.push(',');
                    }
                    item.write_to(out);
                }
                out.push(']');
            }
            Json::Obj(pairs) => {
                out.push('{');
                for (i, (k, v)) in pairs.iter().enumerate() {
                    if i > 0 {
                        out.push(',');
                    }
                    write_escaped(out, k);
                    out.push(':');
                    v.write_to(out);
                }
                out.push('}');
            }
        }
    }

    // ---- 解析 ----------------------------------------------------------

    /// 解析一个完整 JSON 文档。尾部有多余内容算错（不能让半个文档混过去）。
    pub fn parse(text: &str) -> Result<Json, JsonError> {
        // 容忍 UTF-8 BOM：某些编辑器会加，删掉比让用户猜更省事。
        let body = text.strip_prefix('\u{feff}').unwrap_or(text);
        let mut p = Parser::new(body.as_bytes());
        let value = p.parse_value(0)?;
        p.skip_ws();
        if p.pos != p.bytes.len() {
            return Err(JsonError::TrailingData { offset: p.pos });
        }
        Ok(value)
    }

    /// 从字节解析（帧载荷是 `Vec<u8>`，先校验 UTF-8 再走 `parse`）。
    pub fn parse_bytes(bytes: &[u8]) -> Result<Json, JsonError> {
        let text = std::str::from_utf8(bytes).map_err(|_| JsonError::InvalidUtf8)?;
        Json::parse(text)
    }
}

impl fmt::Display for Json {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(&self.stringify())
    }
}

/// 写一个 JSON 字符串字面量（含两侧引号）。
fn write_escaped(out: &mut String, s: &str) {
    out.push('"');
    for ch in s.chars() {
        match ch {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            '\u{8}' => out.push_str("\\b"),
            '\u{c}' => out.push_str("\\f"),
            c if (c as u32) < 0x20 => {
                out.push_str(&format!("\\u{:04x}", c as u32));
            }
            c => out.push(c),
        }
    }
    out.push('"');
}

// ===========================================================================
// 解析器
// ===========================================================================

/// 嵌套深度上限。防止恶意输入把栈打爆（协议最深的参数也就 3 层）。
const MAX_DEPTH: usize = 128;

struct Parser<'a> {
    bytes: &'a [u8],
    pos: usize,
}

impl<'a> Parser<'a> {
    fn new(bytes: &'a [u8]) -> Self {
        Self { bytes, pos: 0 }
    }

    fn peek(&self) -> Option<u8> {
        self.bytes.get(self.pos).copied()
    }

    fn bump(&mut self) -> Option<u8> {
        let b = self.peek()?;
        self.pos += 1;
        Some(b)
    }

    fn skip_ws(&mut self) {
        while let Some(b) = self.peek() {
            match b {
                b' ' | b'\t' | b'\n' | b'\r' => self.pos += 1,
                _ => break,
            }
        }
    }

    fn expect(&mut self, want: u8) -> Result<(), JsonError> {
        match self.bump() {
            Some(b) if b == want => Ok(()),
            Some(b) => Err(JsonError::UnexpectedByte {
                byte: b,
                offset: self.pos - 1,
            }),
            None => Err(JsonError::UnexpectedEnd),
        }
    }

    fn parse_value(&mut self, depth: usize) -> Result<Json, JsonError> {
        if depth > MAX_DEPTH {
            return Err(JsonError::DepthExceeded { limit: MAX_DEPTH });
        }
        self.skip_ws();
        let b = self.peek().ok_or(JsonError::UnexpectedEnd)?;
        match b {
            b'{' => self.parse_object(depth),
            b'[' => self.parse_array(depth),
            b'"' => {
                self.pos += 1;
                Ok(Json::Str(self.parse_string_body()?))
            }
            b't' => {
                self.expect_literal("true")?;
                Ok(Json::Bool(true))
            }
            b'f' => {
                self.expect_literal("false")?;
                Ok(Json::Bool(false))
            }
            b'n' => {
                self.expect_literal("null")?;
                Ok(Json::Null)
            }
            b'-' | b'0'..=b'9' => self.parse_number(),
            other => Err(JsonError::UnexpectedByte {
                byte: other,
                offset: self.pos,
            }),
        }
    }

    fn expect_literal(&mut self, lit: &str) -> Result<(), JsonError> {
        let want = lit.as_bytes();
        if self.pos + want.len() > self.bytes.len() {
            return Err(JsonError::UnexpectedEnd);
        }
        if &self.bytes[self.pos..self.pos + want.len()] != want {
            return Err(JsonError::UnexpectedByte {
                byte: self.bytes[self.pos],
                offset: self.pos,
            });
        }
        self.pos += want.len();
        Ok(())
    }

    fn parse_object(&mut self, depth: usize) -> Result<Json, JsonError> {
        self.expect(b'{')?;
        let mut pairs: Vec<(String, Json)> = Vec::new();
        self.skip_ws();
        if self.peek() == Some(b'}') {
            self.pos += 1;
            return Ok(Json::Obj(pairs));
        }
        loop {
            self.skip_ws();
            self.expect(b'"')?;
            let key = self.parse_string_body()?;
            self.skip_ws();
            self.expect(b':')?;
            let value = self.parse_value(depth + 1)?;
            pairs.push((key, value));
            self.skip_ws();
            match self.bump() {
                Some(b',') => continue,
                Some(b'}') => return Ok(Json::Obj(pairs)),
                Some(b) => {
                    return Err(JsonError::UnexpectedByte {
                        byte: b,
                        offset: self.pos - 1,
                    })
                }
                None => return Err(JsonError::UnexpectedEnd),
            }
        }
    }

    fn parse_array(&mut self, depth: usize) -> Result<Json, JsonError> {
        self.expect(b'[')?;
        let mut items: Vec<Json> = Vec::new();
        self.skip_ws();
        if self.peek() == Some(b']') {
            self.pos += 1;
            return Ok(Json::Arr(items));
        }
        loop {
            let value = self.parse_value(depth + 1)?;
            items.push(value);
            self.skip_ws();
            match self.bump() {
                Some(b',') => continue,
                Some(b']') => return Ok(Json::Arr(items)),
                Some(b) => {
                    return Err(JsonError::UnexpectedByte {
                        byte: b,
                        offset: self.pos - 1,
                    })
                }
                None => return Err(JsonError::UnexpectedEnd),
            }
        }
    }

    /// 调用前必须已吃掉开引号。返回解码后的字符串（转义已处理）。
    fn parse_string_body(&mut self) -> Result<String, JsonError> {
        // 按字节累积，最后统一 from_utf8：输入本身是 &str，多字节字符逐字节拷入仍然合法。
        let mut buf: Vec<u8> = Vec::new();
        loop {
            let b = self.bump().ok_or(JsonError::UnexpectedEnd)?;
            match b {
                b'"' => break,
                b'\\' => {
                    let esc = self.bump().ok_or(JsonError::UnexpectedEnd)?;
                    match esc {
                        b'"' => buf.push(b'"'),
                        b'\\' => buf.push(b'\\'),
                        b'/' => buf.push(b'/'),
                        b'b' => buf.push(0x08),
                        b'f' => buf.push(0x0c),
                        b'n' => buf.push(b'\n'),
                        b'r' => buf.push(b'\r'),
                        b't' => buf.push(b'\t'),
                        b'u' => {
                            let cp = self.parse_unicode_escape()?;
                            let mut tmp = [0u8; 4];
                            buf.extend_from_slice(cp.encode_utf8(&mut tmp).as_bytes());
                        }
                        other => {
                            return Err(JsonError::InvalidEscape {
                                byte: other,
                                offset: self.pos - 1,
                            })
                        }
                    }
                }
                b if b < 0x20 => {
                    // 裸控制字符在 JSON 字符串里非法。
                    return Err(JsonError::InvalidEscape {
                        byte: b,
                        offset: self.pos - 1,
                    });
                }
                other => buf.push(other),
            }
        }
        String::from_utf8(buf).map_err(|_| JsonError::InvalidUtf8)
    }

    /// `\uXXXX`，含 UTF-16 代理对（`\ud83d\ude00` → 😀）。
    fn parse_unicode_escape(&mut self) -> Result<char, JsonError> {
        let hi = self.read_hex4()?;
        let code = if (0xD800..=0xDBFF).contains(&hi) {
            // 高代理：必须紧跟 `\u` 低代理。
            if self.bump() != Some(b'\\') {
                return Err(JsonError::InvalidUnicodeEscape {
                    offset: self.pos.saturating_sub(1),
                });
            }
            if self.bump() != Some(b'u') {
                return Err(JsonError::InvalidUnicodeEscape {
                    offset: self.pos.saturating_sub(1),
                });
            }
            let lo = self.read_hex4()?;
            if !(0xDC00..=0xDFFF).contains(&lo) {
                return Err(JsonError::InvalidUnicodeEscape {
                    offset: self.pos.saturating_sub(4),
                });
            }
            0x10000 + ((hi - 0xD800) << 10) + (lo - 0xDC00)
        } else if (0xDC00..=0xDFFF).contains(&hi) {
            // 孤立低代理：不是合法 UTF-8 字符。
            return Err(JsonError::InvalidUnicodeEscape {
                offset: self.pos.saturating_sub(4),
            });
        } else {
            hi
        };
        char::from_u32(code).ok_or(JsonError::InvalidUnicodeEscape { offset: self.pos })
    }

    fn read_hex4(&mut self) -> Result<u32, JsonError> {
        let mut v: u32 = 0;
        for _ in 0..4 {
            let b = self.bump().ok_or(JsonError::UnexpectedEnd)?;
            let d = match b {
                b'0'..=b'9' => b - b'0',
                b'a'..=b'f' => b - b'a' + 10,
                b'A'..=b'F' => b - b'A' + 10,
                _ => {
                    return Err(JsonError::InvalidUnicodeEscape {
                        offset: self.pos - 1,
                    })
                }
            };
            v = v * 16 + d as u32;
        }
        Ok(v)
    }

    fn parse_number(&mut self) -> Result<Json, JsonError> {
        let start = self.pos;
        let mut is_float = false;

        if self.peek() == Some(b'-') {
            self.pos += 1;
        }
        // 整数部分：`0` 或 [1-9][0-9]*
        match self.peek() {
            Some(b'0') => self.pos += 1,
            Some(b'1'..=b'9') => {
                while matches!(self.peek(), Some(b'0'..=b'9')) {
                    self.pos += 1;
                }
            }
            _ => {
                return Err(JsonError::InvalidNumber {
                    offset: self.pos.saturating_sub(1),
                })
            }
        }
        if self.peek() == Some(b'.') {
            is_float = true;
            self.pos += 1;
            if !matches!(self.peek(), Some(b'0'..=b'9')) {
                return Err(JsonError::InvalidNumber {
                    offset: self.pos.saturating_sub(1),
                });
            }
            while matches!(self.peek(), Some(b'0'..=b'9')) {
                self.pos += 1;
            }
        }
        if matches!(self.peek(), Some(b'e') | Some(b'E')) {
            is_float = true;
            self.pos += 1;
            if matches!(self.peek(), Some(b'+') | Some(b'-')) {
                self.pos += 1;
            }
            if !matches!(self.peek(), Some(b'0'..=b'9')) {
                return Err(JsonError::InvalidNumber {
                    offset: self.pos.saturating_sub(1),
                });
            }
            while matches!(self.peek(), Some(b'0'..=b'9')) {
                self.pos += 1;
            }
        }

        // 到这里 start..pos 一定是合法 JSON 数字字面量。
        let text = std::str::from_utf8(&self.bytes[start..self.pos])
            .map_err(|_| JsonError::InvalidNumber { offset: start })?;
        if !is_float {
            if let Ok(v) = text.parse::<i64>() {
                return Ok(Json::Int(v));
            }
            // 超出 i64 的整数退化为浮点（不致命的精度损失，好过解析失败）。
        }
        text.parse::<f64>()
            .map(Json::Float)
            .map_err(|_| JsonError::InvalidNumber { offset: start })
    }
}

// ===========================================================================
// 错误
// ===========================================================================

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum JsonError {
    UnexpectedEnd,
    UnexpectedByte { byte: u8, offset: usize },
    InvalidEscape { byte: u8, offset: usize },
    InvalidUnicodeEscape { offset: usize },
    InvalidNumber { offset: usize },
    InvalidUtf8,
    DepthExceeded { limit: usize },
    TrailingData { offset: usize },
}

impl fmt::Display for JsonError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            JsonError::UnexpectedEnd => write!(f, "JSON 提前结束"),
            JsonError::UnexpectedByte { byte, offset } => write!(
                f,
                "偏移 {} 处出现意外字节 0x{:02x}（{}）",
                offset,
                byte,
                byte.escape_ascii()
            ),
            JsonError::InvalidEscape { byte, offset } => {
                write!(f, "偏移 {} 处非法转义 \\{}", offset, *byte as char)
            }
            JsonError::InvalidUnicodeEscape { offset } => {
                write!(f, "偏移 {} 处非法 \\u 转义", offset)
            }
            JsonError::InvalidNumber { offset } => write!(f, "偏移 {} 处数字格式非法", offset),
            JsonError::InvalidUtf8 => write!(f, "载荷不是合法 UTF-8"),
            JsonError::DepthExceeded { limit } => {
                write!(f, "嵌套超过 {} 层（疑似恶意输入）", limit)
            }
            JsonError::TrailingData { offset } => {
                write!(f, "偏移 {} 之后还有多余内容", offset)
            }
        }
    }
}

impl std::error::Error for JsonError {}

// ===========================================================================
// 测试
// ===========================================================================

#[cfg(test)]
mod tests {
    use super::*;

    fn int(v: i64) -> Json {
        Json::Int(v)
    }

    #[test]
    fn parses_nested_document() {
        let text = r#"{"jsonrpc":"2.0","id":7,"result":{"node":{"path":"/root/A","children":[]},"n":null}}"#;
        let v = Json::parse(text).expect("应当解析成功");
        assert_eq!(v.get_str("jsonrpc"), Some("2.0"));
        assert_eq!(v.get_i64("id"), Some(7));
        let node = v.get("result").unwrap().get("node").unwrap();
        assert_eq!(node.get_str("path"), Some("/root/A"));
        assert_eq!(node.get_array("children").unwrap().len(), 0);
        assert!(v.get("result").unwrap().get("n").unwrap().is_null());
    }

    #[test]
    fn escapes_and_unicode_round_trip() {
        // \u4e2d = 中；\ud83d\ude00 = 😀（UTF-16 代理对）
        let text = r#"{"a":"中\u4e2d","b":"\ud83d\ude00","c":"tab\there\nnewline","d":"quote\"back\\slash"}"#;
        let v = Json::parse(text).expect("应当解析成功");
        assert_eq!(v.get_str("a"), Some("中中"));
        assert_eq!(v.get_str("b"), Some("😀"));
        assert_eq!(v.get_str("c"), Some("tab\there\nnewline"));
        assert_eq!(v.get_str("d"), Some("quote\"back\\slash"));

        // 序列化后必须还能解析回来，且值不变。
        let back = Json::parse(&v.stringify()).expect("序列化结果应当可解析");
        assert_eq!(back, v);
    }

    #[test]
    fn serializes_control_chars_escaped() {
        let v = Json::string("a\u{1}b\u{1f}c");
        let s = v.stringify();
        assert_eq!(s, "\"a\\u0001b\\u001fc\"");
        assert_eq!(Json::parse(&s).unwrap(), v);
    }

    #[test]
    fn integers_stay_integers() {
        // 这是本模块存在的头号理由：id 不能变成 1.0。
        assert_eq!(Json::int(7).stringify(), "7");
        assert_eq!(Json::Int(-3).stringify(), "-3");
        assert_eq!(Json::Float(1.0).stringify(), "1.0");
        // 浮点解析回来仍是浮点，但 as_i64 能做数学判断。
        let v = Json::parse("1.0").unwrap();
        assert_eq!(v.as_i64(), Some(1));
        assert_eq!(Json::parse("1.5").unwrap().as_i64(), None);
    }

    #[test]
    fn parses_numbers() {
        assert_eq!(Json::parse("0").unwrap(), int(0));
        assert_eq!(Json::parse("-0").unwrap(), int(0));
        assert_eq!(Json::parse("1e3").unwrap(), Json::Float(1000.0));
        assert_eq!(Json::parse("-1.25e-2").unwrap(), Json::Float(-0.0125));
        // 超 i64 的大整数退化为浮点，不报错。
        assert!(matches!(
            Json::parse("9223372036854775808").unwrap(),
            Json::Float(_)
        ));
    }

    #[test]
    fn rejects_malformed_input() {
        assert!(Json::parse("{").is_err());
        assert!(Json::parse("[1,]").is_err());
        assert!(Json::parse(r#"{"a":}"#).is_err());
        assert!(Json::parse(r#""unterminated"#).is_err());
        assert!(Json::parse("tru").is_err());
        assert!(Json::parse("").is_err());
        // 尾部多余内容
        assert_eq!(
            Json::parse("{} {}").unwrap_err(),
            JsonError::TrailingData { offset: 3 }
        );
    }

    #[test]
    fn rejects_control_char_in_string() {
        // 裸换行在 JSON 字符串里非法（必须写成 \n）
        let err = Json::parse("\"a\nb\"").unwrap_err();
        assert!(matches!(err, JsonError::InvalidEscape { .. }));
    }

    #[test]
    fn rejects_deep_nesting() {
        let deep = "[".repeat(MAX_DEPTH + 5);
        let err = Json::parse(&deep).unwrap_err();
        assert_eq!(err, JsonError::DepthExceeded { limit: MAX_DEPTH });
    }

    #[test]
    fn accepts_bom_and_tolerates_object_order() {
        let v = Json::parse("\u{feff}{\"b\":1,\"a\":2}").unwrap();
        let pairs = v.as_object().unwrap();
        assert_eq!(pairs[0].0, "b", "必须保持插入顺序");
        assert_eq!(pairs[1].0, "a");
    }

    #[test]
    fn parse_bytes_checks_utf8() {
        assert_eq!(
            Json::parse_bytes(b"{\"a\":1}").unwrap().get_i64("a"),
            Some(1)
        );
        assert_eq!(
            Json::parse_bytes(&[0xff, 0xfe]).unwrap_err(),
            JsonError::InvalidUtf8
        );
    }
}
