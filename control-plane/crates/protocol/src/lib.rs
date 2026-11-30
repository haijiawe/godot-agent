//! agenthost 线协议的 Rust 侧镜像。
//!
//! 分工写在最前面，因为这是本 crate 唯一的纪律：
//!
//! | 文件 | 谁写 | 能不能手改 |
//! |---|---|---|
//! | `src/generated.rs` | `tools/gen-protocol.py --rust`，源是 `specs/protocol.toml` | **不能**，改完下次生成就被覆盖 |
//! | `src/lib.rs`（本文件） | 人 | 能，但只放"生成器不该管"的最小逻辑 |
//!
//! 为什么这里没有 serde：控制面必须能在一台**没有网络**的机器上 `cargo build` 成功。
//! 错误响应只有固定几个字段，手写转义比拉一棵依赖树便宜；等真需要解析任意 JSON
//! 响应时再引 `serde_json`，届时把 [`escape_json`] 换掉即可，调用点不用动。
//!
//! 与引擎侧的关系：`engine/modules/agenthost/protocol/errors.gen.h` 是同一份
//! `specs/protocol.toml` 的 C++ 投影。**两份都错不算错，只有一份对才是错**——
//! 所以 `tools/gen-protocol.py --check` 要同时校验两边。
//!
//! allow-error-literal：本文件的测试必须写出裸数值才能验证"码 → 名称/提示/重试"的映射，
//! 它属于**校验协议**的地方，不是**使用协议**的地方。`tools/check-layout.py` 的
//! "错误码只能出现在生成物里"这条检查因此对本文件整体豁免；生产代码里没有这个豁免。

mod generated;

pub use generated::*;

/// 标准 JSON-RPC 2.0 版本串。放在这里而不是生成物里，因为它是标准的一部分，不是我们的协议的一部分。
pub const JSONRPC_VERSION: &str = "2.0";

/// 全部错误码，顺序与 `specs/protocol.toml` 一致。
///
/// 手写而不是生成，因为生成器只输出"常量"，不输出"数组"；而这个数组是
/// 单元测试与 `agentctl` 的帮助文本都要用的。**新增错误码时这里必须同步**，
/// 漏了会被 `all_codes_are_listed` 测试抓住。
pub const ALL_ERRORS: [ErrorCode; 19] = [
    ErrorCode::ParseError,
    ErrorCode::InvalidRequest,
    ErrorCode::MethodNotFound,
    ErrorCode::InvalidParams,
    ErrorCode::InternalError,
    ErrorCode::Timeout,
    ErrorCode::Busy,
    ErrorCode::CapabilityDenied,
    ErrorCode::Cancelled,
    ErrorCode::ToolNotVisible,
    ErrorCode::StaleHandle,
    ErrorCode::NotFound,
    ErrorCode::PathDenied,
    ErrorCode::Unsupported,
    ErrorCode::VersionMismatch,
    ErrorCode::PreconditionFailed,
    ErrorCode::ConfirmationRequired,
    ErrorCode::QuotaExceeded,
    ErrorCode::Conflict,
];

/// 把字符串转义成 JSON 字符串字面量的**内容**（不含两侧引号）。
///
/// 只处理 JSON 规范要求的：`"`、`\`、控制字符。**不**把中文转成 `\uXXXX`——
/// JSON 允许直接放 UTF-8，转义只会让日志不可读、让 `data` 变大。
pub fn escape_json(s: &str) -> String {
    let mut out = String::with_capacity(s.len() + 8);
    for ch in s.chars() {
        match ch {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            '\u{08}' => out.push_str("\\b"),
            '\u{0c}' => out.push_str("\\f"),
            c if (c as u32) < 0x20 => {
                // 其余控制字符走 \u00XX。这段一年也走不到一次，不值得优化。
                out.push_str(&format!("\\u{:04x}", c as u32));
            }
            c => out.push(c),
        }
    }
    out
}

