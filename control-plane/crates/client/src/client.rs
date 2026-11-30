//! 对外主体：`Client`——连接、握手、调用、批量、取消、通知、重连。
//!
//! # 一次调用的完整路径
//!
//! ```text
//! call(method, params)
//!   ├─ 未握手且不是 agent.hello → 本地拒绝（不发网络包）
//!   ├─ 分配 id（单调递增，从 1 开始）
//!   ├─ 发 {jsonrpc:"2.0", id, method, params?}
//!   └─ pump：循环读到"这个 id 的响应"为止
//!         ├─ 别的 id 的响应 → 存入 stale（可能是上一次超时后迟到的，不丢）
//!         ├─ 无 id 的帧     → 进 inbox（事件、$/progress），**绝不丢弃**
//!         ├─ 二进制帧       → 按 stream_id 聚合（大载荷旁路）
//!         └─ 到死线还没等到 → 本地 timeout 错误
//! ```
//!
//! # 三个刻意的选择
//!
//! 1. **不丢弃通知**。等待响应的过程中服务端会插播 `log`、`scene.changed`、
//!    `$/progress`。丢掉它们会让"订阅了事件却收不到"变成难查的 bug；
//!    所以它们进队列，`next_notification`/`take_progress` 随时能取。
//! 2. **超时是软失败**。超时后请求仍可能在服务端跑完并回一个响应——
//!    我们把那个迟到的响应塞进 `stale` 而不是当成"协议错误"断线。
//! 3. **不给每个调用开线程**。控制面的典型用法是"一次调用、拿到结果、再决定"，
//!    同步阻塞最省心；真需要并发时用 `batch`，那正是协议为此设计的。

use std::collections::{HashMap, VecDeque};
use std::time::{Duration, Instant};

use agenthost_protocol::{
    ErrorCode, EVENT_EDITOR_SELECTION_CHANGED, EVENT_EDITOR_STATE_CHANGED, EVENT_ENGINE_READY,
    EVENT_ENGINE_SHUTTING_DOWN, EVENT_LOG, EVENT_SCENE_CHANGED, EVENT_SCENE_FILE_CHANGED,
    EVENT_TASK_FINISHED, EVENT_TASK_PROGRESS, METHOD_AGENT_BYE, METHOD_AGENT_HELLO,
    METHOD_AGENT_STATS, METHOD_AGENT_SUBSCRIBE, METHOD_AGENT_UNSUBSCRIBE, METHOD_CANCEL,
    METHOD_PROGRESS, PROTOCOL_VERSION,
};

use crate::frame::OpCode;
use crate::json::Json;
use crate::rpc::{self, Incoming, RpcError, MAX_BATCH};
use crate::ws::{WsError, WsStream, DEFAULT_HANDSHAKE_TIMEOUT, DEFAULT_MAX_MESSAGE, DEFAULT_PATH};

/// 单次调用默认超时（`specs/protocol.toml` 的 `limits.max_request_timeout_ms`）。
pub const DEFAULT_CALL_TIMEOUT: Duration = Duration::from_millis(30_000);

/// 协议版本字符串，等于生成物里的 [`PROTOCOL_VERSION`]（当前是 `"1"`）。
///
/// 曾经这里返回 `format!("{}.0", PROTOCOL_VERSION)` 即 `"1.0"`，那是错的：
/// `specs/protocol.toml` 的 `version = 1` 是**整数字段**，`agent.hello` 的
/// `protocol_version` 与它逐字比对（引擎侧 `Dispatcher` 用 `coerce_int` 归一化后
/// 比 `rpc::kProtocolVersion`），`"1.0"` 会被判 `-32010 version_mismatch`。
/// 端到端实测撞到过一次：客户端自认为握手成功、拿到的却是版本不符的错误。
///
/// 结论：版本号只有一处真相（生成物里的整数），这里不做任何修饰。
pub fn protocol_version_string() -> String {
    PROTOCOL_VERSION.to_string()
}

/// 引擎会显示出来的全部事件名，供 [`Client::subscribe_all`] 用。
pub const ALL_EVENTS: [&str; 9] = [
    EVENT_SCENE_CHANGED,
    EVENT_SCENE_FILE_CHANGED,
    EVENT_EDITOR_SELECTION_CHANGED,
    EVENT_EDITOR_STATE_CHANGED,
    EVENT_ENGINE_READY,
    EVENT_ENGINE_SHUTTING_DOWN,
    EVENT_LOG,
    EVENT_TASK_PROGRESS,
    EVENT_TASK_FINISHED,
];

// ===========================================================================
// 握手参数与结果
// ===========================================================================

/// `agent.hello` 的请求参数（docs/05 §1：5 个扁平字段）。
#[derive(Debug, Clone)]
pub struct HelloParams {
    pub client_name: String,
    pub client_version: String,
    pub requested_capabilities: Vec<String>,
    /// 令牌。默认 `None`：引擎默认只监听 loopback，`token_required = false`。
    pub token: Option<String>,
    /// 想声明的协议版本；`None` 用 [`protocol_version_string`]。
    pub protocol_version: Option<String>,
}

impl HelloParams {
    pub fn new(client_name: &str, client_version: &str, capabilities: &[&str]) -> HelloParams {
        HelloParams {
            client_name: client_name.to_string(),
            client_version: client_version.to_string(),
            requested_capabilities: capabilities.iter().map(|s| s.to_string()).collect(),
            token: None,
            protocol_version: None,
        }
    }

    /// 只读档：能读场景与类库，不能改任何东西。
    pub fn read_only(client_name: &str, client_version: &str) -> HelloParams {
        HelloParams::new(client_name, client_version, &["read"])
    }

    pub fn with_token(mut self, token: &str) -> HelloParams {
        self.token = Some(token.to_string());
        self
    }

