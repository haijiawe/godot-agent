//! stdio 传输：MCP 的标准传输，一行一条 JSON。
//!
//! # 铁律：stdout 只能有协议帧
//!
//! 任何一行非 JSON 的东西写到 stdout，客户端就会把它当协议解析并失败。
//! 所以本 crate 所有日志都走 `eprintln!`（stderr），没有例外。
//! 这一条比它看起来重要：调试时最容易顺手 `println!`，然后客户端就开始报
//! "Unexpected token"——而真正的原因在两小时前的某次调试输出里。
//!
//! # 为什么错误也要回一条 JSON
//!
//! 语法错误的帧没法拿到 `id`，JSON-RPC 规定回 `id: null` + `-32700 parse error`。
//! 不回的话客户端会一直等（它不知道自己是问错了还是服务器死了），
//! 这里主动回一条，让客户端立刻知道"我发的不是合法 JSON"。

use std::io::{BufRead, Write};

use agenthost_client::json::Json;
use agenthost_protocol::ErrorCode;

use crate::server::McpServer;

/// 从 stdin 读、往 stdout 写，直到 EOF。
///
/// 返回 `Ok(())` 是正常退出（客户端关了管道）。
pub fn serve_stdio(server: &mut McpServer) -> std::io::Result<()> {
    let stdin = std::io::stdin();
    let stdout = std::io::stdout();
    let mut out = stdout.lock();
    let mut line_no: u64 = 0;

    for line in stdin.lock().lines() {
        line_no += 1;
        let line = match line {
            Ok(l) => l,
            Err(e) => {
                eprintln!("[agenthost-mcp] 读 stdin 失败（第 {line_no} 行）：{e}");
                return Err(e);
            }
        };
        let trimmed = line.trim();
        if trimmed.is_empty() {
            // 空行是合法的填充（有些客户端会在消息之间加换行），直接跳过。
            continue;
        }

        let msg = match Json::parse(trimmed) {
            Ok(v) => v,
            Err(e) => {
                eprintln!("[agenthost-mcp] 第 {line_no} 行不是合法 JSON：{e}");
                let resp = parse_error(format!("JSON 解析失败：{e}"));
                write_line(&mut out, &resp)?;
                continue;
            }
        };

        // 单条消息进来、一条（或零条）出去。批量在 server 内部处理。
        match server.handle(&msg) {
            Some(resp) => write_line(&mut out, &resp)?,
            // 通知：不回包。这是 JSON-RPC 的硬规定，回了会让客户端错位。
            None => {}
        }
    }

    eprintln!(
        "[agenthost-mcp] stdin 关闭，退出（处理 {} 行，调用 {} 次，错误 {} 次）",
        line_no, server.calls_total, server.errors_total
    );
    Ok(())
}

fn write_line(out: &mut impl Write, value: &Json) -> std::io::Result<()> {
    let text = value.stringify();
    // 一行一条：json 内部不能有裸换行（我们的序列化会转义），所以直接写 + \n。
    out.write_all(text.as_bytes())?;
    out.write_all(b"\n")?;
    // 必须 flush：不 flush 客户端会卡在等响应上，而 stdout 是全缓冲的。
    out.flush()
}

fn parse_error(message: String) -> Json {
    let mut err = Json::object();
    err.set("code", Json::int(ErrorCode::ParseError.wire_code() as i64));
    err.set("message", Json::string(message));
    let mut out = Json::object();
    out.set("jsonrpc", Json::string("2.0"));
    // 解析失败时拿不到 id，按 JSON-RPC 规定填 null。
    out.set("id", Json::Null);
    out.set("error", err);
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parse_error_shape() {
        let v = parse_error("坏了".into());
        assert_eq!(v.get_str("jsonrpc"), Some("2.0"));
        assert!(v.get("id").unwrap().is_null());
        assert_eq!(
            v.get("error").unwrap().get_i64("code"),
            Some(ErrorCode::ParseError.wire_code() as i64)
        );
    }

    #[test]
    fn write_line_appends_newline_and_flushes() {
        let mut buf: Vec<u8> = Vec::new();
        let v = Json::parse(r#"{"a":1}"#).unwrap();
        write_line(&mut buf, &v).unwrap();
        assert_eq!(String::from_utf8(buf).unwrap(), "{\"a\":1}\n");
    }

    #[test]
    fn serialized_line_never_contains_raw_newline() {
        // 值里有换行也不能破坏"一行一条"的前提。
        let mut o = Json::object();
        o.set("text", Json::string("第一行\n第二行"));
        let mut buf: Vec<u8> = Vec::new();
        write_line(&mut buf, &o).unwrap();
        let s = String::from_utf8(buf).unwrap();
        assert_eq!(s.matches('\n').count(), 1, "只允许结尾那个换行：{s:?}");
        assert!(Json::parse(s.trim()).is_ok());
    }
}