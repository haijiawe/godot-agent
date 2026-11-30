//! MCP 请求分发：把 MCP 方法翻成引擎调用，再把结果翻回 MCP 形状。
//!
//! # 为什么这一层全部是同步的
//!
//! MCP 的 stdio 传输是"一行一条 JSON"，客户端一次只会问一件事
//! （真要并发就自己开多个进程）。同步实现不需要运行时、不需要 `Send` 传染，
//! 400 行能读完 —— 相比之下引 tokio 只为了把 3 个方法并发起来不划算。
//!
//! # 错误怎么分两类
//!
//! MCP 规约把"工具执行失败"与"协议用错"分得很清，我们照办：
//!
//! | 情况 | 回什么 | 为什么 |
//! |---|---|---|
//! | 未知工具名 / arguments 不是对象 / 缺 name | **JSON-RPC error `-32602`** | 这是调用方把协议用错了，不是工具执行失败 |
//! | 引擎回业务错误（工具不存在、能力不足、句柄过期、引擎内部错） | **result + `isError:true`** | 工具确实执行了并失败了，LLM 需要看到 `code`/`hint` 才能改下一步 |
//! | 连接断了且重连失败 | result + `isError:true` + `local:true` | 这是环境故障，但 MCP 侧仍要给出一个可读的结果 |
//!
//! 把业务错误塞进 `isError` 而不是 JSON-RPC error，是有意的：
//! JSON-RPC 层的 error 在很多 MCP 客户端里会被当成"服务器有 bug"直接弹给用户，
//! 而 LLM 拿不到 `hint`。`isError:true` 才是"工具做失败了，你看着办"。

use agenthost_client::json::Json;
use agenthost_client::RpcError;
// 错误码一律取生成物里的常量，不写字面量：
// 一是避免拼错（-32602 与 -32002 长得像、含义完全不同），
// 二是 specs/protocol.toml 改了码之后这里跟着变。
use agenthost_protocol::ErrorCode;

use crate::engine::EngineLike;
use crate::names::NameMap;
use crate::schema::{description, input_schema};
use crate::truncate::{fit, Truncation};

/// 我们支持的 MCP 协议版本，新→旧。客户端报的版本在表里就原样回，否则回最新的。
pub const SUPPORTED_PROTOCOL_VERSIONS: [&str; 3] = ["2025-06-18", "2025-03-26", "2024-11-05"];
/// 客户端没报版本、或报了不认识的版本时用的默认值。
pub const DEFAULT_PROTOCOL_VERSION: &str = "2024-11-05";

/// 一个已经转成 MCP 形状的工具。
#[derive(Debug, Clone)]
pub struct McpTool {
    pub dotted: String,
    pub mcp_name: String,
    pub description: String,
    pub input_schema: Json,
}

/// 构造参数。
#[derive(Debug, Clone)]
pub struct ServerConfig {
    pub server_name: String,
    pub server_version: String,
    pub max_result_chars: usize,
    /// 日志级别：0 = 只报错，1 = 关键事件，2 = 每条调用（调试）。
    pub log_level: u8,
    /// 引擎握手实际授予的能力位。resources/* 与事件过滤只看这里，
    /// 不看命令行"申请了什么"——申请被拒时不能假装有。
    pub capabilities: Vec<String>,
}

impl Default for ServerConfig {
    fn default() -> Self {
        ServerConfig {
            server_name: "agenthost-mcp".to_string(),
            server_version: env!("CARGO_PKG_VERSION").to_string(),
            // 与 specs/protocol.toml [mcp] max_result_chars 一致。
            max_result_chars: 200_000,
            log_level: 1,
            capabilities: Vec::new(),
        }
    }
}

/// MCP 服务端（与传输无关：stdio 只负责读行、写行）。
pub struct McpServer {
    engine: Box<dyn EngineLike>,
    names: NameMap,
    /// 已转好的工具清单；`None` = 还没拉过或已失效。
    cache: Option<Vec<McpTool>>,
    /// 上次拿到的 etag，用来让引擎短路（省一次全量 schema 传输）。
    etag: Option<String>,
    cfg: ServerConfig,
    /// 统计：给 `--stats` 与日志用。
    pub calls_total: u64,
    pub errors_total: u64,
    pub truncations_total: u64,
}

impl McpServer {
    pub fn new(engine: Box<dyn EngineLike>, cfg: ServerConfig) -> McpServer {
        McpServer {
            engine,
            names: NameMap::default(),
            cache: None,
            etag: None,
            cfg,
            calls_total: 0,
            errors_total: 0,
            truncations_total: 0,
        }
    }

    /// 引擎地址（日志用）。
    pub fn engine_label(&self) -> String {
        self.engine.label()
    }

    /// 处理一条 MCP 消息。返回 `None` = 这是通知，不该回包。
    pub fn handle(&mut self, msg: &Json) -> Option<Json> {
        // 批量：JSON-RPC 2.0 允许数组。逐条处理，只回有响应的那些。
        if let Json::Arr(items) = msg {
            let mut out: Vec<Json> = Vec::new();
            for item in items {
                if let Some(r) = self.handle_one(item) {
                    out.push(r);
                }
            }
            if out.is_empty() {
                return None; // 全是通知
            }
            return Some(Json::Arr(out));
        }
        self.handle_one(msg)
    }