    pub fn to_json(&self) -> Json {
        let mut obj = Json::obj([
            (
                "protocol_version",
                Json::string(
                    self.protocol_version
                        .clone()
                        .unwrap_or_else(protocol_version_string),
                ),
            ),
            ("client_name", Json::string(self.client_name.clone())),
            ("client_version", Json::string(self.client_version.clone())),
            (
                "requested_capabilities",
                Json::Arr(
                    self.requested_capabilities
                        .iter()
                        .map(|c| Json::string(c.clone()))
                        .collect(),
                ),
            ),
        ]);
        if let Some(token) = &self.token {
            obj.set("token", Json::string(token.clone()));
        }
        obj
    }
}

#[derive(Debug, Clone, Default)]
pub struct EngineInfo {
    pub version: String,
    pub status: String,
    pub build: String,
    pub platform: String,
    pub headless: bool,
}

impl EngineInfo {
    fn from_json(v: &Json) -> EngineInfo {
        EngineInfo {
            version: v.get_str("version").unwrap_or("").to_string(),
            status: v.get_str("status").unwrap_or("").to_string(),
            build: v.get_str("build").unwrap_or("").to_string(),
            platform: v.get_str("platform").unwrap_or("").to_string(),
            headless: v.get_bool("headless").unwrap_or(false),
        }
    }
}

/// 服务端声明的能力上限。调用方据此裁剪自己的请求（例如批量大小）。
#[derive(Debug, Clone)]
pub struct Limits {
    pub max_batch_size: usize,
    pub max_frame_bytes: usize,
    pub max_request_timeout_ms: u64,
}

impl Default for Limits {
    fn default() -> Self {
        Limits {
            max_batch_size: MAX_BATCH,
            max_frame_bytes: DEFAULT_MAX_MESSAGE,
            max_request_timeout_ms: DEFAULT_CALL_TIMEOUT.as_millis() as u64,
        }
    }
}

/// `agent.hello` 的结果。
#[derive(Debug, Clone, Default)]
pub struct ServerInfo {
    pub session_id: String,
    pub engine: EngineInfo,
    pub mode: String,
    pub capabilities: Vec<String>,
    pub tool_count: i64,
    /// 工具清单指纹：变了就说明工具集合换了，本地 schema 缓存该失效。
    pub tools_etag: String,
    pub limits: Limits,
}

impl ServerInfo {
    pub fn from_json(v: &Json) -> Result<ServerInfo, RpcError> {
        if !v.is_object() {
            return Err(RpcError {
                code: ErrorCode::InternalError.wire_code(),
                message: "agent.hello 的 result 不是对象".to_string(),
                hint: Some("检查引擎侧 agenthost 版本".to_string()),
                data: Some(v.clone()),
                local: true,
                needs_handshake: false,
            });
        }
        let limits = match v.get("limits") {
            Some(l) => Limits {
                max_batch_size: l
                    .get_i64("max_batch_size")
                    .map(|n| n.max(1) as usize)
                    .unwrap_or(MAX_BATCH),
                max_frame_bytes: l
                    .get_i64("max_frame_bytes")
                    .map(|n| n.max(1024) as usize)
                    .unwrap_or(DEFAULT_MAX_MESSAGE),
                max_request_timeout_ms: l
                    .get_i64("max_request_timeout_ms")
                    .map(|n| n.max(0) as u64)
                    .unwrap_or(DEFAULT_CALL_TIMEOUT.as_millis() as u64),
            },
            None => Limits::default(),
        };
        let capabilities = v
            .get_array("capabilities")
            .map(|items| {
                items
                    .iter()
                    .filter_map(|i| i.as_str().map(|s| s.to_string()))
                    .collect()
            })
            .unwrap_or_default();
        Ok(ServerInfo {
            session_id: v.get_str("session_id").unwrap_or("").to_string(),
            engine: v
                .get("engine")
                .map(EngineInfo::from_json)
                .unwrap_or_default(),
            mode: v.get_str("mode").unwrap_or("").to_string(),
            capabilities,
            tool_count: v.get_i64("tool_count").unwrap_or(0),
            tools_etag: v.get_str("tools_etag").unwrap_or("").to_string(),
            limits,
        })
    }

    pub fn has_capability(&self, name: &str) -> bool {
        self.capabilities.iter().any(|c| c == name)
    }
}

// ===========================================================================
// 连接选项与错误
// ===========================================================================

#[derive(Debug, Clone)]
pub struct ConnectOptions {
    pub path: String,
    pub connect_timeout: Duration,
    pub max_message: usize,
}

impl Default for ConnectOptions {
    fn default() -> Self {
        ConnectOptions {
            path: DEFAULT_PATH.to_string(),
            connect_timeout: DEFAULT_HANDSHAKE_TIMEOUT,
            max_message: DEFAULT_MAX_MESSAGE,
        }
    }
}

/// 建连阶段的失败：要么连不上（`Ws`），要么握手被拒（`Rpc`）。
#[derive(Debug)]
pub enum ClientError {
    Ws(WsError),
    Rpc(RpcError),
}

impl std::fmt::Display for ClientError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            ClientError::Ws(e) => write!(f, "{}", e),
            ClientError::Rpc(e) => write!(f, "{}", e),
        }
    }
}

impl std::error::Error for ClientError {}

impl From<WsError> for ClientError {
    fn from(e: WsError) -> Self {
        ClientError::Ws(e)
    }
}

impl From<RpcError> for ClientError {
    fn from(e: RpcError) -> Self {
        ClientError::Rpc(e)
    }
}

