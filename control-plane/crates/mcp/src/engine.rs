//! 引擎侧访问：`EngineLike` 抽象 + 基于 `agenthost-client` 的真实实现。
//!
//! 为什么要有 `EngineLike`：MCP 适配层的逻辑（名字映射、schema 拼装、截断、
//! 错误映射）全都应该能在**没有引擎**的情况下测。所以这里把"引擎能做的三件事"
//! 抽成 trait，真实实现走 WebSocket，测试实现直接回 JSON。
//!
//! 这里只暴露三件事，多一件都不给：`tools()`、`call()`、`label()`。
//! 引擎有 10 个方法和 9 个事件，但 MCP 只需要这两类调用；
//! 把整个 `Client` 泄给上层的结果是"适配层里出现了 transport 细节"。

use std::sync::{Arc, Mutex};
use std::time::Duration;

use agenthost_client::json::Json;
use agenthost_client::{Client, ClientError, HelloParams, ReconnectPolicy, RpcError};
use agenthost_protocol::{METHOD_TOOLS_CALL, METHOD_TOOLS_LIST};

/// 引擎返回的一个参数（`tools.list {detail:"params"}` 的 `params` 元素）。
#[derive(Debug, Clone)]
pub struct RawParam {
    pub name: String,
    /// spec 里的类型名：`string`/`int`/`float`/`bool`/`array`/`object`/`handle`/`path`/`enum`。
    pub ty: String,
    pub required: bool,
    pub description: String,
    /// 仅 enum 有：允许值。
    pub values: Vec<String>,
    /// 默认值（原始 JSON，保留类型）。
    pub default_json: Option<Json>,
    /// 仅"越界不报错而是夹取"的参数为 true（目前只有 limit）。
    pub clamp: bool,
    pub min: Option<i64>,
    pub max: Option<i64>,
}

/// 引擎返回的一个工具。
#[derive(Debug, Clone)]
pub struct RawTool {
    pub name: String,
    pub summary: String,
    pub capability: String,
    pub tier: String,
    pub params: Vec<RawParam>,
}

/// `tools.list` 的一页。
#[derive(Debug, Clone, Default)]
pub struct ToolsPage {
    pub etag: Option<String>,
    /// 服务端说"你带的 etag 就是最新的，别拉了"。
    pub unchanged: bool,
    pub tools: Vec<RawTool>,
}

/// 引擎能做的三件事。
pub trait EngineLike: Send {
    /// 拉工具清单；`etag` 命中时引擎回 `unchanged: true`（省一次全量传输）。
    fn tools(&mut self, etag: Option<&str>) -> Result<ToolsPage, RpcError>;
    /// 按点分名调用工具，返回引擎的完整 `tools.call` 结果信封。
    fn call(&mut self, dotted_name: &str, args: &Json) -> Result<Json, RpcError>;
    /// 日志里用的标识（例如 `127.0.0.1:4141`）。
    fn label(&self) -> String;
}

// ===========================================================================
// 解析：引擎 JSON → RawTool
// ===========================================================================

fn parse_param(v: &Json) -> Option<RawParam> {
    let name = v.get_str("name")?.to_string();
    Some(RawParam {
        name,
        ty: v.get_str("type").unwrap_or("string").to_string(),
        required: v.get_bool("required").unwrap_or(false),
        description: v.get_str("description").unwrap_or("").to_string(),
        values: v
            .get_array("values")
            .map(|a| {
                a.iter()
                    .filter_map(|x| x.as_str().map(str::to_string))
                    .collect()
            })
            .unwrap_or_default(),
        default_json: v.get("default").filter(|d| !d.is_null()).cloned(),
        // 契约：clamp 只出现 true，不写 false（见 docs/05 §4）。
        clamp: v.get_bool("clamp").unwrap_or(false),
        min: v.get_i64("min"),
        max: v.get_i64("max"),
    })
}

fn parse_tool(v: &Json) -> Option<RawTool> {
    let name = v.get_str("name")?.to_string();
    Some(RawTool {
        name,
        summary: v.get_str("summary").unwrap_or("").to_string(),
        capability: v.get_str("capability").unwrap_or("").to_string(),
        tier: v.get_str("tier").unwrap_or("").to_string(),
        params: v
            .get_array("params")
            .map(|a| a.iter().filter_map(parse_param).collect())
            .unwrap_or_default(),
    })
}

