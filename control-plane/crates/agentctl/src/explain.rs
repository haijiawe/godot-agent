//! 错误码人读化。
//!
//! 输入是 [`RpcError`]，输出是**能照着做**的一段话：五个固定字段
//! （code / name / message / hint / retry）+ 最后一句「你现在该做什么」。
//!
//! 为什么要有最后那句：生成物里的 `hint` 是**协议层**的说明（"data.missing 列出缺的
//! 能力位"），它讲的是错误结构，不是"人下一步干什么"。这两件事都得说，不然拿到
//! 一个 -32003 的人还是要回来问"所以我该改什么"。
//!
//! 两个纪律（src/README.md）在这里落地：
//! 1. 错误分两类显示：`-32700..-32603` 是**协议错误**（请求本身不合法），
//!    `-32001..-32014` 是**引擎业务错误**（引擎理解了但拒绝执行）。两类排查方向完全不同。
//! 2. 所有码值从 `agenthost_protocol::ErrorCode` 取，本文件不写字面量。

use agenthost_client::json::Json;
use agenthost_client::rpc::RpcError;
use agenthost_protocol::ErrorCode;

/// agentctl 的退出码（src/README.md 的约定）。
pub const EXIT_OK: u8 = 0;
/// 引擎返回了错误（协议层或业务层）。
pub const EXIT_ENGINE: u8 = 1;
/// 连不上引擎，或握手失败。
pub const EXIT_LINK: u8 = 2;
/// 参数/用法错误：agentctl 自己拒绝执行。
pub const EXIT_USAGE: u8 = 3;

/// 错误的大类。**这个分类决定了人该去看哪儿**：
/// 协议错误 = 看请求怎么造的；业务错误 = 看引擎状态与能力位。
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Kind {
    /// `-32700..-32603`：JSON-RPC 层，请求本身不合法。
    Protocol,
    /// `-32001..-32014`：引擎理解了请求，但拒绝/失败。
    EngineBusiness,
    /// 本地产生（超时、连接断、未握手），不是引擎回的。
    Local,
    /// 不在协议表里的码：两端版本对不上。
    Unknown,
}

impl Kind {
    pub fn label(self) -> &'static str {
        match self {
            Kind::Protocol => "协议错误（请求本身不合法：JSON-RPC 层）",
            Kind::EngineBusiness => "引擎业务错误（引擎理解了请求但拒绝执行）",
            Kind::Local => "本地错误（不是引擎回的：超时/断连/未握手）",
            Kind::Unknown => "未知错误（这个 code 不在当前协议表里）",
        }
    }
}

/// 判断错误大类。
///
/// `local` 优先：本地超时的 code 可能复用了 `timeout`，但排查方向完全不同
/// （一个看网络/引擎卡死，一个看引擎自己的超时实现）。
pub fn kind(err: &RpcError) -> Kind {
    if err.local {
        return Kind::Local;
    }
    let code = err.code;
    if code == ErrorCode::ParseError.wire_code()
        || code == ErrorCode::InvalidRequest.wire_code()
        || code == ErrorCode::MethodNotFound.wire_code()
        || code == ErrorCode::InvalidParams.wire_code()
        || code == ErrorCode::InternalError.wire_code()
    {
        return Kind::Protocol;
    }
    if ErrorCode::from_wire(code).is_some() {
        return Kind::EngineBusiness;
    }
    Kind::Unknown
}