impl ClientError {
    /// 值得重连吗？**只有"可能是暂时的"错误才重连**：
    /// 连接被拒/超时/被重置、本地超时、引擎忙。
    ///
    /// 不重连的情况（重连一万次也不会好，只会把错误埋掉）：
    /// - 握手被拒（状态码不是 101、accept 不匹配）→ 对端不是我们的服务端；
    /// - 版本不匹配 → 需要人去升级；
    /// - 能力位被拒 → 需要人去改配置/加 token；
    /// - 参数类错误 → 代码 bug。
    pub fn is_retryable(&self) -> bool {
        match self {
            ClientError::Ws(e) => {
                e.is_connection_lost()
                    || e.is_timeout()
                    || matches!(
                        e,
                        WsError::Io(io) if matches!(
                            io.kind(),
                            std::io::ErrorKind::ConnectionRefused
                                | std::io::ErrorKind::AddrNotAvailable
                        )
                    )
            }
            ClientError::Rpc(e) => match e.known() {
                // 引擎忙 / 超时：等一下再来。
                Some(ErrorCode::Busy) | Some(ErrorCode::Timeout) => true,
                // 本地标记的超时/断开
                _ if e.local && e.needs_handshake => false,
                _ => e.is_retryable() && e.local,
            },
        }
    }
}

/// 重连退避参数。
///
/// 默认：250 ms 起步、×2 递增、上限 30 s、最多 8 次（累计约 63 秒）。
/// 为什么是 8 次而不是无限：引擎崩溃后是"人来重启"，不是"客户端死等"；
/// 无限重试会把"引擎没起来"变成一个永远不报错的假象。
#[derive(Debug, Clone)]
pub struct ReconnectPolicy {
    pub initial: Duration,
    pub max: Duration,
    pub multiplier: f64,
    pub max_attempts: u32,
}

impl Default for ReconnectPolicy {
    fn default() -> Self {
        ReconnectPolicy {
            initial: Duration::from_millis(250),
            max: Duration::from_secs(30),
            multiplier: 2.0,
            max_attempts: 8,
        }
    }
}

impl ReconnectPolicy {
    /// 第 `attempt` 次重试前该等多久（`attempt` 从 0 开始）。
    ///
    /// 有上限是因为"指数退避"没上限时，第 10 次就是 256 秒——用户会以为程序挂了。
    pub fn delay_for(&self, attempt: u32) -> Duration {
        let factor = self.multiplier.powi(attempt as i32);
        let millis = self.initial.as_millis() as f64 * factor;
        let capped = millis.min(self.max.as_millis() as f64);
        Duration::from_millis(capped.max(0.0) as u64)
    }

    pub fn should_give_up(&self, attempt: u32, err: &ClientError) -> bool {
        attempt >= self.max_attempts || !err.is_retryable()
    }
}

// ===========================================================================
// 批量调用的一项
// ===========================================================================

#[derive(Debug, Clone)]
pub struct Call {
    pub method: String,
    pub params: Option<Json>,
}

impl Call {
    pub fn new(method: &str) -> Call {
        Call {
            method: method.to_string(),
            params: None,
        }
    }

    pub fn with_params(method: &str, params: Json) -> Call {
        Call {
            method: method.to_string(),
            params: Some(params),
        }
    }
}

// ===========================================================================
// Client
// ===========================================================================

pub struct Client {
    ws: WsStream,
    next_id: i64,
    handshaked: bool,
    server: Option<ServerInfo>,
    inbox: VecDeque<Json>,
    progress: HashMap<i64, Json>,
    stale: Vec<Json>,
    bin_streams: HashMap<u64, BinaryStream>,
    invalid_frames: u64,
}

/// 一条二进制旁路的聚合状态（docs/05 §8，17 字节头 + 64 KiB 分片）。
#[derive(Debug, Default)]
struct BinaryStream {
    total: u32,
    data: Vec<u8>,
    complete: bool,
    error: Option<String>,
}

impl BinaryStream {
    /// 吃一帧（含 17 字节头）。同一流的分片必须按 offset 连续到达；
    /// 乱序、缺口、多字节都记成 error，绝不让半包冒充完整。
    fn ingest(&mut self, payload: &[u8]) -> Result<(), String> {
        if payload.len() < 17 {
            return Err(format!("二进制帧短于 17 字节头：{}", payload.len()));
        }
        let kind = payload[0];
        let stream_id = u64::from_be_bytes(payload[1..9].try_into().expect("长度已检查"));
        let total = u32::from_be_bytes(payload[9..13].try_into().expect("长度已检查"));
        let offset = u32::from_be_bytes(payload[13..17].try_into().expect("长度已检查"));
        let body = &payload[17..];
        if self.total == 0 {
            self.total = total;
        }
        if total != self.total {
            let why = format!(
                "stream {} total_len 前后不一致：{} != {}",
                stream_id, self.total, total
            );
            self.error = Some(why.clone());
            return Err(why);
        }
        if offset as usize != self.data.len() {
            let why = format!(
                "stream {} 乱序/缺口：offset={}，已有 {}",
                stream_id,
                offset,
                self.data.len()
            );
            self.error = Some(why.clone());
            return Err(why);
        }
        self.data.extend_from_slice(body);
        if self.data.len() > total as usize {
            let why = format!("stream {} 超出 total_len", stream_id);
            self.error = Some(why.clone());
            return Err(why);
        }
        if kind == 0x03 {
            if self.data.len() != total as usize {
                let why = format!(
                    "stream {} 结束时只有 {}/{} 字节",
                    stream_id,
                    self.data.len(),
                    total
                );
                self.error = Some(why.clone());
                return Err(why);
            }
            self.complete = true;
        }
        Ok(())
    }
}

impl std::fmt::Debug for Client {
    /// 手写而不是 derive：`WsStream` 里是 socket，derive 出来的 Debug 会
    /// 把内部缓冲与文件句柄都打出来，日志里既没用又长。
    /// 这里只留排障真正要看的四个事实。
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.debug_struct("Client")
            .field("peer", &self.peer_addr())
            .field("handshaked", &self.handshaked)
            .field(
                "session",
                &self.server.as_ref().map(|s| s.session_id.as_str()),
            )
            .field("pending_notifications", &self.inbox.len())
            .field("stale", &self.stale.len())
            .finish()
    }
}