    fn handle_one(&mut self, msg: &Json) -> Option<Json> {
        if !msg.is_object() {
            return Some(error_response(
                Json::Null,
                ErrorCode::InvalidRequest.wire_code(),
                "消息必须是 JSON 对象",
                Some("MCP 用 JSON-RPC 2.0：必须有 jsonrpc/method，请求还要有 id"),
            ));
        }
        let id = msg.get("id").cloned();
        let method = msg.get_str("method").unwrap_or("");

        // 没有 id = 通知（JSON-RPC 规定通知不回包）。
        let is_notification = id.is_none();

        if method.is_empty() {
            if is_notification {
                return None;
            }
            return Some(error_response(
                id.unwrap(),
                ErrorCode::InvalidRequest.wire_code(),
                "缺少 method",
                Some("每条请求必须带 method 字段"),
            ));
        }

        if self.cfg.log_level >= 2 {
            eprintln!("[agenthost-mcp] ← {method}");
        }

        let result = match method {
            "initialize" => self.m_initialize(msg),
            "notifications/initialized" | "notifications/cancelled" => {
                // 只是通知：把缓存留着，无需动作。
                if is_notification {
                    return None;
                }
                Ok(Json::object())
            }
            "ping" => Ok(Json::object()),
            "tools/list" => self.m_tools_list(msg),
            "tools/call" => self.m_tools_call(msg),
            "resources/list" => self.m_resources_list(msg),
            "resources/read" => self.m_resources_read(msg),
            other => Err(McpError::rpc(
                ErrorCode::MethodNotFound.wire_code(),
                format!("不认识的方法：{other}"),
                Some("MCP 侧支持 initialize / tools/list / tools/call / resources/list / resources/read / ping"),
            )),
        };

        match result {
            Ok(value) => {
                if is_notification {
                    None
                } else {
                    Some(ok_response(id.unwrap(), value))
                }
            }
            Err(e) => {
                self.errors_total += 1;
                if is_notification {
                    None
                } else {
                    Some(error_response(
                        id.unwrap(),
                        e.code,
                        &e.message,
                        e.hint.as_deref(),
                    ))
                }
            }
        }
    }

    // ---------------------------------------------------------------- initialize
    fn m_initialize(&mut self, msg: &Json) -> Result<Json, McpError> {
        let asked = msg
            .get("params")
            .and_then(|p| p.get_str("protocolVersion"))
            .unwrap_or("");
        let version = if SUPPORTED_PROTOCOL_VERSIONS.contains(&asked) {
            asked.to_string()
        } else {
            DEFAULT_PROTOCOL_VERSION.to_string()
        };

        let mut tools_cap = Json::object();
        // 我们不会在运行中增删工具（工具集由引擎的能力位决定，握手后固定），
        // 所以 listChanged = false：客户端不必为"清单变了"做处理。
        tools_cap.set("listChanged", Json::bool(false));

        let mut caps = Json::object();
        caps.set("tools", tools_cap);
        // resources 只读：列 res:// 文件 + 按 uri 读文本/二进制。
        // 不支持 subscribe（引擎事件走 notifications/message，不走 resources 订阅），
        // listChanged=false 与工具清单同理：能力位握手后固定。
        let mut resources_cap = Json::object();
        resources_cap.set("subscribe", Json::bool(false));
        resources_cap.set("listChanged", Json::bool(false));
        caps.set("resources", resources_cap);

        let mut info = Json::object();
        info.set("name", Json::string(self.cfg.server_name.clone()));
        info.set("version", Json::string(self.cfg.server_version.clone()));

        let mut result = Json::object();
        result.set("protocolVersion", Json::string(version.clone()));
        result.set("capabilities", caps);
        result.set("serverInfo", info);
        // 非标准附加信息：告诉调用方背后是哪个引擎。MCP 客户端会忽略未知字段。
        result.set(
            "instructions",
            Json::string(format!(
                "这些工具在 Godot 编辑器里真实执行（不是模拟）。引擎地址 {}。\
                 只读会话默认没有写能力；写工具需要引擎以 --agent-write 启动。",
                self.engine.label()
            )),
        );
        if self.cfg.log_level >= 1 {
            eprintln!("[agenthost-mcp] initialize: 客户端要 {asked:?} → 回 {version}");
        }
        Ok(result)
    }

    // ---------------------------------------------------------------- tools/list
    fn m_tools_list(&mut self, _msg: &Json) -> Result<Json, McpError> {
        self.ensure_tools()?;
        let cache = self.cache.as_ref().expect("ensure_tools 之后必有");
        let mut arr: Vec<Json> = Vec::with_capacity(cache.len());
        for t in cache {
            let mut item = Json::object();
            item.set("name", Json::string(t.mcp_name.clone()));
            item.set("description", Json::string(t.description.clone()));
            item.set("inputSchema", t.input_schema.clone());
            arr.push(item);
        }
        let mut result = Json::object();
        result.set("tools", Json::Arr(arr));
        Ok(result)
    }

    // ---------------------------------------------------------------- resources/*
    //
    // 只读。`resources/list` 走引擎的 `resource.list`（路径沙箱与类型识别都在
    // 引擎侧，MCP 不自己扫盘）；`resources/read` 走 `fs.read`（文本/二进制分流
    // 也由引擎做）。MCP 的 uri 用 `godot://res/...`，不把 `res://` 直接当 scheme
    // ——MCP 客户端会把未知 scheme 当普通 URI 透传，不会去猜引擎的虚拟路径。

    fn has_cap(&self, name: &str) -> bool {
        self.cfg.capabilities.iter().any(|c| c == name)
    }