/// 「你现在该做什么」——一句话，动词开头，能直接照着做。
///
/// 刻意与生成物的 `hint()` 分开维护：hint 讲**错误结构**（去 data 里看什么），
/// 这里讲**动作**（敲什么、改什么）。两者说同一件事会浪费一行。
pub fn advice(err: &RpcError) -> &'static str {
    if err.local {
        return match err.known() {
            Some(ErrorCode::InvalidParams) => {
                // 目前只有一种本地 InvalidParams：批量条数超上限。
                "一次 batch 的条数超上限：拆成几条发，或先 `agentctl hello` 看 limits.max_batch_size"
            }
            _ if err.needs_handshake => {
                "这条连接还没握手：先跑 `agentctl hello` 确认握手本身能过（正常路径不会出现这个错）"
            }
            Some(ErrorCode::Timeout) => {
                "本地等超时了：先用 --timeout-ms 放大；再确认引擎没卡在长任务上（看引擎日志）"
            }
            _ => "连接断了：引擎可能崩了或被关了；重启引擎再试，看引擎侧日志找原因",
        };
    }
    match err.known() {
        Some(ErrorCode::CapabilityDenied) => {
            "服务器没给你这个能力位：用 --caps 只请求你真正需要的，或让引擎以 --agent-write 启动"
        }
        Some(ErrorCode::MethodNotFound) => {
            "没有这个方法/工具名：先 `agentctl list` 看真名；工具要走 tools.call 的 params.name，不是直接当方法发"
        }
        Some(ErrorCode::ToolNotVisible) => {
            "这个工具在当前会话不可见：能力位不够时它连 list 都不出现，别靠猜名字"
        }
        Some(ErrorCode::InvalidParams) => {
            "参数不合法：按 `agentctl list --detail params` 里的名/类型/必填/枚举值改，再重发"
        }
        Some(ErrorCode::ParseError) | Some(ErrorCode::InvalidRequest) => {
            "请求帧本身不合法：这是 agentctl（或手写 --args）那边的问题，带 --verbose 抓请求原文"
        }
        Some(ErrorCode::InternalError) => {
            "引擎内部失败：带 --verbose 的原文报 issue；同样的输入重复失败就是真 bug"
        }
        Some(ErrorCode::Timeout) => {
            "引擎侧超时：长任务换异步工具，或调大 params.timeout_ms（上限见 hello 的 limits）"
        }
        Some(ErrorCode::Busy) => "引擎忙：等一会儿再试；批量就减小 batch 条数",
        Some(ErrorCode::Cancelled) => "请求被取消了：这不是故障，通常是你（或上层）发了 $/cancel",
        Some(ErrorCode::StaleHandle) => {
            "句柄失效了：用 scene.tree.get 重新取句柄；scene.reload 之后所有旧句柄都作废"
        }
        Some(ErrorCode::NotFound) => {
            "目标不存在：按 data.at 里的路径核对；节点路径要 /root/... 开头，资源要 res://"
        }
        Some(ErrorCode::PathDenied) => {
            "路径被沙箱拒绝了：只允许 res:// 与 user://，不要用绝对路径、.. 穿越或符号链接"
        }
        Some(ErrorCode::Unsupported) => {
            "当前模式/平台不支持：运行时模式没有撤销栈，写工具不可用——让引擎以编辑器模式起来"
        }
        Some(ErrorCode::VersionMismatch) => {
            "协议版本不兼容：两端都升到同一个 major（引擎侧 agenthost 与控制面一起升）"
        }
        Some(ErrorCode::PreconditionFailed) => {
            "引擎状态不满足前置条件：按 data.need 补状态，例如先打开一个场景再写"
        }
        Some(ErrorCode::ConfirmationRequired) => {
            "需要二次确认：把同一请求原样重发，并在 args 里带上 data.confirm_token（30 秒内有效）"
        }
        Some(ErrorCode::QuotaExceeded) => {
            "超配额了：看 data.limit / data.actual；删点东西、减小 limit 或分块做"
        }
        Some(ErrorCode::Conflict) => {
            "状态冲突：重新读一遍状态再改；命名重复、并发修改、场景未保存都会这样"
        }
        None => "未知错误码：引擎与 agentctl 的协议表不一致，先把两端版本对齐再看",
    }
}

/// 一个人读的错误块。字段与生成物一一对应，不加工数值。
#[derive(Debug, Clone)]
pub struct Human {
    pub code: i32,
    pub name: &'static str,
    pub message: String,
    pub hint: String,
    pub retry: &'static str,
    pub kind: Kind,
    pub advice: &'static str,
    pub data: Option<Json>,
}

impl Human {
    pub fn of(err: &RpcError) -> Human {
        Human {
            code: err.code,
            name: err.name(),
            message: err.message.clone(),
            hint: err
                .hint
                .clone()
                .unwrap_or_else(|| "（引擎没给提示）".to_string()),
            retry: err.retry(),
            kind: kind(err),
            advice: advice(err),
            data: err.data.clone(),
        }
    }

    /// 五字段 + data（有才打）+ 最后一句建议。
    ///
    /// 字段名用英文且左对齐：中文标签长度不一，混排会让值那一列对不齐。
    pub fn render(&self) -> String {
        let mut out = format!("[错误] {}\n", self.kind.label());
        out.push_str(&format!("  code      {}\n", self.code));
        out.push_str(&format!("  name      {}\n", self.name));
        out.push_str(&format!("  message   {}\n", self.message));
        out.push_str(&format!("  hint      {}\n", self.hint));
        out.push_str(&format!("  retry     {}\n", self.retry));
        if let Some(data) = &self.data {
            out.push_str(&format!("  data      {}\n", data.stringify()));
        }
        out.push_str(&format!("你现在该做什么：{}\n", self.advice));
        out
    }
}

/// 便捷入口：直接拿一段可打印文本。
pub fn render(err: &RpcError) -> String {
    Human::of(err).render()
}

/// RPC 错误 → 退出码。
///
/// 规则（src/README.md）：
/// - 引擎回的错（不论协议层还是业务层）→ 1。区分靠输出里的 code，不靠退出码。
/// - 本地连接类失败（超时/断连/未握手）→ 2：对脚本来说"没连上"和"引擎说不行"
///   必须能分开，否则重试逻辑会去重试一个永远失败的请求。
/// - 本地**用法**类失败（批量超上限）→ 3：这是 agentctl 自己拒绝执行。
pub fn exit_code(err: &RpcError) -> u8 {
    if !err.local {
        return EXIT_ENGINE;
    }
    if err.needs_handshake {
        return EXIT_LINK;
    }
    if err.code == ErrorCode::InvalidParams.wire_code() {
        return EXIT_USAGE;
    }
    EXIT_LINK
}