impl Client {
    /// 连上并握手。控制面的标准入口。
    pub fn connect(addr: &str, hello: &HelloParams) -> Result<Client, ClientError> {
        Client::connect_with(addr, hello, ConnectOptions::default())
    }

    pub fn connect_with(
        addr: &str,
        hello: &HelloParams,
        opts: ConnectOptions,
    ) -> Result<Client, ClientError> {
        let mut client = Client::connect_raw_with(addr, &opts)?;
        client.handshake(hello).map_err(ClientError::Rpc)?;
        Ok(client)
    }

    /// 只建连、不握手。给"想自己控制握手时机"的高级用法留的口子，
    /// 也是测试里验证"未握手会被拒"的入口。
    pub fn connect_raw(addr: &str) -> Result<Client, ClientError> {
        Client::connect_raw_with(addr, &ConnectOptions::default())
    }

    pub fn connect_raw_with(addr: &str, opts: &ConnectOptions) -> Result<Client, ClientError> {
        let ws = WsStream::connect_full(addr, &opts.path, opts.connect_timeout, opts.max_message)?;
        Ok(Client {
            ws,
            next_id: 0,
            handshaked: false,
            server: None,
            inbox: VecDeque::new(),
            progress: HashMap::new(),
            stale: Vec::new(),
            bin_streams: HashMap::new(),
            invalid_frames: 0,
        })
    }

    // ---- 状态 ----------------------------------------------------------

    pub fn is_handshaked(&self) -> bool {
        self.handshaked
    }

    pub fn server(&self) -> Option<&ServerInfo> {
        self.server.as_ref()
    }

    /// 最近分配出去的请求 id（日志里对照服务端日志用）。
    pub fn last_request_id(&self) -> i64 {
        self.next_id
    }

    /// 收到但没人认领的响应数（超时后迟到的那种）。
    pub fn stale_count(&self) -> usize {
        self.stale.len()
    }

    /// 收到过多少条结构非法的帧（正常应为 0）。
    pub fn invalid_frame_count(&self) -> u64 {
        self.invalid_frames
    }

    pub fn pending_notifications(&self) -> usize {
        self.inbox.len()
    }

    pub fn peer_addr(&self) -> Option<std::net::SocketAddr> {
        self.ws.peer_addr()
    }

    // ---- 握手 ----------------------------------------------------------

    /// 发 `agent.hello`。失败时不改 `handshaked`，调用方可以重试。
    pub fn handshake(&mut self, hello: &HelloParams) -> Result<ServerInfo, RpcError> {
        let result = self.call_with_timeout(
            METHOD_AGENT_HELLO,
            Some(&hello.to_json()),
            DEFAULT_HANDSHAKE_TIMEOUT,
        )?;

        // 服务端正常会在版本不符时直接回错误码；但万一它只是"接受了"，
        // 我们在本地再校验一次 major——协议版本不匹配时继续用，后果是
        // 字段缺失这种难查的问题，不如现在就断。
        if let Some(version) = result.get_str("protocol_version") {
            let theirs = version
                .split('.')
                .next()
                .and_then(|s| s.parse::<i32>().ok());
            if theirs.is_some() && theirs != Some(PROTOCOL_VERSION) {
                return Err(RpcError {
                    code: ErrorCode::VersionMismatch.wire_code(),
                    message: format!(
                        "协议 major 不一致：客户端 {}，引擎 {}",
                        protocol_version_string(),
                        version
                    ),
                    hint: Some("升级控制面或引擎侧 agenthost".to_string()),
                    data: Some(result),
                    local: true,
                    needs_handshake: true,
                });
            }
        }

        let info = ServerInfo::from_json(&result)?;
        self.handshaked = true;
        self.server = Some(info.clone());
        Ok(info)
    }

    // ---- 调用 ----------------------------------------------------------

    pub fn call(&mut self, method: &str, params: Option<&Json>) -> Result<Json, RpcError> {
        self.call_with_timeout(method, params, DEFAULT_CALL_TIMEOUT)
    }

    pub fn call_with_timeout(
        &mut self,
        method: &str,
        params: Option<&Json>,
        timeout: Duration,
    ) -> Result<Json, RpcError> {
        if !self.handshaked && method != METHOD_AGENT_HELLO {
            return Err(RpcError::local_not_handshaked(method));
        }
        let id = self.alloc_id();
        let request = rpc::request_object(id, method, params);
        self.send_json(&request, method)?;

        let deadline = Instant::now() + timeout;
        let mut results = self.pump(&[id], deadline, method, timeout)?;
        results.remove(&id).unwrap_or_else(|| {
            // pump 只会在超时时提前返回，所以能走到这里是逻辑漏洞。
            Err(RpcError::local_timeout(method, timeout.as_millis() as u64))
        })
    }

    /// 发一条通知（不等响应，也不需要 id）。
    pub fn notify(&mut self, method: &str, params: Option<&Json>) -> Result<(), RpcError> {
        let obj = rpc::notification_object(method, params);
        self.send_json(&obj, method)
    }

    /// 批量调用。返回顺序与入参顺序**一致**（协议保证同批内按序执行，
    /// 但响应的到达顺序不保证，这里按 id 归位）。
    ///
    /// 单个请求失败不影响其它条：每项各自是 `Result`。
    /// 整个批量失败（连不上、超时、超上限）才返回外层 `Err`。
    pub fn batch(&mut self, calls: &[Call]) -> Result<Vec<Result<Json, RpcError>>, RpcError> {
        if calls.is_empty() {
            return Ok(Vec::new());
        }
        if calls.len() > MAX_BATCH {
            return Err(RpcError::local_batch_too_large(calls.len()));
        }
        let limit = self
            .server
            .as_ref()
            .map(|s| s.limits.max_batch_size)
            .unwrap_or(MAX_BATCH);
        if calls.len() > limit {
            return Err(RpcError::local_batch_too_large(calls.len()));
        }
        if !self.handshaked {
            return Err(RpcError::local_not_handshaked("tools.call(batch)"));
        }

        let mut ids = Vec::with_capacity(calls.len());
        let mut items = Vec::with_capacity(calls.len());
        for call in calls {
            let id = self.alloc_id();
            ids.push(id);
            items.push(rpc::request_object(id, &call.method, call.params.as_ref()));
        }
        let envelope = Json::Arr(items);
        self.send_json(&envelope, "batch")?;

        let deadline = Instant::now() + DEFAULT_CALL_TIMEOUT;
        let mut results = self.pump(&ids, deadline, "batch", DEFAULT_CALL_TIMEOUT)?;
        Ok(ids
            .into_iter()
            .map(|id| {
                results.remove(&id).unwrap_or_else(|| {
                    Err(RpcError::local_timeout(
                        "batch",
                        DEFAULT_CALL_TIMEOUT.as_millis() as u64,
                    ))
                })
            })
            .collect())
    }

