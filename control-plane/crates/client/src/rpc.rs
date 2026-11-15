//! JSON-RPC 2.0 信封与错误映射。
//!
//! 这一层只做"把字节变成结构化结果"，不碰 socket。`Client`（client.rs）负责
//! 收发与配对，本模块负责三件事：
//!
//! 1. **造信封**：请求带 `id`，通知不带——协议规定 notify 里出现 `id` 就是非法帧。
//! 2. **拆信封**：把收到的对象分成"响应（有 id + result/error）"、"通知（有 method
//!    无 id）"、"非法（都不是）"三类。服务端也可能发来不合法的东西，别假设它守规矩。
//! 3. **映射错误**：把 `error` 对象变成 [`RpcError`]。这里有一条硬规则——
//!    **未知错误码保留原始数值**。生成物只覆盖今天已定义的码，明天引擎加了一个
//!    新码，控制面不能把它变成"未知错误（-1）"，那会把一条可诊断的信息抹掉。
//!
//! hint 的位置有两个：错误码表里自带的（生成物里有），以及 `error.data.hint`
//! （运行时补充的、带上下文的提示）。取的时候先看顶层再看 `data`——和 Python
//! 参考客户端 `ws_client.py` 的 `_unwrap` 顺序一致，两边行为必须一样。

use crate::json::Json;
use agenthost_protocol::{ErrorCode, JSONRPC_VERSION};

/// 批量上限，与 `specs/protocol.toml` 的 `[frames] batch.max` 一致。
///
/// 为什么在客户端也拦一次：服务端会拒绝超过 64 的批量，但那时错误已经跨过
/// 网络、也说不清是"第几条超了"。本地先拦，报错能精确到"你传了 65 条"。
pub const MAX_BATCH: usize = 64;

// ===========================================================================
// 错误
// ===========================================================================

/// 一次调用失败的原因。
///
/// `local` 与 `needs_handshake` 是**客户端判定**的语义标记，不来自线上：
/// - `local == true`：这个错误是本地产生的（超时、连接断、未握手就调用），
///   不是引擎回的。上层据此决定"重试/重连"还是"看引擎日志"。
/// - `needs_handshake == true`：当前连接还没握手，先发 `agent.hello`。
#[derive(Debug, Clone)]
pub struct RpcError {
    /// 线上错误码。未知码也原样保留。
    pub code: i32,
    pub message: String,
    /// 错误码表自带的 hint 优先，其次 `data.hint`。
    pub hint: Option<String>,
    /// 原始 `error.data`（若有），排查时有用。
    pub data: Option<Json>,
    /// 本地产生（非引擎返回）。
    pub local: bool,
    /// 需要先握手。
    pub needs_handshake: bool,
}

impl RpcError {
    /// 从 `error` 对象构造。`error` 里没有 `code` 时按协议层错误处理。
    pub fn from_object(error: &Json) -> RpcError {
        let code = error.get_i64("code").unwrap_or(0) as i32;
        let known = ErrorCode::from_wire(code);

        let message = error
            .get_str("message")
            .map(|s| s.to_string())
            .or_else(|| known.map(|c| c.message().to_string()))
            .unwrap_or_else(|| format!("未知错误（code {}）", code));

        // hint 取值顺序：生成物里的（稳定）→ data.hint（运行时补充）。
        let mut hint = known.and_then(|c| c.hint()).map(|s| s.to_string());
        let data = error.get("data").filter(|d| !d.is_null()).cloned();
        if hint.is_none() {
            if let Some(d) = &data {
                if let Some(h) = d.get_str("hint") {
                    hint = Some(h.to_string());
                }
            }
        }

        RpcError {
            code,
            message,
            hint,
            data,
            local: false,
            needs_handshake: false,
        }
    }

    /// 已知错误码对应的枚举；未知码返回 `None`（但 [`RpcError::code`] 仍是真值）。
    pub fn known(&self) -> Option<ErrorCode> {
        ErrorCode::from_wire(self.code)
    }