fn parse_page(v: &Json) -> ToolsPage {
    ToolsPage {
        etag: v.get_str("etag").map(str::to_string),
        unchanged: v.get_bool("unchanged").unwrap_or(false),
        tools: v
            .get_array("tools")
            .map(|a| a.iter().filter_map(parse_tool).collect())
            .unwrap_or_default(),
    }
}

// ===========================================================================
// 真实实现
// ===========================================================================

/// 通过 WebSocket 连真引擎。
pub struct ClientEngine {
    addr: String,
    hello: HelloParams,
    client: Client,
    /// 已经连续重连了几次（成功后清零，用于指数退避）。
    attempts: u32,
    max_reconnects: u32,
    policy: ReconnectPolicy,
}

impl ClientEngine {
    pub fn connect(addr: &str, hello: HelloParams) -> Result<ClientEngine, ClientError> {
        let client = Client::connect(addr, &hello)?;
        Ok(ClientEngine {
            addr: addr.to_string(),
            hello,
            client,
            attempts: 0,
            max_reconnects: 5,
            policy: ReconnectPolicy::default(),
        })
    }

    /// 为事件转发开**第二条**连接：工具调用与事件读取不能抢同一个
    /// `Client` 的读循环（一次 `tools.call` 会 pump 到响应对应为止，
    /// 这期间到达的事件只能先进 inbox）。SSE 服务端用独立连接订阅，
    /// 工具连接保持"一问一答"的干净语义。
    pub fn connect_event_client(&self, events: &[&str]) -> Result<Client, ClientError> {
        let mut client = Client::connect(&self.addr, &self.hello)?;
        client.subscribe(events).map_err(ClientError::Rpc)?;
        Ok(client)
    }

    /// 握手时拿到的能力位。SSE 侧用它决定转发哪些事件、是否暴露 resources。
    pub fn granted_capabilities(&self) -> Vec<String> {
        self.client
            .server()
            .map(|s| s.capabilities.clone())
            .unwrap_or_default()
    }

    /// 握手返回的引擎信息（版本、模式、工具数）。日志与 `initialize` 会用到。
    pub fn server_info(&self) -> Option<&agenthost_client::ServerInfo> {
        self.client.server()
    }

    /// 断线重连。仅在**本地判定**的连接类错误上调用。
    ///
    /// 最多 5 次，间隔按 `ReconnectPolicy`（250ms 起、×2、封顶 5s）。
    /// 每一次都写 stderr：stdout 是 MCP 协议通道，不能污染。
    fn reconnect(&mut self, method: &str) -> Result<(), RpcError> {
        let mut last: Option<RpcError> = None;
        for attempt in 0..self.max_reconnects {
            let delay = self.policy.delay_for(attempt);
            eprintln!(
                "[agenthost-mcp] 连接断了（{}），{delay:?} 后第 {}/{} 次重连…",
                self.addr,
                attempt + 1,
                self.max_reconnects
            );
            std::thread::sleep(delay.min(Duration::from_secs(5)));
            match Client::connect(&self.addr, &self.hello) {
                Ok(c) => {
                    self.client = c;
                    self.attempts = 0;
                    eprintln!("[agenthost-mcp] 重连成功");
                    return Ok(());
                }
                Err(e) => {
                    eprintln!("[agenthost-mcp] 重连失败：{e}");
                    last = Some(RpcError::local_closed(method, &e.to_string()));
                }
            }
        }
        Err(last.unwrap_or_else(|| RpcError::local_closed(method, "重连次数用尽")))
    }

    /// 跑一次引擎调用；遇到连接类错误就重连一次再试。
    ///
    /// 为什么不重试所有错误：`capability_denied` / `invalid_params` 这类
    /// 原样重发一万次也一样（见 client 的 `is_retryable`）。只重连"连接没了"。
    fn with_reconnect<F>(&mut self, method: &str, mut op: F) -> Result<Json, RpcError>
    where
        F: FnMut(&mut Client) -> Result<Json, RpcError>,
    {
        match op(&mut self.client) {
            Ok(v) => Ok(v),
            Err(err) if err.local => {
                self.reconnect(method)?;
                op(&mut self.client)
            }
            Err(err) => Err(err),
        }
    }
}

impl EngineLike for ClientEngine {
    fn tools(&mut self, etag: Option<&str>) -> Result<ToolsPage, RpcError> {
        let mut params = Json::object();
        params.set("detail", Json::string("params"));
        if let Some(e) = etag {
            params.set("etag", Json::string(e));
        }
        let result = self.with_reconnect(METHOD_TOOLS_LIST, |c| {
            c.call(METHOD_TOOLS_LIST, Some(&params))
        })?;
        Ok(parse_page(&result))
    }