    /// 取消一个还在跑的请求。协议里 `$/cancel` 是**通知**（无 id），
    /// 被取消的请求最终会收到 `cancelled` 错误码——所以这里不等结果。
    pub fn cancel(&mut self, request_id: i64) -> Result<(), RpcError> {
        self.notify(
            METHOD_CANCEL,
            Some(&Json::obj([("id", Json::int(request_id))])),
        )
    }

    pub fn subscribe(&mut self, events: &[&str]) -> Result<Json, RpcError> {
        let list = Json::Arr(events.iter().map(|e| Json::string(*e)).collect());
        self.call(METHOD_AGENT_SUBSCRIBE, Some(&Json::obj([("events", list)])))
    }

    pub fn subscribe_all(&mut self) -> Result<Json, RpcError> {
        self.subscribe(&ALL_EVENTS)
    }

    pub fn unsubscribe(&mut self, events: &[&str]) -> Result<Json, RpcError> {
        let list = Json::Arr(events.iter().map(|e| Json::string(*e)).collect());
        self.call(
            METHOD_AGENT_UNSUBSCRIBE,
            Some(&Json::obj([("events", list)])),
        )
    }

    pub fn stats(&mut self) -> Result<Json, RpcError> {
        self.call(METHOD_AGENT_STATS, None)
    }

    /// 礼貌分手：告知引擎我们要走了，再关 socket。
    pub fn bye(&mut self) -> Result<(), RpcError> {
        let result = self.call(METHOD_AGENT_BYE, None);
        self.close();
        result.map(|_| ())
    }

    // ---- 收通知 --------------------------------------------------------

    /// 取一条已经缓存的入站通知（没有就返回 `None`，不阻塞）。
    pub fn next_notification(&mut self) -> Option<Json> {
        self.inbox.pop_front()
    }

    /// 等一条通知。响应类帧（不该在这时出现）进 `stale`，二进制进聚合表。
    pub fn recv_notification(&mut self, timeout: Duration) -> Result<Json, RpcError> {
        if let Some(note) = self.inbox.pop_front() {
            return Ok(note);
        }
        let deadline = Instant::now() + timeout;
        loop {
            let remaining = remaining(deadline);
            if remaining.is_zero() {
                return Err(RpcError::local_timeout(
                    "recv_notification",
                    timeout.as_millis() as u64,
                ));
            }
            self.ws
                .set_read_timeout(Some(remaining))
                .map_err(|e| self.wrap_ws(e, "recv_notification"))?;
            let value = self.read_one("recv_notification")?;
            match rpc::classify_incoming(&value) {
                Incoming::Notification(note) => {
                    self.note_progress(&note);
                    return Ok(note);
                }
                Incoming::Response { .. } => self.stale.push(value),
                Incoming::Invalid(why) => {
                    self.invalid_frames += 1;
                    return Err(RpcError {
                        code: ErrorCode::ParseError.wire_code(),
                        message: format!("收到非法帧：{}", why),
                        hint: Some("检查引擎侧 agenthost 的日志".to_string()),
                        data: Some(value),
                        local: true,
                        needs_handshake: false,
                    });
                }
            }
        }
    }

    /// 取某个请求最近一次的 `$/progress` 快照。
    pub fn take_progress(&mut self, request_id: i64) -> Option<Json> {
        self.progress.remove(&request_id)
    }

    /// 取一个**已经完整**的二进制流。没收到 blob_end 就调用会返回错误，
    /// 不会把半包当成功（半包在断言里必须显形）。
    pub fn take_binary_stream(&mut self, stream_id: u64) -> Result<Vec<u8>, String> {
        match self.bin_streams.get(&stream_id) {
            Some(st) if st.error.is_some() => {
                let err = st.error.clone().unwrap_or_default();
                self.bin_streams.remove(&stream_id);
                Err(err)
            }
            Some(st) if st.complete => {
                let st = self.bin_streams.remove(&stream_id).expect("刚查过存在");
                Ok(st.data)
            }
            Some(st) => Err(format!(
                "stream {} 尚未完整：{}/{} 字节",
                stream_id,
                st.data.len(),
                st.total
            )),
            None => Err(format!("stream {} 不存在", stream_id)),
        }
    }

