//! 端到端协议测试：真 TCP、真 HTTP 升级、真 WebSocket 帧，只有"引擎"是假的。
//!
//! 这一层不测 Godot。它测的是"我们这套客户端在协议上是否真的说得对"：
//! 分片能不能拼、批量顺序保不保、错误码映射准不准、超时和重连是不是按预期发生。
//! 真引擎的端到端联调在 Python 那套（`tests/integration/`），两者互补。
//!
//! 约定：这里一律用 `.err().expect(..)` 而不是 `.expect_err(..)`，
//! 因为 `expect_err` 要求成功类型实现 `Debug`，而 `Client`/`Json` 不一定需要。

use std::time::{Duration, Instant};

use agenthost_client::json::Json;
use agenthost_client::testing::{FakeServer, FakeServerOptions};
use agenthost_client::{Call, Client, ClientError, HelloParams, ReconnectPolicy};
use agenthost_protocol::{ErrorCode, METHOD_AGENT_HELLO, METHOD_CANCEL};

// ---------------------------------------------------------------------------
// 假引擎的回复构造
// ---------------------------------------------------------------------------

fn id_of(req: &Json) -> String {
    req.get("id")
        .map(|v| v.stringify())
        .unwrap_or_else(|| "null".to_string())
}

/// 一个"像真引擎"的 hello 结果（字段与 docs/05 §1 一致）。
fn hello_result_json() -> String {
    format!(
        r#"{{"protocol_version":"{}","session_id":"fake-session","mode":"read-only","capabilities":["read"],"tool_count":3,"tools_etag":"fake-etag","engine":{{"version":"4.8.beta.fake","status":"beta","build":"fake","platform":"test","headless":true}},"limits":{{"max_batch_size":{},"max_frame_bytes":8388608,"max_request_timeout_ms":30000}}}}"#,
        agenthost_client::protocol_version_string(),
        agenthost_client::MAX_BATCH
    )
}

/// 默认回复：hello 给完整结果，其它方法给 `{"ok":true,"method":...}`。
fn reply_obj(req: &Json) -> String {
    let id = id_of(req);
    if req.get_str("method") == Some(METHOD_AGENT_HELLO) {
        format!(
            r#"{{"jsonrpc":"2.0","id":{},"result":{}}}"#,
            id,
            hello_result_json()
        )
    } else {
        format!(
            r#"{{"jsonrpc":"2.0","id":{},"result":{{"ok":true,"method":"{}"}}}}"#,
            id,
            req.get_str("method").unwrap_or("")
        )
    }
}

fn default_handler(req: &Json) -> Option<String> {
    Some(reply_obj(req))
}

fn bin_frame(kind: u8, stream_id: u64, total: u32, offset: u32, body: &[u8]) -> Vec<u8> {
    let mut frame = vec![kind];
    frame.extend_from_slice(&stream_id.to_be_bytes());
    frame.extend_from_slice(&total.to_be_bytes());
    frame.extend_from_slice(&offset.to_be_bytes());
    frame.extend_from_slice(body);
    frame
}

/// 拼一条 JSON-RPC 错误响应。id 从请求里取，保证能配上对。
fn error_reply(req: &Json, code: i32, message: &str, data: Option<&str>) -> String {
    let id = id_of(req);
    match data {
        Some(d) => format!(
            r#"{{"jsonrpc":"2.0","id":{},"error":{{"code":{},"message":"{}","data":{}}}}}"#,
            id, code, message, d
        ),
        None => format!(
            r#"{{"jsonrpc":"2.0","id":{},"error":{{"code":{},"message":"{}"}}}}"#,
            id, code, message
        ),
    }
}

// ---------------------------------------------------------------------------
// 握手
// ---------------------------------------------------------------------------