    /// 调用一个引擎工具并取出 `result` 字段；业务失败转成 MCP 层错误。
    fn engine_result(&mut self, tool: &str, args: &Json) -> Result<Json, McpError> {
        let env = self.engine.call(tool, args).map_err(McpError::engine)?;
        if env.get_bool("ok") == Some(false) {
            let msg = env
                .get("error")
                .and_then(|e| e.get_str("message"))
                .unwrap_or("引擎工具执行失败");
            return Err(McpError::rpc(
                ErrorCode::InternalError.wire_code(),
                format!("{tool} 执行失败：{msg}"),
                Some("引擎回了 ok=false；看引擎返回的 error/tool 字段"),
            ));
        }
        Ok(env.get("result").cloned().unwrap_or(Json::Null))
    }

    fn m_resources_list(&mut self, _msg: &Json) -> Result<Json, McpError> {
        let mut resources: Vec<Json> = Vec::new();
        if self.has_cap("resource.read") {
            let args = Json::obj([
                ("path", Json::string("res://")),
                ("recursive", Json::bool(true)),
                ("limit", Json::int(500)),
            ]);
            let body = self.engine_result("resource.list", &args)?;
            for entry in body.get_array("entries").into_iter().flatten() {
                let Some(path) = entry.get_str("path") else {
                    continue;
                };
                let Some(uri) = resource_uri(path) else {
                    continue;
                };
                let mut item = Json::object();
                item.set("uri", Json::string(uri));
                item.set(
                    "name",
                    Json::string(path.rsplit('/').next().unwrap_or(path).to_string()),
                );
                item.set("mimeType", Json::string(mime_type(path)));
                if let Some(ty) = entry.get_str("type") {
                    item.set("description", Json::string(format!("Godot 资源（{ty}）")));
                }
                resources.push(item);
            }
        }
        let mut result = Json::object();
        result.set("resources", Json::Arr(resources));
        Ok(result)
    }

    fn m_resources_read(&mut self, msg: &Json) -> Result<Json, McpError> {
        let uri = msg
            .get("params")
            .and_then(|p| p.get_str("uri"))
            .ok_or_else(|| {
                McpError::rpc(
                    ErrorCode::InvalidParams.wire_code(),
                    "resources/read 缺少 params.uri".into(),
                    Some("uri 形如 godot://res/icon.svg；先调 resources/list"),
                )
            })?;
        if !self.has_cap("fs.read") {
            return Err(McpError::rpc(
                ErrorCode::ToolNotVisible.wire_code(),
                "当前会话没有 fs.read 能力位".into(),
                Some("重新握手并申请 fs.read；resources/read 只读，不会改文件"),
            ));
        }
        let path = path_from_uri(uri).ok_or_else(|| {
            McpError::rpc(
                ErrorCode::InvalidParams.wire_code(),
                format!("不支持的资源 uri：{uri}"),
                Some("只接受 godot://res/<path> 与 godot://user/<path>"),
            )
        })?;

        let args = Json::obj([("path", Json::string(path.clone()))]);
        let body = self.engine_result("fs.read", &args)?;
        let encoding = body.get_str("encoding").unwrap_or("utf8");
        let content = body.get_str("content").unwrap_or("");
        let mut item = Json::object();
        item.set("uri", Json::string(uri.to_string()));
        item.set("mimeType", Json::string(mime_type(&path)));
        if encoding == "base64" {
            // MCP 的二进制内容放 blob（base64），不放 text；文本客户端不会去
            // 解码 text 里的 base64，那会把 PNG 当乱码显示。
            item.set("blob", Json::string(content.to_string()));
        } else {
            item.set("text", Json::string(content.to_string()));
        }
        let mut result = Json::object();
        result.set("contents", Json::Arr(vec![item]));
        Ok(result)
    }

    /// 确保工具清单已加载（带 etag 短路）。
    fn ensure_tools(&mut self) -> Result<(), McpError> {
        if self.cache.is_some() {
            return Ok(());
        }
        let etag = self.etag.clone();
        let page = self.engine.tools(etag.as_deref()).map_err(McpError::engine)?;

        let page = if page.unchanged {
            // 引擎说"和你手上的一样"，但我们手上没有（第一次跑 / 重连后清空了）。
            // 只能老实地再拉一次全量——这时候带 etag 反而会一直拿到 unchanged。
            if self.cache.is_some() {
                return Ok(());
            }
            if self.cfg.log_level >= 1 {
                eprintln!("[agenthost-mcp] 引擎回 unchanged 但本地无缓存，重新全量拉取");
            }
            self.engine.tools(None).map_err(McpError::engine)?
        } else {
            page
        };

        self.build_cache(page);
        Ok(())
    }

    fn build_cache(&mut self, page: crate::engine::ToolsPage) {
        let names: Vec<&str> = page.tools.iter().map(|t| t.name.as_str()).collect();
        self.names = NameMap::from_names(names);
        if !self.names.collisions().is_empty() {
            // 撞名不致命（已加后缀），但一定要吼一声：这说明有人在 spec 里
            // 加了会撞的下划线名字，应该改工具名而不是依赖后缀。
            eprintln!(
                "[agenthost-mcp] 警告：{} 个工具名转 MCP 名时撞名，已加后缀：{:?}",
                self.names.collisions().len(),
                self.names.collisions()
            );
        }
        let tools: Vec<McpTool> = page
            .tools
            .iter()
            .map(|raw| McpTool {
                dotted: raw.name.clone(),
                mcp_name: self
                    .names
                    .mcp_name(&raw.name)
                    .map(str::to_string)
                    .unwrap_or_else(|| crate::names::to_mcp(&raw.name)),
                description: description(raw),
                input_schema: input_schema(raw),
            })
            .collect();
        if self.cfg.log_level >= 1 {
            eprintln!(
                "[agenthost-mcp] 工具清单：{} 个（etag {}）",
                tools.len(),
                page.etag.as_deref().unwrap_or("-")
            );
        }
        self.etag = page.etag;
        self.cache = Some(tools);
    }