    /// 继续读 socket，直到指定 stream 收齐。文本帧（通知/迟到响应）不会被丢：
    /// 通知进 inbox，响应进 stale。超时或流错误返回可读字符串。
    pub fn read_binary_stream(
        &mut self,
        stream_id: u64,
        timeout: Duration,
    ) -> Result<Vec<u8>, String> {
        let deadline = Instant::now() + timeout;
        loop {
            match self.bin_streams.get(&stream_id) {
                Some(st) if st.error.is_some() => {
                    let err = st.error.clone().unwrap_or_default();
                    self.bin_streams.remove(&stream_id);
                    return Err(err);
                }
                Some(st) if st.complete => {
                    return self.take_binary_stream(stream_id);
                }
                _ => {}
            }
            let remaining = remaining(deadline);
            if remaining.is_zero() {
                let (have, total) = self
                    .bin_streams
                    .get(&stream_id)
                    .map(|s| (s.data.len(), s.total))
                    .unwrap_or((0, 0));
                return Err(format!(
                    "等 stream {} 超时：{}/{} 字节",
                    stream_id, have, total
                ));
            }
            self.ws
                .set_read_timeout(Some(remaining))
                .map_err(|e| e.to_string())?;
            let message = self.ws.recv_message().map_err(|e| e.to_string())?;
            match message.opcode {
                OpCode::Binary => {
                    if let Err(why) = self.ingest_binary(&message.payload) {
                        self.invalid_frames += 1;
                        return Err(why);
                    }
                }
                OpCode::Text => {
                    let text = message.as_text().map_err(|e| e.to_string())?;
                    let value = Json::parse(text).map_err(|e| e.to_string())?;
                    match rpc::classify_incoming(&value) {
                        Incoming::Notification(note) => {
                            self.note_progress(&note);
                            self.inbox.push_back(note);
                        }
                        Incoming::Response { .. } => self.stale.push(value),
                        Incoming::Invalid(why) => {
                            self.invalid_frames += 1;
                            return Err(format!("收到非法帧：{}", why));
                        }
                    }
                }
                other => return Err(format!("收到意外的 {:?} 消息", other)),
            }
        }
    }

    /// 把一帧二进制按 17 字节头（大端）塞进对应流。
    fn ingest_binary(&mut self, payload: &[u8]) -> Result<(), String> {
        if payload.len() < 17 {
            return Err(format!("二进制帧短于 17 字节头：{}", payload.len()));
        }
        let stream_id = u64::from_be_bytes(payload[1..9].try_into().expect("长度已检查"));
        let st = self.bin_streams.entry(stream_id).or_default();
        st.ingest(payload)
    }

    /// 取一个迟到/无人认领的响应（超时后晚到的那个）。
    pub fn take_stale_response(&mut self) -> Option<Json> {
        self.stale.pop()
    }

    // ---- 关闭 ----------------------------------------------------------

    /// 发 close 帧并关 socket。不等待对端回 close（RFC 允许直接关）。
    pub fn close(&mut self) {
        let _ = self.ws.send_close(1000, "client bye");
        self.ws.shutdown();
        self.handshaked = false;
    }

    // ---- 内部实现 ------------------------------------------------------

    fn alloc_id(&mut self) -> i64 {
        self.next_id += 1;
        self.next_id
    }

    fn send_json(&mut self, value: &Json, method: &str) -> Result<(), RpcError> {
        let text = value.stringify();
        self.ws
            .send_text(&text)
            .map_err(|e| self.wrap_ws(e, method))
    }

    fn wrap_ws(&self, err: WsError, method: &str) -> RpcError {
        match err {
            WsError::Closed { code, reason } => {
                RpcError::local_closed(method, &format!("对端关闭 code {} {}", code, reason))
            }
            other if other.is_timeout() => {
                RpcError::local_timeout(method, DEFAULT_CALL_TIMEOUT.as_millis() as u64)
            }
            other => RpcError::local_closed(method, &other.to_string()),
        }
    }

    /// 读一条消息并解析成 JSON。二进制帧转存后返回一个"空通知"占位？
    /// 不——返回 `None` 会让调用方逻辑变复杂，所以这里用 `Result<Option<Json>>`。
    fn read_one(&mut self, method: &str) -> Result<Json, RpcError> {
        loop {
            let message = self
                .ws
                .recv_message()
                .map_err(|e| self.wrap_ws(e, method))?;
            match message.opcode {
                OpCode::Text => {
                    let text = message.as_text().map_err(|e| RpcError {
                        code: ErrorCode::ParseError.wire_code(),
                        message: format!("TEXT 帧不是合法 UTF-8：{}", e),
                        hint: None,
                        data: None,
                        local: true,
                        needs_handshake: false,
                    })?;
                    return Json::parse(text).map_err(|e| RpcError {
                        code: ErrorCode::ParseError.wire_code(),
                        message: format!("响应不是合法 JSON：{}", e),
                        hint: Some("检查引擎侧序列化；可能是版本不匹配".to_string()),
                        data: Some(Json::string(text.to_string())),
                        local: true,
                        needs_handshake: false,
                    });
                }
                OpCode::Binary => {
                    // 二进制旁路：先聚合，等调用方按 __bin__ 取。解析失败要让
                    // 连接状态显形，而不是静默丢帧导致后面整体错位。
                    self.ingest_binary(&message.payload)
                        .map_err(|why| RpcError {
                            code: ErrorCode::ParseError.wire_code(),
                            message: format!("二进制帧非法：{}", why),
                            hint: Some("检查 docs/05 §8 的 17 字节头与大端字段".to_string()),
                            data: None,
                            local: true,
                            needs_handshake: false,
                        })?;
                }
                other => {
                    return Err(RpcError {
                        code: ErrorCode::ParseError.wire_code(),
                        message: format!("收到意外的 {:?} 消息", other),
                        hint: None,
                        data: None,
                        local: true,
                        needs_handshake: false,
                    })
                }
            }
        }
    }