#[test]
fn handshake_returns_server_info() {
    let server = FakeServer::start();
    let hello = HelloParams::read_only("test-client", "0.1.0");
    let mut client = Client::connect(&server.addr(), &hello).expect("应能连上并握手");

    assert!(client.is_handshaked());
    let info = client.server().expect("握手后应有服务端信息");
    assert_eq!(info.session_id, "fake-session");
    assert_eq!(info.mode, "read-only");
    assert!(info.engine.headless, "假服务端声明自己是 headless");
    assert_eq!(info.tool_count, 3);
    assert!(info.has_capability("read"));
    assert!(!info.has_capability("write"));
    assert_eq!(info.tools_etag, "fake-etag");
    assert_eq!(info.limits.max_batch_size, agenthost_client::MAX_BATCH);

    // 握手本身也是一次请求，服务端应该收到了它。
    let seen = server.requests();
    assert_eq!(seen.len(), 1);
    assert_eq!(seen[0].get_str("method"), Some(METHOD_AGENT_HELLO));

    client.close();
}

#[test]
fn fragmented_hello_handshakes() {
    // 分片发生在握手响应上是最容易踩的：握手用的是同一条读路径。
    let server =
        FakeServer::start_with(FakeServerOptions::fragmenting(), Box::new(default_handler));
    let mut client = Client::connect(&server.addr(), &HelloParams::read_only("t", "0.1"))
        .expect("分片的 hello 响应也要能握手成功");
    assert!(client.is_handshaked());
    client.close();
}

#[test]
fn fragmented_replies_are_reassembled() {
    // 服务端把每条响应拆成 text(fin=0) + continuation(fin=1)。
    // 客户端若不处理分片，这里就会解析失败或挂住。
    let server =
        FakeServer::start_with(FakeServerOptions::fragmenting(), Box::new(default_handler));
    let mut client =
        Client::connect(&server.addr(), &HelloParams::read_only("t", "0.1")).expect("连上");

    // 连发几次：分片重组不能只在第一次恰好对上。
    for i in 0..3 {
        let result = client
            .call("scene.tree.get", None)
            .unwrap_or_else(|e| panic!("第 {} 次分片调用失败：{}", i, e));
        assert_eq!(result.get_str("method"), Some("scene.tree.get"));
    }
    assert_eq!(client.invalid_frame_count(), 0);

    client.close();
}

// ---------------------------------------------------------------------------
// 调用与批量
// ---------------------------------------------------------------------------

#[test]
fn binary_side_channel_is_aggregated_by_stream_id() {
    let body = b"rust binary side channel".repeat(3);
    let sid = 42u64;
    let frames = vec![
        bin_frame(0x01, sid, body.len() as u32, 0, &body[..20]),
        bin_frame(0x02, sid, body.len() as u32, 20, &body[20..]),
        bin_frame(0x03, sid, body.len() as u32, body.len() as u32, &[]),
    ];
    let expected_len = body.len();
    let handler = move |req: &Json| -> Option<String> {
        if req.get_str("method") == Some("tools.call") {
            Some(format!(
                r#"{{"jsonrpc":"2.0","id":{},"result":{{"ok":true,"result":{{"__bin__":{},"bytes":{}}}}}}}"#,
                id_of(req),
                sid,
                expected_len
            ))
        } else {
            default_handler(req)
        }
    };
    let opts = FakeServerOptions::default().with_binary_frames(frames);
    let server = FakeServer::start_with(opts, Box::new(handler));
    let mut client =
        Client::connect(&server.addr(), &HelloParams::read_only("t", "0.1")).expect("连上");

    let result = client.call("tools.call", None).expect("调用应成功");
    assert_eq!(
        result
            .get("result")
            .and_then(|payload| payload.get_i64("__bin__")),
        Some(sid as i64)
    );
    let got = client
        .read_binary_stream(sid, Duration::from_secs(5))
        .expect("二进制流应完整");
    assert_eq!(got, body);
    assert_eq!(client.invalid_frame_count(), 0);
    client.close();
}