    // ---------------------------------------------------------------- tools/call
    fn m_tools_call(&mut self, msg: &Json) -> Result<Json, McpError> {
        let params = msg.get("params").ok_or_else(|| {
            McpError::rpc(ErrorCode::InvalidParams.wire_code(), "tools/call 缺少 params".into(), None)
        })?;
        let mcp_name = params.get_str("name").ok_or_else(|| {
            McpError::rpc(
                ErrorCode::InvalidParams.wire_code(),
                "tools/call 的 params.name 缺失或不是字符串".into(),
                Some("先用 tools/list 拿可用的工具名"),
            )
        })?;

        // arguments 缺省当空对象；给了但不是对象就是调用方错了。
        let args = match params.get("arguments") {
            None => Json::object(),
            Some(v) if v.is_null() => Json::object(),
            Some(v) if v.is_object() => v.clone(),
            Some(_) => {
                return Err(McpError::rpc(
                    ErrorCode::InvalidParams.wire_code(),
                    "tools/call 的 arguments 必须是对象".into(),
                    Some("每个参数按名字放进 arguments，例如 {\"depth\": 2}"),
                ));
            }
        };

        // 名字映射要先有清单（否则不知道 mcp 名对应谁）。
        self.ensure_tools()?;
        let dotted = match self.names.dotted_name(mcp_name) {
            Some(d) => d.to_string(),
            None => {
                // 最常见的错法是拿引擎的点分名直接调 MCP（`scene.tree.get`）。
                // 这时给出"你可能想用 scene_tree_get"比只说"未知工具"有用得多，
                // 而且不必多一次往返去查 tools/list。
                let snake = crate::names::to_mcp(mcp_name);
                let hint = if snake != mcp_name {
                    format!("MCP 工具名用下划线而不是点号：也许你想用 {snake}；也可调 tools/list 看全部可用工具")
                } else {
                    "调 tools/list 看当前会话可见的工具（受能力位限制）".to_string()
                };
                return Err(McpError::rpc(
                    ErrorCode::InvalidParams.wire_code(),
                    format!("未知工具：{mcp_name}"),
                    Some(&hint),
                ));
            }
        };

        self.calls_total += 1;
        match self.engine.call(&dotted, &args) {
            Ok(envelope) => Ok(self.tool_result(envelope)),
            Err(err) => {
                // 业务错误：仍然是一个"成功返回的结果"，只是 isError=true。
                self.errors_total += 1;
                Ok(self.tool_error_result(&dotted, &err))
            }
        }
    }

    /// 正常结果：整个 `tools.call` 信封原样放进文本（含 ok/result/undo_seq/ms）。
    fn tool_result(&mut self, envelope: Json) -> Json {
        let mut text = envelope;
        let tr: Truncation = fit(&mut text, self.cfg.max_result_chars);
        if tr.changed {
            self.truncations_total += 1;
            eprintln!("[agenthost-mcp] 结果截断：{}", tr.summary());
        }
        let mut content_item = Json::object();
        content_item.set("type", Json::string("text"));
        content_item.set("text", Json::string(text.stringify()));
        let mut result = Json::object();
        result.set("content", Json::Arr(vec![content_item]));
        result
    }

    /// 失败结果：`isError:true`，文本里保留 code/name/message/hint/data。
    ///
    /// `hint` 一定要留：那是"下一步该怎么办"的唯一线索，丢了 LLM 只能瞎试。
    fn tool_error_result(&mut self, dotted: &str, err: &RpcError) -> Json {
        let mut e = Json::object();
        e.set("code", Json::int(err.code as i64));
        e.set("name", Json::string(err.name()));
        e.set("message", Json::string(err.message.clone()));
        if let Some(h) = &err.hint {
            e.set("hint", Json::string(h.clone()));
        }
        if let Some(d) = &err.data {
            e.set("data", d.clone());
        }
        e.set("retry", Json::string(err.retry()));
        e.set("retryable", Json::bool(err.is_retryable()));
        if err.local {
            e.set("local", Json::bool(true));
        }

        let mut payload = Json::object();
        payload.set("ok", Json::bool(false));
        payload.set("tool", Json::string(dotted));
        payload.set("error", e);

        let mut content_item = Json::object();
        content_item.set("type", Json::string("text"));
        content_item.set("text", Json::string(payload.stringify()));

        let mut result = Json::object();
        result.set("content", Json::Arr(vec![content_item]));
        result.set("isError", Json::bool(true));
        result
    }
}

// ===========================================================================
// resources 的 URI 编解码
// ===========================================================================

/// `res://a/b c.png` → `godot://res/a/b%20c.png`。
fn resource_uri(path: &str) -> Option<String> {
    let (scheme, rest) = if let Some(r) = path.strip_prefix("res://") {
        ("res", r)
    } else {
        ("user", path.strip_prefix("user://")?)
    };
    Some(format!("godot://{scheme}/{}", percent_encode(rest)))
}

/// URI → 引擎路径。只接受 `godot://res/` / `godot://user/`，拒绝穿越。
fn path_from_uri(uri: &str) -> Option<String> {
    let (prefix, scheme) = if let Some(r) = uri.strip_prefix("godot://res/") {
        (r, "res://")
    } else {
        (uri.strip_prefix("godot://user/")?, "user://")
    };
    let decoded = percent_decode(prefix)?;
    if decoded.contains("..")
        || decoded.contains('\\')
        || decoded.contains('\0')
        || decoded.starts_with('/')
    {
        return None;
    }
    Some(format!("{scheme}{decoded}"))
}