    /// 读到 `want` 里的 id 全齐（或到死线）。
    fn pump(
        &mut self,
        want: &[i64],
        deadline: Instant,
        method: &str,
        timeout: Duration,
    ) -> Result<HashMap<i64, Result<Json, RpcError>>, RpcError> {
        let mut results: HashMap<i64, Result<Json, RpcError>> = HashMap::new();
        let mut pending: Vec<i64> = want.to_vec();

        while !pending.is_empty() {
            let left = remaining(deadline);
            if left.is_zero() {
                return Err(RpcError::local_timeout(method, timeout.as_millis() as u64));
            }
            self.ws
                .set_read_timeout(Some(left))
                .map_err(|e| self.wrap_ws(e, method))?;

            let value = match self.read_one(method) {
                Ok(v) => v,
                Err(e) => {
                    // 超时：不丢弃已收到的部分，把错误留给调用方判断。
                    if e.local && e.code == ErrorCode::Timeout.wire_code() {
                        return Err(e);
                    }
                    return Err(e);
                }
            };

            // 批量响应是数组：逐个分类。
            let items: Vec<Json> = match value.as_array() {
                Some(arr) => arr.to_vec(),
                None => vec![value],
            };
            for item in items {
                match rpc::classify_incoming(&item) {
                    Incoming::Response { id, payload } => {
                        if let Some(pos) = pending.iter().position(|p| *p == id) {
                            pending.remove(pos);
                            results.insert(id, payload);
                        } else {
                            // 迟到的、或者根本不是我们的：留着，别当成协议错误。
                            self.stale.push(item);
                        }
                    }
                    Incoming::Notification(note) => {
                        self.note_progress(&note);
                        self.inbox.push_back(note);
                    }
                    Incoming::Invalid(why) => {
                        self.invalid_frames += 1;
                        // 单条非法不该打断整批；但要能查到。
                        self.stale
                            .push(Json::obj([("invalid", Json::string(why)), ("raw", item)]));
                    }
                }
            }
        }
        Ok(results)
    }

    fn note_progress(&mut self, note: &Json) {
        if note.get_str("method") != Some(METHOD_PROGRESS) {
            return;
        }
        let Some(params) = note.get("params") else {
            return;
        };
        if let Some(id) = params.get_i64("id") {
            self.progress.insert(id, note.clone());
        }
    }
}

/// 距离死线还剩多久（已过则为零）。
fn remaining(deadline: Instant) -> Duration {
    deadline.saturating_duration_since(Instant::now())
}

// ===========================================================================
// 带重连的连接
// ===========================================================================

/// 带指数退避的重连失败。`attempts` 是"实际尝试了几次"（含第一次）。
#[derive(Debug)]
pub struct ReconnectError {
    pub attempts: u32,
    pub last: ClientError,
}

impl std::fmt::Display for ReconnectError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(f, "重连失败（共尝试 {} 次）：{}", self.attempts, self.last)
    }
}

impl std::error::Error for ReconnectError {}

/// 连上并握手，失败则按 [`ReconnectPolicy`] 退避重试。
///
/// 什么时候放弃（两条，任一成立）：
/// 1. 尝试次数达到 `policy.max_attempts`；
/// 2. 错误是"重试也不会好"的（见 [`ClientError::is_retryable`]）——
///    版本不匹配、能力被拒、握手被拒都属于这类，立即返回，不白等 63 秒。
pub fn connect_with_retry(
    addr: &str,
    hello: &HelloParams,
    policy: &ReconnectPolicy,
) -> Result<Client, ReconnectError> {
    connect_with_retry_opts(addr, hello, policy, ConnectOptions::default())
}

pub fn connect_with_retry_opts(
    addr: &str,
    hello: &HelloParams,
    policy: &ReconnectPolicy,
    opts: ConnectOptions,
) -> Result<Client, ReconnectError> {
    let mut attempt: u32 = 0;
    loop {
        match Client::connect_with(addr, hello, opts.clone()) {
            Ok(client) => return Ok(client),
            Err(err) => {
                if policy.should_give_up(attempt, &err) {
                    return Err(ReconnectError {
                        attempts: attempt + 1,
                        last: err,
                    });
                }
                let delay = policy.delay_for(attempt);
                std::thread::sleep(delay);
                attempt += 1;
            }
        }
    }
}