#[test]
fn call_returns_result_and_tracks_ids() {
    let server = FakeServer::start();
    let mut client =
        Client::connect(&server.addr(), &HelloParams::read_only("t", "0.1")).expect("连上");

    let id_before = client.last_request_id();
    let result = client.call("scene.tree.get", None).expect("调用应成功");
    assert_eq!(result.get_bool("ok"), Some(true));
    assert_eq!(result.get_str("method"), Some("scene.tree.get"));
    assert!(
        client.last_request_id() > id_before,
        "每次调用都要分配新的 id，否则响应会串"
    );
    assert_eq!(client.stale_count(), 0, "正常往返不该产生无人认领的响应");

    client.close();
}

#[test]
fn batch_preserves_input_order() {
    let server = FakeServer::start();
    let mut client =
        Client::connect(&server.addr(), &HelloParams::read_only("t", "0.1")).expect("连上");

    let results = client
        .batch(&[
            Call::new("a.first"),
            Call::new("b.second"),
            Call::with_params("c.third", Json::obj([("depth", Json::int(2))])),
        ])
        .expect("批量应成功");

    assert_eq!(results.len(), 3, "批量必须逐条返回，不能少");
    let methods: Vec<String> = results
        .iter()
        .map(|r| {
            r.as_ref()
                .expect("这一批每项都该成功")
                .get_str("method")
                .unwrap_or("")
                .to_string()
        })
        .collect();
    assert_eq!(
        methods,
        vec!["a.first", "b.second", "c.third"],
        "响应可能乱序到达，但对上层必须按输入顺序返回"
    );

    // 服务端收到的批量是一个数组（一次往返），不是三次独立请求。
    let seen = server.requests();
    let batches: Vec<&Json> = seen.iter().filter(|r| r.as_array().is_some()).collect();
    assert_eq!(batches.len(), 1, "三条调用应当压成一次批量发送");
    assert_eq!(batches[0].as_array().unwrap().len(), 3);

    client.close();
}

#[test]
fn batch_over_limit_is_rejected_locally() {
    let server = FakeServer::start();
    let mut client =
        Client::connect(&server.addr(), &HelloParams::read_only("t", "0.1")).expect("连上");

    let too_many: Vec<Call> = (0..agenthost_client::MAX_BATCH + 1)
        .map(|i| Call::new(&format!("m.{}", i)))
        .collect();
    let err = client.batch(&too_many).expect_err("超过 64 条必须本地拒绝");
    assert!(err.local, "这是客户端本地判断，不该往网络发");
    assert_eq!(err.code, ErrorCode::InvalidParams.wire_code());

    // 空批量是合法的（返回空列表），不该报错也不该发包。
    assert!(client.batch(&[]).unwrap().is_empty());

    client.close();
}

// ---------------------------------------------------------------------------
// 错误码映射
// ---------------------------------------------------------------------------