fn percent_encode(s: &str) -> String {
    let mut out = String::with_capacity(s.len());
    for b in s.bytes() {
        if b.is_ascii_alphanumeric() || matches!(b, b'-' | b'_' | b'.' | b'~' | b'/') {
            out.push(b as char);
        } else {
            out.push_str(&format!("%{b:02X}"));
        }
    }
    out
}

fn percent_decode(s: &str) -> Option<String> {
    let bytes = s.as_bytes();
    let mut out: Vec<u8> = Vec::with_capacity(bytes.len());
    let mut i = 0;
    while i < bytes.len() {
        if bytes[i] == b'%' {
            if i + 2 >= bytes.len() {
                return None;
            }
            let hi = (bytes[i + 1] as char).to_digit(16)?;
            let lo = (bytes[i + 2] as char).to_digit(16)?;
            out.push((hi * 16 + lo) as u8);
            i += 3;
        } else {
            out.push(bytes[i]);
            i += 1;
        }
    }
    String::from_utf8(out).ok()
}

fn mime_type(path: &str) -> &'static str {
    let ext = path.rsplit('.').next().unwrap_or("").to_ascii_lowercase();
    match ext.as_str() {
        "png" => "image/png",
        "jpg" | "jpeg" => "image/jpeg",
        "webp" => "image/webp",
        "svg" => "image/svg+xml",
        "json" => "application/json",
        "tres" | "tscn" | "gd" | "cfg" | "toml" | "txt" | "md" => "text/plain",
        "wav" => "audio/wav",
        "ogg" => "audio/ogg",
        "mp3" => "audio/mpeg",
        _ => "application/octet-stream",
    }
}

// ===========================================================================
// 信封工具函数
// ===========================================================================

fn ok_response(id: Json, result: Json) -> Json {
    let mut out = Json::object();
    out.set("jsonrpc", Json::string("2.0"));
    out.set("id", id);
    out.set("result", result);
    out
}

fn error_response(id: Json, code: i32, message: &str, hint: Option<&str>) -> Json {
    let mut error = Json::object();
    error.set("code", Json::int(code as i64));
    error.set("message", Json::string(message));
    if let Some(h) = hint {
        let mut data = Json::object();
        data.set("hint", Json::string(h));
        error.set("data", data);
    }
    let mut out = Json::object();
    out.set("jsonrpc", Json::string("2.0"));
    out.set("id", id);
    out.set("error", error);
    out
}

/// 分发层自己的错误（还没走到引擎的那一类）。
#[derive(Debug, Clone)]
pub struct McpError {
    pub code: i32,
    pub message: String,
    pub hint: Option<String>,
}

impl McpError {
    pub fn rpc(code: i32, message: String, hint: Option<&str>) -> McpError {
        McpError {
            code,
            message,
            hint: hint.map(str::to_string),
        }
    }

    /// 引擎错误在**工具执行路径**上不会走到这里（那里转成 isError）；
    /// 只有 `tools/list` 这种"拿清单失败"才会，因为它不是工具执行。
    pub fn engine(err: RpcError) -> McpError {
        // 业务码区间取生成物里的真值，而不是硬写 32000/32099：
        // 边界来自 specs/protocol.toml，改了 spec 这里跟着改。
        let business_lo = ErrorCode::Conflict.wire_code(); // -32014，当前最负的业务码
        let business_hi = ErrorCode::Timeout.wire_code(); // -32001，当前最大的业务码
        McpError {
            // 引擎侧错误码原样透传：MCP 客户端可能认识 ToolNotVisible 这类自定义码，
            // 就算不认识，code 在 message 里也是排查线索。
            code: if err.code >= business_lo && err.code <= business_hi {
                err.code
            } else {
                ErrorCode::InternalError.wire_code()
            },
            message: format!("{}（引擎码 {}）", err.message, err.code),
            hint: err.hint,
        }
    }
}