    fn call(&mut self, dotted_name: &str, args: &Json) -> Result<Json, RpcError> {
        let mut params = Json::object();
        params.set("name", Json::string(dotted_name));
        // MCP 的 arguments 就是引擎的 args，一个对象。
        params.set("args", args.clone());
        self.with_reconnect(METHOD_TOOLS_CALL, |c| {
            c.call(METHOD_TOOLS_CALL, Some(&params))
        })
    }

    fn label(&self) -> String {
        self.addr.clone()
    }
}

/// 多线程共享的引擎句柄。
///
/// SSE 的每个会话需要一个 `McpServer`（名字表、etag、统计各自独立），
/// 但底层 WebSocket 只有一条——用一把锁把 `ClientEngine` 串起来。
/// 锁的粒度是"一次引擎调用"，不是整个会话；MCP 的 stdio 本来就是串行的，
/// 这里不会比它更慢。
#[derive(Clone)]
pub struct SharedEngine {
    inner: Arc<Mutex<ClientEngine>>,
}

impl SharedEngine {
    pub fn new(engine: ClientEngine) -> SharedEngine {
        SharedEngine {
            inner: Arc::new(Mutex::new(engine)),
        }
    }

    pub fn server_info(&self) -> Option<agenthost_client::ServerInfo> {
        self.inner
            .lock()
            .ok()
            .and_then(|e| e.client.server().cloned())
    }
}

impl EngineLike for SharedEngine {
    fn tools(&mut self, etag: Option<&str>) -> Result<ToolsPage, RpcError> {
        let mut guard = self
            .inner
            .lock()
            .map_err(|_| RpcError::local_closed("tools.list", "引擎锁被 poisoned"))?;
        guard.tools(etag)
    }

    fn call(&mut self, dotted_name: &str, args: &Json) -> Result<Json, RpcError> {
        let mut guard = self
            .inner
            .lock()
            .map_err(|_| RpcError::local_closed("tools.call", "引擎锁被 poisoned"))?;
        guard.call(dotted_name, args)
    }

    fn label(&self) -> String {
        self.inner
            .lock()
            .map(|e| e.label())
            .unwrap_or_else(|_| "<poisoned>".to_string())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_a_params_detail_page() {
        let text = r#"{
            "count": 1,
            "etag": "t1-abc",
            "tools": [{
                "name": "scene.tree.get",
                "summary": "读场景树",
                "capability": "scene.read",
                "tier": "T1",
                "undo": false, "dry_run": false, "async": false,
                "params": [
                    {"name":"root","type":"path","required":false,"description":"起点"},
                    {"name":"limit","type":"int","required":false,"description":"上限",
                     "default":500,"min":1,"max":5000,"clamp":true},
                    {"name":"detail","type":"enum","required":false,"description":"粒度",
                     "values":["names","full"]}
                ]
            }]
        }"#;
        let page = parse_page(&Json::parse(text).unwrap());
        assert_eq!(page.etag.as_deref(), Some("t1-abc"));
        assert!(!page.unchanged);
        assert_eq!(page.tools.len(), 1);

        let t = &page.tools[0];
        assert_eq!(t.name, "scene.tree.get");
        assert_eq!(t.tier, "T1");
        assert_eq!(t.params.len(), 3);

        let limit = &t.params[1];
        assert_eq!(limit.ty, "int");
        assert!(limit.clamp, "clamp 必须被读出来");
        assert_eq!(limit.max, Some(5000));
        assert_eq!(limit.default_json.as_ref().and_then(Json::as_i64), Some(500));

        let detail = &t.params[2];
        assert_eq!(detail.values, vec!["names", "full"]);
        assert!(!detail.clamp, "没写 clamp 就是 false");
    }

    #[test]
    fn parses_unchanged_page() {
        let page = parse_page(&Json::parse(r#"{"unchanged":true,"etag":"t1-abc"}"#).unwrap());
        assert!(page.unchanged);
        assert!(page.tools.is_empty());
        assert_eq!(page.etag.as_deref(), Some("t1-abc"));
    }

    #[test]
    fn tolerates_garbage_entries() {
        // 单个工具缺 name 就整条丢掉，不能让整个列表失败。
        let page = parse_page(
            &Json::parse(r#"{"tools":[{"summary":"没有名字"},{"name":"ok.tool"}]}"#).unwrap(),
        );
        assert_eq!(page.tools.len(), 1);
        assert_eq!(page.tools[0].name, "ok.tool");
    }
}