// ===========================================================================
// 测试（不涉及网络的都放这里；涉及 socket 的在 tests/ 下）
// ===========================================================================

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn hello_params_json_shape() {
        let mut hello = HelloParams::new("agentctl", "0.1.0", &["read", "editor"]);
        hello.token = Some("s3cret".to_string());
        let v = hello.to_json();
        assert_eq!(
            v.get_str("protocol_version").unwrap(),
            protocol_version_string()
        );
        assert_eq!(v.get_str("client_name"), Some("agentctl"));
        assert_eq!(v.get_str("client_version"), Some("0.1.0"));
        assert_eq!(v.get_array("requested_capabilities").unwrap().len(), 2);
        assert_eq!(v.get_str("token"), Some("s3cret"));

        // 没有 token 时不该出现该键（引擎侧按"缺省即无"处理）。
        let bare = HelloParams::read_only("x", "1");
        assert!(bare.to_json().get("token").is_none());
        assert_eq!(
            bare.to_json().get_array("requested_capabilities").unwrap()[0].as_str(),
            Some("read")
        );
    }

    #[test]
    fn parses_server_info() {
        let raw = r#"{
            "session_id": "sess-1",
            "engine": {"version":"4.8.beta","status":"beta","build":"custom","platform":"windows","headless":true},
            "mode": "read-only",
            "capabilities": ["read","editor.select"],
            "tool_count": 12,
            "tools_etag": "abc123",
            "limits": {"max_batch_size": 64, "max_frame_bytes": 8388608, "max_request_timeout_ms": 30000}
        }"#;
        let info = ServerInfo::from_json(&Json::parse(raw).unwrap()).unwrap();
        assert_eq!(info.session_id, "sess-1");
        assert_eq!(info.engine.version, "4.8.beta");
        assert!(info.engine.headless);
        assert_eq!(info.mode, "read-only");
        assert!(info.has_capability("read"));
        assert!(!info.has_capability("write"));
        assert_eq!(info.tool_count, 12);
        assert_eq!(info.tools_etag, "abc123");
        assert_eq!(info.limits.max_batch_size, 64);
        assert_eq!(info.limits.max_request_timeout_ms, 30_000);
    }

    #[test]
    fn server_info_defaults_when_fields_missing() {
        // 引擎少给字段（协议演进中的旧版本）不该炸，用缺省值兜住。
        let info = ServerInfo::from_json(&Json::parse("{}").unwrap()).unwrap();
        assert_eq!(info.session_id, "");
        assert_eq!(info.tool_count, 0);
        assert_eq!(info.limits.max_batch_size, MAX_BATCH);
        assert!(info.capabilities.is_empty());

        // 不是对象则明确报错，而不是静默地给个空结构。
        let err = ServerInfo::from_json(&Json::parse("[]").unwrap()).unwrap_err();
        assert!(err.local);
    }

    #[test]
    fn backoff_is_exponential_and_capped() {
        let policy = ReconnectPolicy::default();
        assert_eq!(policy.delay_for(0), Duration::from_millis(250));
        assert_eq!(policy.delay_for(1), Duration::from_millis(500));
        assert_eq!(policy.delay_for(2), Duration::from_millis(1000));
        assert_eq!(policy.delay_for(3), Duration::from_millis(2000));
        // 上限 30 s：第 8 次本应是 32 s，被压到 30 s。
        assert_eq!(policy.delay_for(7), Duration::from_secs(30));
        assert_eq!(policy.delay_for(20), Duration::from_secs(30));
    }

    #[test]
    fn backoff_gives_up_on_attempt_limit() {
        let policy = ReconnectPolicy::default();
        let err = ClientError::Ws(WsError::Io(std::io::Error::new(
            std::io::ErrorKind::ConnectionRefused,
            "拒绝",
        )));
        assert!(err.is_retryable(), "连接被拒值得重试");
        assert!(!policy.should_give_up(0, &err));
        assert!(!policy.should_give_up(7, &err));
        assert!(policy.should_give_up(8, &err), "第 9 次该放弃");
    }

    #[test]
    fn fatal_errors_are_not_retried() {
        let policy = ReconnectPolicy::default();
        // 握手被拒：对端不是我们的服务端，重试没意义。
        let bad_handshake = ClientError::Ws(WsError::Handshake("403".into()));
        assert!(!bad_handshake.is_retryable());
        assert!(policy.should_give_up(0, &bad_handshake));

        // 版本不匹配：得人去升级。
        let version = ClientError::Rpc(RpcError {
            code: ErrorCode::VersionMismatch.wire_code(),
            message: "x".into(),
            hint: None,
            data: None,
            local: false,
            needs_handshake: false,
        });
        assert!(!version.is_retryable());

        // 能力位被拒：得人去改配置。
        let denied = ClientError::Rpc(RpcError {
            code: ErrorCode::CapabilityDenied.wire_code(),
            message: "x".into(),
            hint: None,
            data: None,
            local: false,
            needs_handshake: false,
        });
        assert!(!denied.is_retryable());
    }

    #[test]
    fn busy_and_timeout_are_retryable() {
        for code in [ErrorCode::Busy, ErrorCode::Timeout] {
            let err = ClientError::Rpc(RpcError {
                code: code.wire_code(),
                message: "x".into(),
                hint: None,
                data: None,
                local: false,
                needs_handshake: false,
            });
            assert!(err.is_retryable(), "{} 应当值得重试", code.name());
        }
    }

    #[test]
    fn all_events_covers_protocol_table() {
        // 9 个事件，与 specs/protocol.toml 的 [[event]] 条数一致。
        assert_eq!(ALL_EVENTS.len(), 9);
        let mut sorted: Vec<&str> = ALL_EVENTS.to_vec();
        sorted.sort_unstable();
        sorted.dedup();
        assert_eq!(sorted.len(), 9, "事件名不该重复");
    }

    #[test]
    fn binary_stream_assembles_chunks_in_order() {
        let mut st = BinaryStream::default();
        let all = b"hello binary world".to_vec();
        let split = 6;
        let mut first = vec![0x01];
        first.extend_from_slice(&7u64.to_be_bytes());
        first.extend_from_slice(&(all.len() as u32).to_be_bytes());
        first.extend_from_slice(&0u32.to_be_bytes());
        first.extend_from_slice(&all[..split]);
        st.ingest(&first).unwrap();
        assert!(!st.complete);
        let mut second = vec![0x02];
        second.extend_from_slice(&7u64.to_be_bytes());
        second.extend_from_slice(&(all.len() as u32).to_be_bytes());
        second.extend_from_slice(&(split as u32).to_be_bytes());
        second.extend_from_slice(&all[split..]);
        st.ingest(&second).unwrap();
        assert!(!st.complete);
        let mut end = vec![0x03];
        end.extend_from_slice(&7u64.to_be_bytes());
        end.extend_from_slice(&(all.len() as u32).to_be_bytes());
        end.extend_from_slice(&(all.len() as u32).to_be_bytes());
        st.ingest(&end).unwrap();
        assert!(st.complete);
        assert_eq!(st.data, all);
    }

    #[test]
    fn binary_stream_rejects_gap_and_short_end() {
        let mut st = BinaryStream::default();
        let mut frame = vec![0x01];
        frame.extend_from_slice(&1u64.to_be_bytes());
        frame.extend_from_slice(&4u32.to_be_bytes());
        frame.extend_from_slice(&2u32.to_be_bytes()); // offset=2，但还没有任何字节
        frame.extend_from_slice(b"xx");
        assert!(st.ingest(&frame).is_err());
        assert!(st.error.is_some());

        let mut end = BinaryStream::default();
        let mut head = vec![0x01];
        head.extend_from_slice(&2u64.to_be_bytes());
        head.extend_from_slice(&5u32.to_be_bytes());
        head.extend_from_slice(&0u32.to_be_bytes());
        head.extend_from_slice(b"abc");
        end.ingest(&head).unwrap();
        let mut tail = vec![0x03];
        tail.extend_from_slice(&2u64.to_be_bytes());
        tail.extend_from_slice(&5u32.to_be_bytes());
        tail.extend_from_slice(&3u32.to_be_bytes());
        assert!(end.ingest(&tail).is_err());
        assert!(!end.complete);
    }
}