impl std::fmt::Display for McpError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(f, "[{}] {}", self.code, self.message)?;
        if let Some(h) = &self.hint {
            write!(f, "（提示：{h}）")?;
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::engine::{RawParam, RawTool, ToolsPage};

    // ---------------------------------------------------------------- 假引擎

    struct FakeEngine {
        tools: Vec<RawTool>,
        /// 收到的调用：(点分名, 参数)
        pub calls: Vec<(String, Json)>,
        /// 下次 call 返回的错误（若有）。
        next_error: Option<RpcError>,
        /// 是否已经在第一次 tools() 之后回 unchanged。
        etag_served: bool,
    }

    impl FakeEngine {
        fn new() -> FakeEngine {
            FakeEngine {
                tools: vec![
                    RawTool {
                        name: "scene.tree.get".into(),
                        summary: "读场景树".into(),
                        capability: "scene.read".into(),
                        tier: "T1".into(),
                        params: vec![RawParam {
                            name: "depth".into(),
                            ty: "int".into(),
                            required: false,
                            description: "深度".into(),
                            values: vec![],
                            default_json: Some(Json::int(2)),
                            clamp: false,
                            min: Some(0),
                            max: Some(8),
                        }],
                    },
                    RawTool {
                        name: "editor.undo".into(),
                        summary: "撤销".into(),
                        capability: "editor.undo".into(),
                        tier: "T1".into(),
                        params: vec![],
                    },
                ],
                calls: Vec::new(),
                next_error: None,
                etag_served: false,
            }
        }
    }

    impl EngineLike for FakeEngine {
        fn tools(&mut self, etag: Option<&str>) -> Result<ToolsPage, RpcError> {
            if etag.is_some() && !self.etag_served {
                // 第一次带 etag 就回 unchanged（模拟"缓存命中"的路径）
                self.etag_served = true;
                return Ok(ToolsPage {
                    etag: etag.map(str::to_string),
                    unchanged: true,
                    tools: vec![],
                });
            }
            Ok(ToolsPage {
                etag: Some("t1-fake".into()),
                unchanged: false,
                tools: self.tools.clone(),
            })
        }

        fn call(&mut self, dotted: &str, args: &Json) -> Result<Json, RpcError> {
            self.calls.push((dotted.to_string(), args.clone()));
            if let Some(e) = self.next_error.take() {
                return Err(e);
            }
            let mut inner = Json::object();
            inner.set("ok", Json::bool(true));
            inner.set("echo_depth", args.get("depth").cloned().unwrap_or(Json::Null));
            let mut env = Json::object();
            env.set("ok", Json::bool(true));
            env.set("result", inner);
            env.set("undo_seq", Json::Null);
            env.set("ms", Json::int(3));
            Ok(env)
        }

        fn label(&self) -> String {
            "fake-engine".to_string()
        }
    }

    fn server() -> McpServer {
        McpServer::new(
            Box::new(FakeEngine::new()),
            ServerConfig {
                log_level: 0,
                ..Default::default()
            },
        )
    }

    /// resources 专用假引擎：不碰 WebSocket，只回 resource.list / fs.read。
    struct ResourceEngine;

    impl EngineLike for ResourceEngine {
        fn tools(&mut self, _etag: Option<&str>) -> Result<ToolsPage, RpcError> {
            Ok(ToolsPage::default())
        }

        fn call(&mut self, dotted: &str, args: &Json) -> Result<Json, RpcError> {
            let mut result = Json::object();
            match dotted {
                "resource.list" => {
                    let mut a = Json::object();
                    a.set("path", Json::string("res://art/a b.png"));
                    a.set("type", Json::string("Texture2D"));
                    let mut b = Json::object();
                    b.set("path", Json::string("res://notes.txt"));
                    b.set("type", Json::string("TextFile"));
                    result.set("entries", Json::Arr(vec![a, b]));
                    result.set("count", Json::int(2));
                }
                "fs.read" => {
                    let path = args.get_str("path").unwrap_or("");
                    if path.ends_with(".png") {
                        result.set("content", Json::string("iVBORw0KGgo="));
                        result.set("encoding", Json::string("base64"));
                    } else {
                        result.set("content", Json::string("hello resources"));
                        result.set("encoding", Json::string("utf8"));
                    }
                }
                other => {
                    return Err(RpcError {
                        code: ErrorCode::MethodNotFound.wire_code(),
                        message: format!("假引擎不认识 {other}"),
                        hint: None,
                        data: None,
                        local: false,
                        needs_handshake: false,
                    })
                }
            }
            let mut env = Json::object();
            env.set("ok", Json::bool(true));
            env.set("result", result);
            Ok(env)
        }

        fn label(&self) -> String {
            "resource-fake".into()
        }
    }

    fn resource_server(caps: &[&str]) -> McpServer {
        McpServer::new(
            Box::new(ResourceEngine),
            ServerConfig {
                log_level: 0,
                capabilities: caps.iter().map(|s| s.to_string()).collect(),
                ..Default::default()
            },
        )
    }

    fn req(id: i64, method: &str, params: Json) -> Json {
        let mut m = Json::object();
        m.set("jsonrpc", Json::string("2.0"));
        m.set("id", Json::int(id));
        m.set("method", Json::string(method));
        m.set("params", params);
        m
    }

    // ---------------------------------------------------------------- 用例

    #[test]
    fn initialize_reports_capabilities_and_echoes_known_version() {
        let mut s = server();
        let mut p = Json::object();
        p.set("protocolVersion", Json::string("2024-11-05"));
        let out = s.handle(&req(1, "initialize", p)).unwrap();
        let r = out.get("result").unwrap();
        assert_eq!(r.get_str("protocolVersion"), Some("2024-11-05"));
        assert_eq!(
            r.get("capabilities").unwrap().get("tools").unwrap().get_bool("listChanged"),
            Some(false)
        );
        assert_eq!(
            r.get("serverInfo").unwrap().get_str("name"),
            Some("agenthost-mcp")
        );
        assert_eq!(out.get("jsonrpc").unwrap().as_str(), Some("2.0"));
        assert_eq!(out.get_i64("id"), Some(1));
    }

    #[test]
    fn initialize_falls_back_for_unknown_version() {
        let mut s = server();
        let mut p = Json::object();
        p.set("protocolVersion", Json::string("1999-01-01"));
        let out = s.handle(&req(1, "initialize", p)).unwrap();
        assert_eq!(
            out.get("result").unwrap().get_str("protocolVersion"),
            Some(DEFAULT_PROTOCOL_VERSION)
        );
    }

    #[test]
    fn notification_gets_no_reply() {
        let mut s = server();
        let mut m = Json::object();
        m.set("jsonrpc", Json::string("2.0"));
        m.set("method", Json::string("notifications/initialized"));
        assert!(s.handle(&m).is_none(), "通知不该回包");
    }

    #[test]
    fn tools_list_converts_names_and_schemas() {
        let mut s = server();
        let out = s.handle(&req(2, "tools/list", Json::object())).unwrap();
        let tools = out.get("result").unwrap().get_array("tools").unwrap();
        assert_eq!(tools.len(), 2);
        let names: Vec<&str> = tools.iter().filter_map(|t| t.get_str("name")).collect();
        assert!(names.contains(&"scene_tree_get"), "实际：{names:?}");
        assert!(names.contains(&"editor_undo"));

        let tree = tools.iter().find(|t| t.get_str("name") == Some("scene_tree_get")).unwrap();
        assert!(tree.get_str("description").unwrap().contains("[tier: T1]"));
        let schema = tree.get("inputSchema").unwrap();
        assert_eq!(schema.get_str("type"), Some("object"));
        let depth = schema.get("properties").unwrap().get("depth").unwrap();
        assert_eq!(depth.get_str("type"), Some("integer"));
        assert_eq!(depth.get_i64("maximum"), Some(8));
    }

    #[test]
    fn tools_call_maps_name_and_passes_arguments() {
        let mut s = server();
        let mut args = Json::object();
        args.set("depth", Json::int(3));
        let mut p = Json::object();
        p.set("name", Json::string("scene_tree_get"));
        p.set("arguments", args);
        let out = s.handle(&req(3, "tools/call", p)).unwrap();
        let r = out.get("result").unwrap();
        assert!(r.get("isError").is_none(), "不该是错误结果：{}", r.stringify());

        let text = r.get_array("content").unwrap()[0].get_str("text").unwrap();
        let parsed = Json::parse(text).unwrap();
        assert_eq!(parsed.get_bool("ok"), Some(true));
        assert_eq!(parsed.get("result").unwrap().get_i64("echo_depth"), Some(3));
    }

    #[test]
    fn unknown_tool_is_invalid_params_not_is_error() {
        let mut s = server();
        let mut p = Json::object();
        p.set("name", Json::string("nope.nope"));
        p.set("arguments", Json::object());
        let out = s.handle(&req(4, "tools/call", p)).unwrap();
        let err = out.get("error").expect("未知工具应回 JSON-RPC error");
        assert_eq!(err.get_i64("code"), Some(-32602)); // allow-error-literal: 测试断言
        // message 里是调用方给的名字（原样回显，便于对照）；
        // 下划线形式（正确的 MCP 名）放在 hint 里，那才是"下一步怎么做"。
        assert!(
            err.get_str("message").unwrap().contains("nope.nope"),
            "message 应原样回显调用方给的名字"
        );
        let hint = err
            .get("data")
            .and_then(|d| d.get_str("hint"))
            .expect("hint 应放在 error.data.hint（JSON-RPC 2.0 不允许 error 里有非标准顶层字段）");
        assert!(hint.contains("nope_nope"), "hint 应给出正确写法：{hint}");
    }

    #[test]
    fn arguments_must_be_object() {
        let mut s = server();
        let mut p = Json::object();
        p.set("name", Json::string("scene_tree_get"));
        p.set("arguments", Json::string("不是对象"));
        let out = s.handle(&req(5, "tools/call", p)).unwrap();
        assert_eq!(out.get("error").unwrap().get_i64("code"), Some(-32602)); // allow-error-literal: 测试断言
    }

    #[test]
    fn missing_arguments_means_empty_object() {
        let mut s = server();
        let mut p = Json::object();
        p.set("name", Json::string("editor_undo"));
        let out = s.handle(&req(6, "tools/call", p)).unwrap();
        let r = out.get("result").unwrap();
        assert!(r.get("isError").is_none());
    }

    #[test]
    fn engine_business_error_becomes_is_error_with_hint() {
        let mut engine = FakeEngine::new();
        engine.next_error = Some(RpcError {
            code: -32005, // allow-error-literal: 测试断言
            message: "工具对当前会话不可见".into(),
            hint: Some("用 tools/list 看看可见的工具".into()),
            data: None,
            local: false,
            needs_handshake: false,
        });
        let mut s = McpServer::new(
            Box::new(engine),
            ServerConfig {
                log_level: 0,
                ..Default::default()
            },
        );
        // 先拉清单，否则会被 ensure_tools 拦住
        s.handle(&req(1, "tools/list", Json::object()));

        let mut p = Json::object();
        p.set("name", Json::string("scene_tree_get"));
        p.set("arguments", Json::object());
        let out = s.handle(&req(7, "tools/call", p)).unwrap();
        let r = out.get("result").unwrap();
        assert_eq!(r.get_bool("isError"), Some(true));
        let text = r.get_array("content").unwrap()[0].get_str("text").unwrap();
        let parsed = Json::parse(text).unwrap();
        let err = parsed.get("error").unwrap();
        assert_eq!(err.get_i64("code"), Some(-32005)); // allow-error-literal: 测试断言
        assert!(
            err.get_str("hint").unwrap().contains("tools/list"),
            "hint 必须保留"
        );
        // 不可重试的错误必须标成 retryable:false，否则 LLM 会死循环重试
        assert_eq!(err.get_bool("retryable"), Some(false));
    }

    #[test]
    fn unknown_method_is_method_not_found() {
        let mut s = server();
        let out = s.handle(&req(8, "prompts/list", Json::object())).unwrap();
        assert_eq!(out.get("error").unwrap().get_i64("code"), Some(-32601)); // allow-error-literal: 测试断言
    }

    #[test]
    fn batch_returns_array_of_responses() {
        let mut s = server();
        let a = req(1, "ping", Json::object());
        let mut b = Json::object();
        b.set("jsonrpc", Json::string("2.0"));
        b.set("method", Json::string("notifications/initialized"));
        let out = s.handle(&Json::Arr(vec![a, b])).unwrap();
        let arr = out.as_array().expect("批量应回数组");
        assert_eq!(arr.len(), 1, "通知不占位，实际：{out}");
        assert_eq!(arr[0].get_i64("id"), Some(1));
    }

    #[test]
    fn unchanged_etag_without_cache_refetches() {
        // FakeEngine 第一次带 etag 会回 unchanged；本地没缓存时必须重新全量拉，
        // 否则 tools/list 会永远空着。
        let mut s = server();
        s.etag = Some("t1-fake".into());
        let out = s.handle(&req(9, "tools/list", Json::object())).unwrap();
        let tools = out.get("result").unwrap().get_array("tools").unwrap();
        assert_eq!(tools.len(), 2, "应回退成全量拉取");
    }

    #[test]
    fn big_result_is_truncated_in_place() {
        struct BigEngine;
        impl EngineLike for BigEngine {
            fn tools(&mut self, _etag: Option<&str>) -> Result<ToolsPage, RpcError> {
                Ok(ToolsPage::default())
            }
            fn call(&mut self, _n: &str, _a: &Json) -> Result<Json, RpcError> {
                let mut env = Json::object();
                env.set("ok", Json::bool(true));
                env.set("result", Json::string("y".repeat(50_000)));
                Ok(env)
            }
            fn label(&self) -> String {
                "big".into()
            }
        }
        let mut s = McpServer::new(
            Box::new(BigEngine),
            ServerConfig {
                max_result_chars: 1_000,
                log_level: 0,
                ..Default::default()
            },
        );
        let mut p = Json::object();
        p.set("name", Json::string("anything"));
        p.set("arguments", Json::object());
        // BigEngine 没有工具，所以直接用内部路径：先塞个缓存绕过名字检查
        let mut item = McpTool {
            dotted: "anything".into(),
            mcp_name: "anything".into(),
            description: "x".into(),
            input_schema: Json::object(),
        };
        item.dotted = "anything".into();
        s.cache = Some(vec![item]);
        s.names = NameMap::from_names(["anything"]);

        let out = s.handle(&req(10, "tools/call", p)).unwrap();
        let text = out
            .get("result")
            .unwrap()
            .get_array("content")
            .unwrap()[0]
            .get_str("text")
            .unwrap();
        assert!(text.chars().count() <= 1_000, "实际 {} 字符", text.chars().count());
        let parsed = Json::parse(text).unwrap();
        assert_eq!(parsed.get_bool("truncated_by_mcp"), Some(true));
        assert_eq!(s.truncations_total, 1);
    }

    #[test]
    fn resources_list_maps_res_paths_to_godot_uris() {
        let mut s = resource_server(&["resource.read"]);
        let out = s.handle(&req(11, "resources/list", Json::object())).unwrap();
        let arr = out
            .get("result")
            .unwrap()
            .get_array("resources")
            .unwrap();
        assert_eq!(arr.len(), 2);
        assert_eq!(arr[0].get_str("uri"), Some("godot://res/art/a%20b.png"));
        assert_eq!(arr[0].get_str("name"), Some("a b.png"));
        assert_eq!(arr[0].get_str("mimeType"), Some("image/png"));
        assert_eq!(arr[1].get_str("uri"), Some("godot://res/notes.txt"));
    }

    #[test]
    fn resources_read_returns_text_and_blob() {
        let mut s = resource_server(&["fs.read"]);

        let mut p = Json::object();
        p.set("uri", Json::string("godot://res/notes.txt"));
        let out = s.handle(&req(12, "resources/read", p)).unwrap();
        let item = &out.get("result").unwrap().get_array("contents").unwrap()[0];
        assert_eq!(item.get_str("text"), Some("hello resources"));
        assert!(item.get("blob").is_none());

        let mut p = Json::object();
        p.set("uri", Json::string("godot://res/art/a%20b.png"));
        let out = s.handle(&req(13, "resources/read", p)).unwrap();
        let item = &out.get("result").unwrap().get_array("contents").unwrap()[0];
        assert_eq!(item.get_str("blob"), Some("iVBORw0KGgo="));
        assert!(item.get("text").is_none());
    }

    #[test]
    fn resources_are_empty_without_capability_and_read_is_denied() {
        let mut s = resource_server(&[]);
        let out = s.handle(&req(14, "resources/list", Json::object())).unwrap();
        assert_eq!(
            out.get("result")
                .unwrap()
                .get_array("resources")
                .unwrap()
                .len(),
            0
        );

        let mut p = Json::object();
        p.set("uri", Json::string("godot://res/notes.txt"));
        let out = s.handle(&req(15, "resources/read", p)).unwrap();
        assert_eq!(
            out.get("error").unwrap().get_i64("code"),
            Some(ErrorCode::ToolNotVisible.wire_code() as i64)
        );
    }

    #[test]
    fn resources_uri_rejects_traversal() {
        let mut s = resource_server(&["fs.read"]);
        for uri in [
            "godot://res/../secret",
            "godot://res/%2e%2e/secret",
            "godot://res/a%5c..%5cb",
            "file:///etc/passwd",
        ] {
            let mut p = Json::object();
            p.set("uri", Json::string(uri));
            let out = s.handle(&req(16, "resources/read", p)).unwrap();
            assert!(
                out.get("error").is_some(),
                "uri {uri} 应被拒绝，实际 {}",
                out.stringify()
            );
        }
    }

    #[test]
    fn initialize_advertises_resources_capability() {
        let mut s = server();
        let out = s.handle(&req(17, "initialize", Json::object())).unwrap();
        let resources = out
            .get("result")
            .unwrap()
            .get("capabilities")
            .unwrap()
            .get("resources")
            .expect("initialize 应声明 resources 能力");
        assert_eq!(resources.get_bool("subscribe"), Some(false));
    }

    #[test]
    fn errors_total_counts_both_kinds() {
        let mut s = server();
        s.handle(&req(1, "nope", Json::object()));
        assert_eq!(s.errors_total, 1);
    }
}