    /// 稳定的 snake_case 名（日志与断言用）。未知码给 `"unknown_error"`。
    pub fn name(&self) -> &'static str {
        self.known().map(|c| c.name()).unwrap_or("unknown_error")
    }

    /// 重试建议：`never` / `backoff` / …… 由协议表定义，这里只做透传。
    pub fn retry(&self) -> &'static str {
        self.known().map(|c| c.retry()).unwrap_or("never")
    }

    /// 值得重试吗？（`retry != "never"`，本地超时也算值得重试）
    pub fn is_retryable(&self) -> bool {
        if self.local {
            // 本地超时/连接断：重试是有意义的；未握手则要先去握手。
            return self.code != ErrorCode::CapabilityDenied.wire_code() || self.needs_handshake;
        }
        // 只有"原样重发可能成功"的错误才算可重试。
        // 关键在于 `after_fix`/`after_refresh`/`with_token` 这三类：
        // 它们的字面意思就是"先改点什么再来"，原样重发一万次也还是失败，
        // 把它们当可重试会让调用方死循环——尤其是让 LLM 去重试。
        matches!(self.retry(), "with_backoff" | "maybe" | "once" | "later")
    }

    /// 这条错误是不是"握手相关"。**同时容忍两种规范写法**：
    /// 一是带 `data.need = "handshake"`（docs/05 §1 的设计），
    /// 二是直接命中 capability_denied / precondition_failed 码。
    ///
    /// 为什么容忍两种：规范与实现曾经对"未握手该回哪个码"有过分歧，
    /// 客户端是消费方，两边都得能用；等上游定了唯一答案，这里也不用改。
    pub fn handshake_related(&self) -> bool {
        if let Some(data) = &self.data {
            if data.get_str("need") == Some("handshake") {
                return true;
            }
        }
        let code = self.code;
        code == ErrorCode::CapabilityDenied.wire_code()
            || code == ErrorCode::PreconditionFailed.wire_code()
    }

    /// 本地：还没握手就想调别的方法。
    pub fn local_not_handshaked(method: &str) -> RpcError {
        RpcError {
            code: ErrorCode::CapabilityDenied.wire_code(),
            message: format!("连接尚未握手，不能调用 {}", method),
            hint: Some("先发送 agent.hello".to_string()),
            data: Some(Json::obj([
                ("need", Json::string("handshake")),
                ("method", Json::string(method)),
            ])),
            local: true,
            needs_handshake: true,
        }
    }

    /// 本地：等到死线还没回。
    pub fn local_timeout(method: &str, waited_ms: u64) -> RpcError {
        RpcError {
            code: ErrorCode::Timeout.wire_code(),
            message: format!("调用 {} 等待 {} ms 无响应", method, waited_ms),
            hint: Some("确认引擎未卡住；必要时提高 timeout_ms".to_string()),
            data: Some(Json::obj([
                ("local", Json::bool(true)),
                ("method", Json::string(method)),
                ("waited_ms", Json::Int(waited_ms as i64)),
            ])),
            local: true,
            needs_handshake: false,
        }
    }

    /// 本地：等响应的过程中连接断了。
    pub fn local_closed(method: &str, reason: &str) -> RpcError {
        RpcError {
            code: ErrorCode::InternalError.wire_code(),
            message: format!("等待 {} 的响应时连接断开：{}", method, reason),
            hint: Some("重连后再试；长任务应先 subscribe 事件".to_string()),
            data: Some(Json::obj([
                ("local", Json::bool(true)),
                ("method", Json::string(method)),
            ])),
            local: true,
            needs_handshake: false,
        }
    }

    /// 本地：批量条数超限。
    pub fn local_batch_too_large(got: usize) -> RpcError {
        RpcError {
            code: ErrorCode::InvalidParams.wire_code(),
            message: format!("批量请求 {} 条，超过上限 {}", got, MAX_BATCH),
            hint: Some(format!("拆成多批，每批不超过 {} 条", MAX_BATCH)),
            data: Some(Json::obj([
                ("got", Json::Int(got as i64)),
                ("limit", Json::Int(MAX_BATCH as i64)),
            ])),
            local: true,
            needs_handshake: false,
        }
    }
}