/// 组一条完整的 JSON-RPC 2.0 错误响应。
///
/// 形状固定为：
/// ```json
/// {"jsonrpc":"2.0","id":7,"error":{"code":-32006,"message":"…","data":{"error_name":"stale_handle","retry":"after_refresh","hint":"…"}}}
/// ```
///
/// `id = None` 时输出 `"id":null`——这是 JSON-RPC 规定"解析失败时无法得知 id"的写法。
/// `data_json` 必须是**已经合法的 JSON 片段**（比如 `{"path":"res://main.tscn"}`），
/// 本函数不校验它，因为调用方（工具层）本来就要自己拼 `data`，再解析一遍只是浪费。
pub fn error_response(id: Option<i64>, code: ErrorCode, data_json: Option<&str>) -> String {
    let id_part = match id {
        Some(v) => v.to_string(),
        None => "null".to_string(),
    };

    let mut error = String::with_capacity(192);
    error.push_str(&format!(
        "{{\"code\":{},\"message\":\"{}\",\"data\":{{\"error_name\":\"{}\",\"retry\":\"{}\"",
        code.wire_code(),
        escape_json(code.message()),
        code.name(),
        code.retry(),
    ));

    // hint 只有业务错误才有，标准错误（-32700..-32603）理应没有：
    // "你的 JSON 坏了"没有可执行的下一步。这条规则由 specs/protocol.toml 的注释定义，
    // 由本 crate 的测试 business_errors_must_have_hint 守着。
    if let Some(hint) = code.hint() {
        error.push_str(&format!(",\"hint\":\"{}\"", escape_json(hint)));
    }

    if let Some(detail) = data_json {
        error.push_str(",\"detail\":");
        error.push_str(detail);
    }

    error.push_str("}}");

    format!(
        "{{\"jsonrpc\":\"{}\",\"id\":{},\"error\":{}}}",
        JSONRPC_VERSION, id_part, error
    )
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::collections::HashSet;

    #[test]
    fn all_codes_are_listed() {
        // ALL_ERRORS 必须覆盖生成物里的每一个变体：总数对不上说明新增错误码时忘了同步。
        assert_eq!(ALL_ERRORS.len(), 19, "错误码总数变了，同步 ALL_ERRORS 与本断言");
        let listed: HashSet<i32> = ALL_ERRORS.iter().map(|c| c.wire_code()).collect();
        assert_eq!(listed.len(), 19, "ALL_ERRORS 里有重复值");

        // 逐个反查：能从 wire 值还原出同一个变体。
        for code in ALL_ERRORS {
            assert_eq!(
                ErrorCode::from_wire(code.wire_code()),
                Some(code),
                "{} 的 wire_code 反查失败",
                code.name()
            );
        }
    }

    #[test]
    fn wire_codes_are_in_the_documented_ranges() {
        for code in ALL_ERRORS {
            let w = code.wire_code();
            assert!(
                (-32768..=0).contains(&w),
                "{} 的码 {w} 不在 JSON-RPC 的负值保留区",
                code.name()
            );
        }
        // 标准错误与业务错误的分界：标准 5 个必须在 -32700..=-32600，业务必须在 -32099..=-32001。
        assert_eq!(ErrorCode::ParseError.wire_code(), -32700);
        assert!(ErrorCode::InvalidRequest.wire_code() <= -32600);
        assert_eq!(ErrorCode::InternalError.wire_code(), -32603);
        assert_eq!(ErrorCode::Timeout.wire_code(), -32001);
        assert_eq!(ErrorCode::Conflict.wire_code(), -32014);
    }

    #[test]
    fn names_are_unique_snake_case() {
        let mut seen = HashSet::new();
        for code in ALL_ERRORS {
            let n = code.name();
            assert!(
                n.chars().all(|c| c.is_ascii_lowercase() || c.is_ascii_digit() || c == '_'),
                "{n} 不是 snake_case"
            );
            assert!(!n.starts_with('_') && !n.ends_with('_'), "{n} 首尾有下划线");
            assert!(seen.insert(n), "{n} 重复了");
        }
    }

    #[test]
    fn messages_are_not_empty() {
        for code in ALL_ERRORS {
            assert!(!code.message().trim().is_empty(), "{} 没有 message", code.name());
        }
    }

    #[test]
    fn business_errors_must_have_hint() {
        // specs/protocol.toml 的原话是「-32001..-32099 业务错误**必须**带 hint，标准错误**可**无」。
        // "可无"不等于"必须没有"——第一次写这条断言时我按"标准错误不能有 hint"来断，
        // 结果被 -32601 method_not_found 抓住：它是 JSON-RPC 的标准码，但在我们这里
        // 表示"工具不存在"，下一句"用 tools.list 看有哪些工具"是真能执行的，所以它就该有 hint。
        //
        // 真正的判据是"这个 hint 能否被执行"，不是"这个码属于哪一段"。所以：
        //   - 业务错误：必须有（这条硬性）；
        //   - 结构性问题（parse_error / invalid_request）：必须没有——请求体本身就是坏的，
        //     没法告诉调用方下一步做什么。
        for code in ALL_ERRORS {
            let w = code.wire_code();
            if (-32099..=-32001).contains(&w) {
                assert!(code.hint().is_some(), "业务错误 {} 缺 hint", code.name());
            }
        }

        for code in [ErrorCode::ParseError, ErrorCode::InvalidRequest] {
            assert!(
                code.hint().is_none(),
                "{} 是结构性问题，请求体本身坏了，不该给 hint（给了也没有可执行的下一步）",
                code.name()
            );
        }

        // 反过来，这两个标准码在语义上是"能救的"，必须给 hint。
        for code in [ErrorCode::MethodNotFound, ErrorCode::InvalidParams] {
            assert!(
                code.hint().is_some(),
                "{} 语义上可救（换个名字/改个参数），必须给 hint",
                code.name()
            );
        }
    }

    #[test]
    fn retry_policy_is_a_known_verb() {
        let allowed = [
            "never",
            "once",
            "maybe",
            "with_backoff",
            "after_fix",
            "after_refresh",
            "with_token",
            "later",
        ];
        for code in ALL_ERRORS {
            assert!(
                allowed.contains(&code.retry()),
                "{} 的 retry 值 {:?} 不在约定集合里",
                code.name(),
                code.retry()
            );
        }
    }

    #[test]
    fn escape_json_handles_quotes_newlines_and_cjk() {
        let raw = "he said \"hi\"\n第二行\ttab\\slash";
        let got = escape_json(raw);
        assert!(!got.contains('\n'), "换行没转义：{got}");
        assert!(!got.contains('\t'), "制表符没转义：{got}");
        assert!(got.starts_with("he said \\\"hi\\\""), "引号没转义：{got}");
        assert!(got.contains("第二行"), "中文被转义了，不该：{got}");
        assert!(got.contains("\\\\slash"), "反斜杠没转义：{got}");
    }

    #[test]
    fn escape_json_handles_control_chars() {
        let got = escape_json("\u{01}\u{1f}");
        assert_eq!(got, "\\u0001\\u001f");
    }

    #[test]
    fn error_response_shape() {
        let s = error_response(Some(7), ErrorCode::StaleHandle, Some("{\"handle\":12}"));
        assert!(s.starts_with("{\"jsonrpc\":\"2.0\",\"id\":7,\"error\":{"), "头部不对：{s}");
        assert!(s.contains("\"code\":-32006"), "码不对：{s}");
        assert!(s.contains("\"error_name\":\"stale_handle\""), "名字不对：{s}");
        assert!(s.contains("\"retry\":\"after_refresh\""), "重试建议不对：{s}");
        assert!(s.contains("\"detail\":{\"handle\":12}"), "data.detail 没传进去：{s}");
        assert!(s.ends_with("}}"), "结尾大括号不平衡：{s}");
    }

    #[test]
    fn error_response_with_null_id_and_no_hint() {
        let s = error_response(None, ErrorCode::ParseError, None);
        assert!(s.contains("\"id\":null"), "解析失败时 id 必须是 null：{s}");
        assert!(!s.contains("\"hint\""), "标准错误不该带 hint：{s}");
        assert!(!s.contains("\"detail\""), "没给 data 就不该有 detail：{s}");
    }

    #[test]
    fn error_response_messages_stay_valid_json_ish() {
        // 不引 serde 也能做一个弱断言：转义后不应出现裸露的双引号导致字段错位。
        // 具体做法：数一下引号数量必须为偶数（每个字符串都成对）。
        let s = error_response(Some(1), ErrorCode::InvalidParams, None);
        let quotes = s.matches('"').count();
        assert_eq!(quotes % 2, 0, "引号没配对：{s}");
    }

    #[test]
    fn methods_and_events_are_namespaced() {
        assert_eq!(METHOD_AGENT_HELLO, "agent.hello");
        assert!(METHOD_CANCEL.starts_with("$/"), "$/ 前缀是 JSON-RPC 的保留命名空间");
        assert_eq!(METHOD_TOOLS_CALL, "tools.call");
        assert_eq!(EVENT_ENGINE_READY, "engine.ready");
        assert_eq!(PROTOCOL_VERSION, 1);
    }
}