#[cfg(test)]
mod tests {
    use super::*;

    /// 造一个"引擎回来的"错误：只要 code 对，其它字段不影响分类。
    fn remote(code: ErrorCode) -> RpcError {
        RpcError {
            code: code.wire_code(),
            message: code.message().to_string(),
            hint: code.hint().map(|s| s.to_string()),
            data: None,
            local: false,
            needs_handshake: false,
        }
    }

    #[test]
    fn capability_denied_is_humanized_with_an_action() {
        let err = remote(ErrorCode::CapabilityDenied);
        let human = Human::of(&err);
        assert_eq!(human.code, ErrorCode::CapabilityDenied.wire_code());
        assert_eq!(human.name, "capability_denied");
        assert_eq!(human.retry, "never");
        assert_eq!(human.kind, Kind::EngineBusiness);
        // 五字段都要有值：hint 缺了也要填一句，不能打成空行
        assert!(!human.hint.is_empty());
        assert!(!human.message.is_empty());
        // 「你现在该做什么」必须是可执行动作：给出 --caps 与 --agent-write 两条路
        assert!(human.advice.contains("--caps"), "{}", human.advice);
        assert!(human.advice.contains("--agent-write"), "{}", human.advice);
        let text = human.render();
        for field in ["code", "name", "message", "hint", "retry"] {
            assert!(text.contains(field), "渲染结果缺字段 {field}：\n{text}");
        }
        assert!(text.contains("你现在该做什么"));
    }

    #[test]
    fn method_not_found_points_at_the_real_name_source() {
        let err = remote(ErrorCode::MethodNotFound);
        let human = Human::of(&err);
        assert_eq!(human.name, "method_not_found");
        // 协议层错误：人该去看"请求怎么造的"，不是引擎状态
        assert_eq!(human.kind, Kind::Protocol);
        assert!(human.advice.contains("agentctl list"), "{}", human.advice);
        assert!(human.advice.contains("tools.call"), "{}", human.advice);
    }

    #[test]
    fn tool_not_visible_is_business_not_protocol() {
        let err = remote(ErrorCode::ToolNotVisible);
        let human = Human::of(&err);
        assert_eq!(human.name, "tool_not_visible");
        assert_eq!(human.kind, Kind::EngineBusiness);
        assert!(human.advice.contains("list"), "{}", human.advice);
        // 每个错误码都得有建议，且不能是空的
        for code in agenthost_protocol::ALL_ERRORS {
            assert!(!advice(&remote(code)).is_empty(), "{:?} 没有建议", code);
        }
    }

    #[test]
    fn local_errors_and_unknown_codes_keep_their_identity() {
        // 本地超时：code 复用了 timeout，但大类必须是 Local（排查方向不同）
        let mut err = remote(ErrorCode::Timeout);
        err.local = true;
        assert_eq!(kind(&err), Kind::Local);
        assert!(advice(&err).contains("--timeout-ms"), "{}", advice(&err));

        // 未知码：分类 Unknown，但 code 原样保留（不许被"最相近的已知码"顶替）
        let unknown = RpcError {
            code: 12345,
            message: "未来的错误码".to_string(),
            hint: None,
            data: None,
            local: false,
            needs_handshake: false,
        };
        let human = Human::of(&unknown);
        assert_eq!(human.kind, Kind::Unknown);
        assert_eq!(human.code, 12345);
        assert_eq!(human.name, "unknown_error");
        assert!(human.hint.contains("没给提示"));
    }

    #[test]
    fn exit_codes_match_the_four_way_contract() {
        // 引擎回的错（协议层/业务层都算）→ 1
        assert_eq!(exit_code(&remote(ErrorCode::MethodNotFound)), EXIT_ENGINE);
        assert_eq!(exit_code(&remote(ErrorCode::CapabilityDenied)), EXIT_ENGINE);
        // 本地连接类失败 → 2
        let mut timeout = remote(ErrorCode::Timeout);
        timeout.local = true;
        assert_eq!(exit_code(&timeout), EXIT_LINK);
        let mut closed = remote(ErrorCode::InvalidParams);
        closed.local = true;
        closed.message = "连接被关闭".to_string();
        // 本地 InvalidParams 是"批量超上限"——agentctl 自己拒绝 → 3
        assert_eq!(exit_code(&closed), EXIT_USAGE);
        // 未握手 → 2（这是连接阶段的问题）
        let mut handshake = remote(ErrorCode::CapabilityDenied);
        handshake.local = true;
        handshake.needs_handshake = true;
        assert_eq!(exit_code(&handshake), EXIT_LINK);
    }
}