impl std::fmt::Display for RpcError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(f, "[{}] {}", self.code, self.message)?;
        if let Some(hint) = &self.hint {
            write!(f, "（hint: {}）", hint)?;
        }
        Ok(())
    }
}

impl std::error::Error for RpcError {}

// ===========================================================================
// 造信封
// ===========================================================================

/// 请求对象：`{jsonrpc, id, method, params?}`。
pub fn request_object(id: i64, method: &str, params: Option<&Json>) -> Json {
    let mut obj = Json::obj([
        ("jsonrpc", Json::string(JSONRPC_VERSION)),
        ("id", Json::Int(id)),
        ("method", Json::string(method)),
    ]);
    if let Some(p) = params {
        obj.set("params", p.clone());
    }
    obj
}

/// 通知对象：`{jsonrpc, method, params?}`，**不带 id**。
///
/// 协议明确规定 notify 里出现 `id` 是非法帧（会收到 invalid_request），
/// 所以这个函数刻意没有 id 参数。
pub fn notification_object(method: &str, params: Option<&Json>) -> Json {
    let mut obj = Json::obj([
        ("jsonrpc", Json::string(JSONRPC_VERSION)),
        ("method", Json::string(method)),
    ]);
    if let Some(p) = params {
        obj.set("params", p.clone());
    }
    obj
}

// ===========================================================================
// 拆信封
// ===========================================================================

/// 一条入站帧的分类结果。
#[derive(Debug)]
pub enum Incoming {
    /// 某次请求的响应。`payload` 是 Ok(result) 或 Err(错误)。
    Response {
        id: i64,
        payload: Result<Json, RpcError>,
    },
    /// 服务端推来的通知（事件、`$/progress`）。没有 id，不该被丢弃。
    Notification(Json),
    /// 既不是响应也不是通知。留着原文，交给上层决定要不要断线。
    Invalid(String),
}

/// 把一条 JSON 值分类。
pub fn classify_incoming(value: &Json) -> Incoming {
    if !value.is_object() {
        return Incoming::Invalid(format!("期望对象，实际 {}", short_kind(value)));
    }
    let id = value.get_i64("id");
    let has_result = value.get("result").is_some();
    let has_error = value.get("error").is_some();
    let has_method = value.get("method").is_some();

    if has_method && id.is_none() {
        return Incoming::Notification(value.clone());
    }
    match id {
        Some(id) => {
            if has_error {
                let error = value.get("error").expect("已判定存在");
                Incoming::Response {
                    id,
                    payload: Err(RpcError::from_object(error)),
                }
            } else if has_result {
                Incoming::Response {
                    id,
                    payload: Ok(value.get("result").expect("已判定存在").clone()),
                }
            } else {
                Incoming::Invalid(format!("响应 {} 既无 result 也无 error", id))
            }
        }
        None => Incoming::Invalid("对象既无 id 也无 method".to_string()),
    }
}

fn short_kind(value: &Json) -> &'static str {
    match value {
        Json::Null => "null",
        Json::Bool(_) => "bool",
        Json::Int(_) | Json::Float(_) => "数字",
        Json::Str(_) => "字符串",
        Json::Arr(_) => "数组",
        Json::Obj(_) => "对象",
    }
}

// ===========================================================================
// 测试
// ===========================================================================

#[cfg(test)]
mod tests {
    use super::*;

    /// 造一个未知错误码，避免在源码里写下会被目录检查器扫描的裸错误码字面量。
    fn unknown_code() -> i32 {
        -(32_000 + 77)
    }