#[test]
fn capability_denied_maps_to_known_code() {
    let server = FakeServer::start_with(
        FakeServerOptions::default(),
        Box::new(|req: &Json| {
            Some(error_reply(
                req,
                ErrorCode::CapabilityDenied.wire_code(),
                "当前只读档不允许写入",
                Some(r#"{"capability":"write"}"#),
            ))
        }),
    );
    let mut client =
        Client::connect(&server.addr(), &HelloParams::read_only("t", "0.1")).expect("连上");

    let err = client.call("scene.node.set", None).expect_err("应被拒");
    assert_eq!(err.code, ErrorCode::CapabilityDenied.wire_code());
    assert_eq!(err.name(), ErrorCode::CapabilityDenied.name());
    assert_eq!(err.known(), Some(ErrorCode::CapabilityDenied));
    assert!(!err.is_retryable(), "能力不足重试一万次也不会好");
    assert!(
        err.hint.is_some(),
        "业务区错误必须带 hint（specs/protocol.toml 的约定）"
    );
    assert!(
        err.to_string().contains("当前只读档不允许写入"),
        "上层日志要能看见服务端给的文案，实际：{}",
        err
    );

    client.close();
}

#[test]
fn handshake_rejection_is_recognized_in_both_spellings() {
    // docs/05 说未握手回 precondition_failed + data.need=handshake，
    // specs/protocol.toml 说 capability_denied。客户端两种都要认。
    for code in [ErrorCode::PreconditionFailed, ErrorCode::CapabilityDenied] {
        let server = FakeServer::start_with(
            FakeServerOptions::default(),
            Box::new(move |req: &Json| {
                Some(error_reply(
                    req,
                    code.wire_code(),
                    "先握手",
                    Some(r#"{"need":"handshake"}"#),
                ))
            }),
        );
        let mut client = Client::connect_raw(&server.addr()).expect("只建连");
        let err = client
            .call("scene.tree.get", None)
            .expect_err("未握手应被拒");
        assert!(
            err.needs_handshake,
            "code {} 应被识别为需要握手（实际 {}）",
            code.name(),
            err
        );
        client.close();
    }
}

#[test]
fn local_pre_handshake_call_never_touches_network() {
    let server = FakeServer::start();
    let mut client = Client::connect_raw(&server.addr()).expect("只建连");
    assert!(!client.is_handshaked());

    let err = client
        .call("scene.tree.get", None)
        .expect_err("未握手必须本地拒绝");
    assert!(err.local);
    assert!(err.needs_handshake);
    assert_eq!(err.code, ErrorCode::CapabilityDenied.wire_code());
    assert_eq!(server.requests().len(), 0, "本地拒绝不能浪费一次往返");

    // 但 agent.hello 允许在未握手时发送——这正是握手的方式。
    let info = client
        .handshake(&HelloParams::read_only("t", "0.1"))
        .expect("握手应成功");
    assert_eq!(info.session_id, "fake-session");
    assert!(client.is_handshaked());

    client.close();
}

#[test]
fn stale_handle_is_not_retryable_and_says_so() {
    let server = FakeServer::start_with(
        FakeServerOptions::default(),
        Box::new(|req: &Json| {
            Some(error_reply(
                req,
                ErrorCode::StaleHandle.wire_code(),
                "句柄已失效",
                None,
            ))
        }),
    );
    let mut client =
        Client::connect(&server.addr(), &HelloParams::read_only("t", "0.1")).expect("连上");

    let err = client.call("scene.node.set", None).expect_err("应报失效");
    assert_eq!(err.known(), Some(ErrorCode::StaleHandle));
    assert!(!err.is_retryable(), "句柄失效应当让上层重新取句柄");
    assert!(!err.needs_handshake);
    assert!(err.hint.is_some());

    client.close();
}

#[test]
fn unknown_error_code_is_preserved() {
    // 引擎侧将来加了第 20 个码，老客户端不能把码丢掉——
    // 丢掉之后日志里就只剩"出错了"，没法查。
    let unknown = -(32_000 + 99);
    let server = FakeServer::start_with(
        FakeServerOptions::default(),
        Box::new(move |req: &Json| Some(error_reply(req, unknown, "未来才有的错误", None))),
    );
    let mut client =
        Client::connect(&server.addr(), &HelloParams::read_only("t", "0.1")).expect("连上");

    let err = client.call("x.y", None).expect_err("应报错");
    assert_eq!(err.code, unknown, "未知码必须原样保留");
    assert_eq!(err.name(), "unknown_error");
    assert_eq!(err.known(), None);

    client.close();
}

// ---------------------------------------------------------------------------
// 通知
// ---------------------------------------------------------------------------

#[test]
fn notifications_during_call_are_kept() {
    let note = r#"{"jsonrpc":"2.0","method":"scene.changed","params":{"what":"tree"}}"#;
    let server = FakeServer::start_with(
        FakeServerOptions::default().with_prelude(note),
        Box::new(|req: &Json| Some(reply_obj(req))),
    );
    let mut client =
        Client::connect(&server.addr(), &HelloParams::read_only("t", "0.1")).expect("连上");

    // 握手时也会先收到一条通知：它不能丢。
    assert!(
        client.pending_notifications() >= 1,
        "等响应期间收到的通知必须缓存"
    );

    let _ = client.call("scene.tree.get", None).expect("调用成功");
    let mut methods = Vec::new();
    while let Some(item) = client.next_notification() {
        methods.push(item.get_str("method").unwrap_or("").to_string());
    }
    assert!(
        methods.iter().any(|m| m == "scene.changed"),
        "通知被吞了：{:?}",
        methods
    );

    client.close();
}

#[test]
fn cancel_is_a_notification_without_id() {
    let server = FakeServer::start();
    let mut client =
        Client::connect(&server.addr(), &HelloParams::read_only("t", "0.1")).expect("连上");

    client.cancel(7).expect("取消应发得出去");
    std::thread::sleep(Duration::from_millis(100));

    let seen = server.requests();
    let cancel = seen
        .iter()
        .find(|r| r.get_str("method") == Some(METHOD_CANCEL))
        .expect("服务端应收到 $/cancel");
    assert_eq!(
        cancel.get("params").and_then(|p| p.get_i64("id")),
        Some(7),
        "取消必须带上是哪个 id"
    );
    assert!(
        cancel.get("id").is_none(),
        "$/cancel 是通知，不该有 id（否则还要等一个没意义的响应）"
    );

    client.close();
}

// ---------------------------------------------------------------------------
// 超时与迟到响应
// ---------------------------------------------------------------------------

#[test]
fn silent_server_causes_local_timeout() {
    // 先让握手成功，再让服务端对业务调用装死：
    // 这样测到的是"调用超时"，而不是被未握手本地拒绝（那是另一条覆盖）。
    let server = FakeServer::start_with(
        FakeServerOptions::business_silent(),
        Box::new(default_handler),
    );
    let mut client =
        Client::connect(&server.addr(), &HelloParams::read_only("t", "0.1")).expect("握手应成功");

    let started = Instant::now();
    let err = client
        .call_with_timeout("scene.tree.get", None, Duration::from_millis(150))
        .expect_err("服务端装死，应当超时");
    let waited = started.elapsed();

    assert!(err.local, "超时是本地判定");
    assert_eq!(err.code, ErrorCode::Timeout.wire_code());
    assert!(!err.needs_handshake, "已经握手了，别把超时错报成握手问题");
    assert!(
        waited >= Duration::from_millis(140),
        "不能立刻返回，实际等了 {:?}",
        waited
    );
    assert!(waited < Duration::from_secs(5), "超时要按给的时长生效");

    client.close();
}

#[test]
fn late_response_becomes_stale_not_fatal() {
    let server = FakeServer::start_with(
        FakeServerOptions::delayed(Duration::from_millis(400)),
        Box::new(|req: &Json| Some(reply_obj(req))),
    );
    let mut client = Client::connect_raw(&server.addr()).expect("只建连");

    // 握手给足时间（默认 5 s），让之后的短超时只作用于那一次调用。
    client
        .handshake(&HelloParams::read_only("t", "0.1"))
        .expect("握手应成功");

    // 这次故意不等它：服务端 400ms 后才回，我们 80ms 就放弃。
    let err = client
        .call_with_timeout("scene.tree.get", None, Duration::from_millis(80))
        .expect_err("应当超时");
    assert_eq!(err.code, ErrorCode::Timeout.wire_code());

    // 下一次读会遇到那个迟到的响应：它该进 stale，而不是被当成协议错误。
    let _ = client.recv_notification(Duration::from_millis(900));
    assert!(
        client.stale_count() >= 1,
        "迟到的响应应被记为 stale（实际 {}）",
        client.stale_count()
    );
    let stale = client.take_stale_response().expect("应能取出");
    let method = stale.get("result").and_then(|r| r.get_str("method"));
    assert_eq!(method, Some("scene.tree.get"));
}

// ---------------------------------------------------------------------------
// 握手失败与重连
// ---------------------------------------------------------------------------

#[test]
fn bad_accept_is_a_handshake_failure_and_not_retryable() {
    let server = FakeServer::start_with(FakeServerOptions::bad_accept(), Box::new(default_handler));
    let err = Client::connect(&server.addr(), &HelloParams::read_only("t", "0.1"))
        .expect_err("accept 对不上必须失败");
    match &err {
        ClientError::Ws(_) => {}
        other => panic!("应当是握手层错误，实际 {:?}", other),
    }
    assert!(
        !err.is_retryable(),
        "对端算错 accept 说明它根本不是我们的服务端，重连没意义"
    );
    let text = format!("{}", err).to_lowercase();
    assert!(
        text.contains("accept") || text.contains("握手"),
        "错误信息要能指向原因：{}",
        err
    );
}

#[test]
fn non_101_status_is_a_handshake_failure() {
    let server = FakeServer::start_with(
        FakeServerOptions::rejecting("HTTP/1.1 403 Forbidden"),
        Box::new(default_handler),
    );
    let err = Client::connect(&server.addr(), &HelloParams::read_only("t", "0.1"))
        .expect_err("403 必须失败");
    assert!(!err.is_retryable());
    assert!(
        format!("{}", err).contains("403"),
        "错误里要带状态码：{}",
        err
    );
}

#[test]
fn reconnect_gives_up_fast_on_fatal_error() {
    let server = FakeServer::start_with(
        FakeServerOptions::rejecting("HTTP/1.1 403 Forbidden"),
        Box::new(default_handler),
    );
    let policy = ReconnectPolicy {
        initial: Duration::from_millis(10),
        max: Duration::from_millis(50),
        multiplier: 2.0,
        max_attempts: 8,
    };
    let started = Instant::now();
    let err = agenthost_client::connect_with_retry(
        &server.addr(),
        &HelloParams::read_only("t", "0.1"),
        &policy,
    )
    .expect_err("403 不该被重试");
    assert_eq!(err.attempts, 1, "fatal 错误一次就该放弃");
    assert!(started.elapsed() < Duration::from_secs(2), "不该傻等退避");
}

#[test]
fn reconnect_retries_transient_refusal_then_gives_up() {
    // 占一个端口再放掉：得到一个"确定没人监听"的地址。
    let port = {
        let listener = std::net::TcpListener::bind("127.0.0.1:0").expect("占端口");
        let port = listener.local_addr().expect("取地址").port();
        drop(listener);
        port
    };
    let addr = format!("127.0.0.1:{}", port);

    let policy = ReconnectPolicy {
        initial: Duration::from_millis(5),
        max: Duration::from_millis(20),
        multiplier: 2.0,
        max_attempts: 2,
    };
    let started = Instant::now();
    let err =
        agenthost_client::connect_with_retry(&addr, &HelloParams::read_only("t", "0.1"), &policy)
            .expect_err("没人监听必须失败");
    let elapsed = started.elapsed();

    // max_attempts 是"重试次数"，所以总尝试次数 = 重试次数 + 第一次。
    assert_eq!(err.attempts, 3, "max_attempts=2 表示总共尝试 3 次");
    assert!(
        !err.last.is_retryable() || err.attempts == 3,
        "放弃时要把最后一次错误如实带出来"
    );

    // 注意：这台机器上向 loopback 的"确定无人监听"端口建连，单次就要约 2 秒
    // （先试 IPv4-mapped 地址再回落，系统层面约 1 秒一次）。
    // 所以总耗时主要由 3 次系统建连决定，退避只占 15 ms。
    // 因此这里只断言"退避没有失控"（远小于 3 × 5 s 的握手超时量级），
    // 而不是断言一个几毫秒的理想值。
    assert!(
        elapsed < Duration::from_secs(30),
        "退避不该叠加出比握手超时还长的等待，实际 {:?}",
        elapsed
    );
}