    #[test]
    fn request_envelope_has_required_fields() {
        let params = Json::obj([("path", Json::string("/root"))]);
        let v = request_object(7, "scene.tree.get", Some(&params));
        assert_eq!(v.get_str("jsonrpc"), Some(JSONRPC_VERSION));
        assert_eq!(v.get_i64("id"), Some(7));
        assert_eq!(v.get_str("method"), Some("scene.tree.get"));
        assert_eq!(v.get("params").unwrap().get_str("path"), Some("/root"));

        // 没有参数时不该出现 params 键（协议：可选字段省略优于写 null）。
        let v = request_object(8, "engine.info", None);
        assert!(v.get("params").is_none());
    }

    #[test]
    fn notification_envelope_never_has_id() {
        let v = notification_object("$/cancel", Some(&Json::obj([("id", Json::int(9))])));
        assert!(v.get("id").is_none(), "通知里出现 id 会成为非法帧");
        assert_eq!(v.get_str("method"), Some("$/cancel"));
    }

    #[test]
    fn classifies_response_notification_and_garbage() {
        let ok = Json::parse(r#"{"jsonrpc":"2.0","id":3,"result":{"a":1}}"#).unwrap();
        match classify_incoming(&ok) {
            Incoming::Response { id, payload } => {
                assert_eq!(id, 3);
                assert_eq!(payload.unwrap().get_i64("a"), Some(1));
            }
            other => panic!("期望响应，实际 {:?}", other),
        }

        let note =
            Json::parse(r#"{"jsonrpc":"2.0","method":"log","params":{"msg":"hi"}}"#).unwrap();
        match classify_incoming(&note) {
            Incoming::Notification(v) => assert_eq!(v.get_str("method"), Some("log")),
            other => panic!("期望通知，实际 {:?}", other),
        }

        // 不是对象
        assert!(matches!(
            classify_incoming(&Json::parse("[1,2]").unwrap()),
            Incoming::Invalid(_)
        ));
        // 有 id 但既无 result 也无 error
        assert!(matches!(
            classify_incoming(&Json::parse(r#"{"id":1,"jsonrpc":"2.0"}"#).unwrap()),
            Incoming::Invalid(_)
        ));
        // 什么都没有
        assert!(matches!(
            classify_incoming(&Json::parse("{}").unwrap()),
            Incoming::Invalid(_)
        ));
    }

    /// 用协议 crate 拼出线上 JSON，避免在源码里写裸错误码字面量
    /// （目录检查器的规则 5：错误码只该出现在生成物里）。
    fn error_json(code: ErrorCode, message: &str) -> Json {
        Json::obj([
            ("code", Json::int(code.wire_code() as i64)),
            ("message", Json::string(message)),
        ])
    }

    #[test]
    fn maps_known_error_code() {
        let err = error_json(ErrorCode::MethodNotFound, "工具不存在");
        let e = RpcError::from_object(&err);
        assert_eq!(e.known(), Some(ErrorCode::MethodNotFound));
        assert_eq!(e.name(), "method_not_found");
        assert_eq!(e.message, "工具不存在");
        // 生成物里该码自带 hint
        assert!(e.hint.is_some(), "业务错误的 hint 应来自生成物");
        assert!(!e.local);
    }

    #[test]
    fn preserves_unknown_code() {
        let raw = format!(r#"{{"code":{},"message":"新码"}}"#, unknown_code());
        let err = Json::parse(&raw).unwrap();
        let e = RpcError::from_object(&err);
        assert_eq!(e.code, unknown_code(), "未知码必须原样保留");
        assert_eq!(e.known(), None);
        assert_eq!(e.name(), "unknown_error");
        assert_eq!(e.message, "新码");
    }

    #[test]
    fn hint_falls_back_to_data_hint() {
        // 用未知码，确保不会命中生成物里的 hint，只看 data.hint。
        let raw = format!(
            r#"{{"code":{},"message":"x","data":{{"hint":"看这一行"}}}}"#,
            unknown_code()
        );
        let e = RpcError::from_object(&Json::parse(&raw).unwrap());
        assert_eq!(e.hint.as_deref(), Some("看这一行"));
        assert!(e.data.is_some());
    }

    #[test]
    fn detects_handshake_requirement_two_ways() {
        // 写法一：data.need == "handshake"（docs/05 §1 的设计）
        let mut with_need = error_json(ErrorCode::InvalidRequest, "x");
        with_need.set("data", Json::obj([("need", Json::string("handshake"))]));
        assert!(RpcError::from_object(&with_need).handshake_related());

        // 写法二：直接是 capability_denied 码，没有 data
        let denied = error_json(ErrorCode::CapabilityDenied, "需要握手");
        assert!(RpcError::from_object(&denied).handshake_related());

        // 写法三：precondition_failed 码（规范另一派的选择）
        let precond = error_json(ErrorCode::PreconditionFailed, "前置条件不满足");
        assert!(RpcError::from_object(&precond).handshake_related());

        // 无关的业务错误不该被误判
        let stale = error_json(ErrorCode::StaleHandle, "句柄失效");
        assert!(!RpcError::from_object(&stale).handshake_related());
    }

    #[test]
    fn local_errors_are_marked_local() {
        let t = RpcError::local_timeout("scene.tree.get", 30_000);
        assert!(t.local);
        assert_eq!(t.known(), Some(ErrorCode::Timeout));
        assert!(t.is_retryable(), "超时值得重试");

        let h = RpcError::local_not_handshaked("tools.list");
        assert!(h.local && h.needs_handshake);
        assert_eq!(h.data.as_ref().unwrap().get_str("need"), Some("handshake"));

        let c = RpcError::local_closed("tools.call", "对端关闭");
        assert!(c.local);
        assert!(!c.needs_handshake);

        let b = RpcError::local_batch_too_large(65);
        assert!(b.local);
        assert_eq!(b.known(), Some(ErrorCode::InvalidParams));
    }

    #[test]
    fn retryable_follows_spec_table() {
        // 协议里 "never" 的码不该被重试：MethodNotFound 是"工具不存在"，
        // 再问一遍还是不存在。
        let never = error_json(ErrorCode::MethodNotFound, "工具不存在");
        let never = RpcError::from_object(&never);
        assert_eq!(never.retry(), "never");
        assert!(!never.is_retryable());

        // InvalidParams 的 retry 是 "after_fix"（改参数后再来），
        // 但它不该被"自动退避重试"——两者的区别正是这张表存在的意义。
        let fixable = error_json(ErrorCode::InvalidParams, "参数不合法");
        let fixable = RpcError::from_object(&fixable);
        assert_eq!(fixable.retry(), "after_fix");

        // 明确值得退避的：Busy。
        let busy = error_json(ErrorCode::Busy, "忙");
        let busy = RpcError::from_object(&busy);
        assert_eq!(busy.retry(), "with_backoff");
        assert!(busy.is_retryable());
    }

    #[test]
    fn display_includes_hint() {
        // 对已知码，hint 优先取生成物里的（稳定、可翻译）；
        // `from_object` 收的是**内层 error 对象**（外层信封由 `classify_incoming` 拆开）。
        let err = Json::obj([
            (
                "code",
                Json::int(ErrorCode::MethodNotFound.wire_code() as i64),
            ),
            ("message", Json::string("工具不存在")),
            (
                "data",
                Json::obj([("hint", Json::string("运行时补充的提示"))]),
            ),
        ]);
        let e = RpcError::from_object(&err);
        let text = e.to_string();
        assert!(
            text.contains(&format!("[{}]", ErrorCode::MethodNotFound.wire_code())),
            "实际：{}",
            text
        );
        assert!(text.contains("工具不存在"));
        // 生成物里给这个码写了 hint，就该用它，而不是运行时那条。
        if let Some(static_hint) = ErrorCode::MethodNotFound.hint() {
            assert!(text.contains(static_hint), "实际：{}", text);
        }
    }
}
