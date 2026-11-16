//! `agentctl` 的入口：子命令分发、会话建立、退出码。
//!
//! 定位（crates/agentctl/README.md）：这个工具**不做传输**——WebSocket、握手、
//! `RpcError` 全部来自 `agenthost-client`；协议常量全部来自 `agenthost-protocol`。
//! 这里只负责三件事：
//! 1. 把子命令变成一次（或几次）RPC 调用；
//! 2. 把人读模式打进 stdout，把错误与 `--verbose` 打到 stderr；
//! 3. 把失败翻译成约定好的退出码。
//!
//! 输出两条纪律（src/README.md）：
//! - `--json` 走 stdout 且**只**放 JSON（错误帧也是 JSON）；
//! - 人读模式里错误块走 **stderr**，且必须给 code / name / message / hint / retry
//!   五项 + 一句「你现在该做什么」。
//! 分开的理由很实际：`agentctl list --json | jq` 不能被一行中文提示污染。

mod cli;
mod explain;
mod render;

use std::io::{self, Write};
use std::process::ExitCode;

use agenthost_client::json::Json;
use agenthost_client::rpc::RpcError;
use agenthost_client::{
    protocol_version_string, Call, Client, ClientError, HelloParams, MAX_BATCH,
};
use agenthost_protocol::{
    METHOD_AGENT_HELLO, METHOD_AGENT_STATS, METHOD_TOOLS_CALL, METHOD_TOOLS_LIST,
};

use crate::cli::{Command, Detail, Global, Invocation, Parsed};
use crate::explain::{EXIT_ENGINE, EXIT_LINK, EXIT_OK, EXIT_USAGE};

fn main() -> ExitCode {
    let argv: Vec<String> = std::env::args().skip(1).collect();
    let parsed = match cli::parse(&argv) {
        Ok(parsed) => parsed,
        Err(message) => {
            eprintln!("[agentctl] 用法错误：{message}");
            eprintln!("[agentctl] 用 --help 看完整用法。");
            return ExitCode::from(EXIT_USAGE);
        }
    };
    match parsed {
        Parsed::Help(topic) => {
            print!("{}", topic.text());
            ExitCode::SUCCESS
        }
        Parsed::Version => {
            // 协议版本用常量打印，让人一眼确认"这个二进制会发哪个 major"
            println!(
                "agentctl {}（协议 {}）",
                env!("CARGO_PKG_VERSION"),
                agenthost_protocol::PROTOCOL_VERSION
            );
            ExitCode::SUCCESS
        }
        Parsed::Run(invocation) => ExitCode::from(run(&invocation)),
    }
}

fn run(invocation: &Invocation) -> u8 {
    let global = &invocation.global;
    if global.verbose {
        eprintln!(
            "[agentctl] 子命令 {} → {}（超时 {} ms）",
            invocation.command.name(),
            global.addr(),
            global.timeout_ms
        );
    }
    match &invocation.command {
        Command::Hello => cmd_hello(global),
        Command::List(detail) => cmd_list(global, *detail),
        Command::Call {
            tool,
            args,
            dry_run,
        } => cmd_call(global, tool, args, *dry_run),
        Command::Stats => cmd_stats(global),
        Command::Batch { file } => cmd_batch(global, file),
        Command::Repl => cmd_repl(global),
    }
}

// ===========================================================================
// 会话：怎么在不踩"空 requested_capabilities = 零能力位"这个坑的前提下握手
// ===========================================================================

/// 只带版本与客户端名的 hello params —— **故意不含 `requested_capabilities`**。
///
/// 协议规定：这个字段缺省时引擎授予"启动档全部"；一旦传了数组，就是
/// 请求集合 ∩ 启动档，而且请求里超出的位会让整条 hello 被拒（`-32003`）。
/// `agenthost_client::HelloParams::to_json()` 是无条件写这个字段的（空 Vec 会写成
/// `[]` → 会话零能力位、所有工具不可见），所以"不限制能力位"这条路径不能走它。
fn hello_without_caps() -> Json {
    Json::obj([
        ("protocol_version", Json::string(protocol_version_string())),
        ("client_name", Json::string(cli::CLIENT_NAME)),
        ("client_version", Json::string(env!("CARGO_PKG_VERSION"))),
    ])
}

/// 带 `requested_capabilities` 的 hello params（用户显式给了 `--caps` 时用）。
fn hello_with_caps(caps: &[String]) -> Json {
    let mut params = hello_without_caps();
    params.set(
        "requested_capabilities",
        Json::Arr(caps.iter().map(|c| Json::string(c.clone())).collect()),
    );
    params
}

/// 探一次启动档能力位：连上、发一条**不带** `requested_capabilities` 的 hello、
/// 只读 `result.capabilities`，然后把这条连接关掉。
///
/// 为什么要探测而不是直接复用：`Client` 只有 `handshake()` 会把连接标成"已握手"，
/// 而它强制走 `HelloParams::to_json()`（必带 `requested_capabilities`）。所以
/// "先看引擎开了什么"这一步只能用裸连接做，看完再用真实 granted 集合重连一次。
/// 代价是多一次本地握手（几十毫秒），换来的是**工具列表不被悄悄缩小**——
/// 对调试工具来说这个交换是划算的。
fn probe_capabilities(global: &Global) -> Result<Vec<String>, u8> {
    if global.verbose {
        eprintln!("[agentctl] 没给 --caps：先探一次启动档能力位（不限制，拿全集）");
    }
    let mut client = Client::connect_raw(&global.addr())
        .map_err(|err| hit_client_error(global, "探测启动档能力位", &err))?;
    let params = hello_without_caps();
    let outcome = verbose_call(&mut client, global, METHOD_AGENT_HELLO, Some(&params));
    client.close();
    let result = match outcome {
        Ok(result) => result,
        Err(err) => return Err(report_rpc(global, None, &err)),
    };
    let caps: Vec<String> = result
        .get_array("capabilities")
        .map(|list| {
            list.iter()
                .filter_map(|c| c.as_str().map(str::to_string))
                .collect()
        })
        .unwrap_or_default();
    if caps.is_empty() {
        eprintln!("[agentctl] 引擎接受了握手，但一个能力位都没给（会话将看不到任何工具）。");
        eprintln!("[agentctl] 检查引擎启动参数（例如是否以 --agent-write 起来）。");
        return Err(EXIT_LINK);
    }
    if global.verbose {
        eprintln!("[agentctl] 启动档能力位 {} 个：{}", caps.len(), caps.join(", "));
    }
    Ok(caps)
}

/// 建立一个**已握手**的会话。
///
/// 给了 `--caps`：单阶段（请求就是用户要的那几个位，可能被拒，拒了就是 `-32003`）。
/// 没给：两阶段（先探全集，再用全集握手）——见 [`probe_capabilities`] 的说明。
fn open_session(global: &Global) -> Result<Client, u8> {
    let caps = match &global.caps {
        Some(caps) => caps.clone(),
        None => probe_capabilities(global)?,
    };
    let refs: Vec<&str> = caps.iter().map(String::as_str).collect();
    let hello = HelloParams::new(cli::CLIENT_NAME, env!("CARGO_PKG_VERSION"), &refs);
    Client::connect(&global.addr(), &hello).map_err(|err| hit_client_error(global, "握手", &err))
}

/// 建立一个会话、跑完 `body`、关连接。
///
/// 不调 `bye()`：那是又一次 RPC（会多等一个往返），退出前没有必要；
/// socket 关闭后引擎自己会回收会话。
fn with_session<F>(global: &Global, body: F) -> u8
where
    F: FnOnce(&mut Client) -> u8,
{
    let mut client = match open_session(global) {
        Ok(client) => client,
        Err(code) => return code,
    };
    let code = body(&mut client);
    client.close();
    code
}

/// 一次带 `--verbose` 支持的调用。
fn verbose_call(
    client: &mut Client,
    global: &Global,
    method: &str,
    params: Option<&Json>,
) -> Result<Json, RpcError> {
    if global.verbose {
        match params {
            Some(params) => eprintln!("[agentctl] → {method} {}", params.stringify()),
            None => eprintln!("[agentctl] → {method}（无参数）"),
        }
    }
    let outcome = client.call_with_timeout(method, params, global.timeout());
    if global.verbose {
        match &outcome {
            Ok(result) => eprintln!("[agentctl] ← {}", result.stringify()),
            Err(err) => eprintln!("[agentctl] ← 错误 {err}"),
        }
    }
    outcome
}

// ===========================================================================
// 子命令
// ===========================================================================

fn cmd_hello(global: &Global) -> u8 {
    // hello 只握手、不建会话，所以用裸连接 + 自己发一条 hello：
    // 这样能拿到**原始 result**（`engine.string` 在 Client 解析后的结构里没有对应的
    // 字段，而它恰好是"这是什么引擎"的唯一正解）。
    let mut client = match Client::connect_raw(&global.addr()) {
        Ok(client) => client,
        Err(err) => return hit_client_error(global, "连接", &err),
    };
    let params = match &global.caps {
        Some(caps) => hello_with_caps(caps),
        // 不传 --caps 就不发 requested_capabilities：拿启动档全部
        None => hello_without_caps(),
    };
    let outcome = verbose_call(&mut client, global, METHOD_AGENT_HELLO, Some(&params));
    let id = client.last_request_id();
    client.close();
    match outcome {
        Ok(result) => {
            if global.json {
                println!("{}", render::response_envelope(id, &result).stringify());
            } else {
                print!("{}", render::render_hello(&result));
            }
            EXIT_OK
        }
        Err(err) => report_rpc(global, Some(id), &err),
    }
}

fn cmd_list(global: &Global, detail: Detail) -> u8 {
    // detail 三档默认 params；显式传出来而不是靠引擎默认，
    // 否则"我到底用了哪一档"要靠猜。
    let params = Json::obj([("detail", Json::string(detail.as_str()))]);
    with_session(global, |client| {
        let outcome = verbose_call(client, global, METHOD_TOOLS_LIST, Some(&params));
        let id = client.last_request_id();
        match outcome {
            Ok(result) => {
                if global.json {
                    println!("{}", render::response_envelope(id, &result).stringify());
                } else {
                    print!("{}", render::render_tools_page(&result, detail));
                }
                EXIT_OK
            }
            Err(err) => report_rpc(global, Some(id), &err),
        }
    })
}

fn cmd_call(global: &Global, tool: &str, args: &Json, dry_run: bool) -> u8 {
    // 注意 dry_run 的位置：它是 params 的顶层字段，与 name/args **同级**，
    // 不是塞进 args 里面。写错位置时引擎会当成未知字段忽略，结果是
    // "以为只演练、其实真写了"——这是最贵的一类错误。
    let mut params = Json::object();
    params.set("name", Json::string(tool));
    params.set("args", args.clone());
    if dry_run {
        params.set("dry_run", Json::bool(true));
    }
    with_session(global, |client| {
        let outcome = verbose_call(client, global, METHOD_TOOLS_CALL, Some(&params));
        let id = client.last_request_id();
        match outcome {
            Ok(result) => {
                if global.json {
                    println!("{}", render::response_envelope(id, &result).stringify());
                } else {
                    print!("{}", render::render_call_result(&result));
                }
                EXIT_OK
            }
            Err(err) => report_rpc(global, Some(id), &err),
        }
    })
}

fn cmd_stats(global: &Global) -> u8 {
    with_session(global, |client| {
        let outcome = verbose_call(client, global, METHOD_AGENT_STATS, None);
        let id = client.last_request_id();
        match outcome {
            Ok(result) => {
                if global.json {
                    println!("{}", render::response_envelope(id, &result).stringify());
                } else {
                    print!("{}", render::render_reply(&result));
                }
                EXIT_OK
            }
            // 引擎可能根本没实现这个方法：当普通错误展示，不崩、不特殊对待
            Err(err) => report_rpc(global, Some(id), &err),
        }
    })
}

fn cmd_batch(global: &Global, file: &str) -> u8 {
    let text = match std::fs::read_to_string(file) {
        Ok(text) => text,
        Err(err) => {
            eprintln!("[agentctl] 读不了 --file {file}：{err}");
            return EXIT_USAGE;
        }
    };
    let calls = match batch_calls(&text) {
        Ok(calls) => calls,
        Err(message) => {
            eprintln!("[agentctl] {file} 不是合法的批量请求：{message}");
            return EXIT_USAGE;
        }
    };
    with_session(global, |client| {
        let outcome = client.batch(&calls);
        let id = client.last_request_id();
        match outcome {
            // 整个批量失败：连不上、超时、条数超上限（这些不是"某一条失败"）
            Err(err) => report_rpc(global, Some(id), &err),
            Ok(items) => {
                let failed = items.iter().filter(|item| item.is_err()).count();
                if global.json {
                    println!("{}", batch_report(&calls, &items).stringify());
                } else {
                    let mut rows: Vec<Vec<String>> = Vec::new();
                    for (index, (call, item)) in calls.iter().zip(items.iter()).enumerate() {
                        let result = match item {
                            Ok(result) => format!("成功  {}", render::brief(result, 120)),
                            Err(err) => format!(
                                "失败  {} {}：{}",
                                err.code,
                                err.name(),
                                err.message
                            ),
                        };
                        rows.push(vec![
                            (index + 1).to_string(),
                            call.method.clone(),
                            result,
                        ]);
                    }
                    print!(
                        "{}",
                        render::table(&["#", "METHOD", "RESULT"], &rows)
                    );
                    println!(
                        "\n共 {} 条，成功 {} 条，失败 {} 条（协议上限 {} 条/批）。",
                        calls.len(),
                        calls.len() - failed,
                        failed,
                        MAX_BATCH
                    );
                    // 失败的逐条给完整五项 + 建议：批量里一条失败往往是同一个原因，
                    // 但"哪条、为什么"必须能一眼看到，不能只留一个 code。
                    for (index, item) in items.iter().enumerate() {
                        if let Err(err) = item {
                            eprintln!("第 {} 条（{}）：", index + 1, calls[index].method);
                            eprint!("{}", explain::render(err));
                        }
                    }
                }
                if failed == 0 {
                    EXIT_OK
                } else {
                    EXIT_ENGINE
                }
            }
        }
    })
}

/// 把 `--file` 的内容解析成批量调用列表。
///
/// 只认 `method`（必填）与 `params`（可选），其它键（`jsonrpc`、`id`）忽略：
/// id 由 client 自己分配（它要按 id 把响应归位），手工写 id 反而会骗到自己。
fn batch_calls(text: &str) -> Result<Vec<Call>, String> {
    let value = Json::parse(text).map_err(|err| format!("不是合法 JSON：{err}"))?;
    let items = match value.as_array() {
        Some(items) => items,
        None => return Err("顶层必须是一个 JSON 数组（一条 JSON-RPC batch）".to_string()),
    };
    if items.is_empty() {
        return Err("数组是空的：batch 至少要有一条请求".to_string());
    }
    let mut calls = Vec::with_capacity(items.len());
    for (index, item) in items.iter().enumerate() {
        if !item.is_object() {
            return Err(format!("第 {} 项不是对象", index + 1));
        }
        let method = item
            .get_str("method")
            .ok_or_else(|| format!("第 {} 项缺 method 字段", index + 1))?;
        if method.trim().is_empty() {
            return Err(format!("第 {} 项的 method 是空串", index + 1));
        }
        calls.push(Call {
            method: method.to_string(),
            params: item.get("params").cloned(),
        });
    }
    Ok(calls)
}

/// 批量的 `--json` 产物：逐条结果数组。
///
/// 为什么不是一条信封：批量**有多条响应**，且各条 id 是 client 内部按序分配的。
/// 拼一个假信封（或猜 id）会输出一条引擎根本没发过的帧。这里给
/// `[{method, ok, result|error}]`，顺序与输入一致——够脚本消费，也不会撒谎。
fn batch_report(calls: &[Call], items: &[Result<Json, RpcError>]) -> Json {
    let mut out = Vec::with_capacity(calls.len());
    for (call, item) in calls.iter().zip(items.iter()) {
        let mut entry = Json::obj([("method", Json::string(call.method.clone()))]);
        match item {
            Ok(result) => {
                entry.set("ok", Json::bool(true));
                entry.set("result", result.clone());
            }
            Err(err) => {
                entry.set("ok", Json::bool(false));
                let mut error = Json::obj([
                    ("code", Json::int(err.code as i64)),
                    ("message", Json::string(err.message.clone())),
                ]);
                if let Some(data) = &err.data {
                    error.set("data", data.clone());
                }
                entry.set("error", error);
            }
        }
        out.push(entry);
    }
    Json::Arr(out)
}

fn cmd_repl(global: &Global) -> u8 {
    let mut client = match open_session(global) {
        Ok(client) => client,
        Err(code) => return code,
    };
    println!(
        "agentctl repl —— 已连上 {}。每行 `方法名 [JSON 参数]`，quit 退出。",
        global.addr()
    );
    let stdin = io::stdin();
    let code = loop {
        print!("agentctl> ");
        // 提示符没 flush 的话，管道/重定向下会看起来像"卡住了"
        if let Err(err) = io::stdout().flush() {
            eprintln!("[agentctl] 写不了 stdout：{err}");
            break EXIT_OK;
        }
        let mut line = String::new();
        match stdin.read_line(&mut line) {
            Ok(0) => {
                // EOF（Ctrl-Z / 管道结束）：当成 quit
                println!();
                break EXIT_OK;
            }
            Ok(_) => {}
            Err(err) => {
                eprintln!("[agentctl] 读 stdin 失败：{err}");
                break EXIT_OK;
            }
        }
        let text = line.trim();
        if text.is_empty() {
            continue;
        }
        match cli::parse_repl_line(text) {
            Ok(None) => break EXIT_OK,
            Ok(Some((method, params))) => {
                let outcome = verbose_call(&mut client, global, &method, params.as_ref());
                let id = client.last_request_id();
                match outcome {
                    Ok(result) => {
                        if global.json {
                            println!("{}", render::response_envelope(id, &result).stringify());
                        } else {
                            print!("{}", render::render_reply(&result));
                        }
                    }
                    Err(err) => {
                        // repl 里一次失败不该结束会话：打完整五项，继续下一行
                        if global.json {
                            println!("{}", render::error_envelope(Some(id), &err).stringify());
                        } else {
                            eprint!("{}", explain::render(&err));
                        }
                    }
                }
            }
            Err(message) => println!("[用法] {message}"),
        }
    };
    client.close();
    code
}

// ===========================================================================
// 错误出口：一个错误只有两个去处（stdout 的 JSON 帧 / stderr 的人读块）
// ===========================================================================

/// 引擎回来的错误（或本地调用期错误）。
///
/// 退出码由 [`explain::exit_code`] 决定：引擎回的 → 1，本地连接类 → 2，
/// 本地用法类（批量超上限）→ 3。
fn report_rpc(global: &Global, id: Option<i64>, err: &RpcError) -> u8 {
    if global.json {
        // 纪律 1：--json 时 stdout 只有 JSON，人读块一律去 stderr
        println!("{}", render::error_envelope(id, err).stringify());
    }
    eprint!("{}", explain::render(err));
    explain::exit_code(err)
}

/// 连不上 / 握手失败。
///
/// 这一类**没有**引擎帧可输出：WebSocket 都没建起来，或引擎在握手阶段就拒了。
/// 所以 `--json` 也不打帧（打一个自造的码等于撒谎），但会说清楚为什么。
fn hit_client_error(global: &Global, stage: &str, err: &ClientError) -> u8 {
    match err {
        ClientError::Rpc(rpc) => {
            if global.json {
                println!("{}", render::error_envelope(None, rpc).stringify());
            }
            eprintln!("（握手阶段：{stage}；引擎拒绝了 agent.hello，会话没建起来）");
            eprint!("{}", explain::render(rpc));
            EXIT_LINK
        }
        ClientError::Ws(ws) => {
            let name = if ws.is_timeout() {
                "ws_timeout"
            } else if ws.is_connection_lost() {
                "ws_closed"
            } else {
                "ws_failed"
            };
            // 首行不写 `stage`：连接层失败时人关心的是"哪个地址"，`stage` 是给
// --verbose 与握手被拒的场景用的，混在标题里只会让第一句话变长。
            eprintln!("[错误] 连不上引擎 {}", global.addr());
            if global.verbose {
                eprintln!("  stage     {stage}");
            }
            eprintln!("  code      无（本地连接层失败，不是引擎回的帧）");
            eprintln!("  name      {name}");
            eprintln!("  message   {ws}");
            eprintln!("  hint      确认引擎在跑、端口对（默认 4141）；没监听时 Windows 回 10061");
            eprintln!("  retry     maybe");
            eprintln!(
                "你现在该做什么：先确认引擎已启动并监听 {}，再 `agentctl hello --port <真端口>` 验证握手。",
                global.addr()
            );
            if global.json {
                eprintln!("（提示：连接层没有 JSON-RPC 帧，所以 --json 这次没有输出帧；端口通了才有帧）");
            }
            EXIT_LINK
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn hello_params_omit_requested_capabilities_unless_asked() {
        // 这条是整个工具最贵的坑：空数组 = 请求 ∩ 启动档 = 零能力位。
        // 所以"不限制"必须表现为**字段缺省**，不能是 []。
        let plain = hello_without_caps();
        assert!(plain.get("requested_capabilities").is_none());
        assert_eq!(plain.get_str("protocol_version"), Some("1"));
        assert_eq!(plain.get_str("client_name"), Some(cli::CLIENT_NAME));

        let asked = hello_with_caps(&["scene.read".to_string(), "engine.read".to_string()]);
        let caps = asked
            .get_array("requested_capabilities")
            .expect("显式申请时字段要在");
        assert_eq!(caps.len(), 2);
        assert_eq!(caps[0].as_str(), Some("scene.read"));
    }

    #[test]
    fn batch_file_parses_into_calls() {
        let calls = batch_calls(
            r#"[{"method":"tools.list","params":{"detail":"names"}},{"method":"agent.stats"}]"#,
        )
        .expect("两条合法请求");
        assert_eq!(calls.len(), 2);
        assert_eq!(calls[0].method, "tools.list");
        assert_eq!(
            calls[0].params.as_ref().and_then(|p| p.get_str("detail")),
            Some("names")
        );
        // 没有 params 的那条不能被强行塞一个 {}（引擎对"缺省"与"空对象"的处理可能不同）
        assert!(calls[1].params.is_none());
    }

    #[test]
    fn batch_file_rejects_wrong_shapes() {
        // 顶层不是数组
        assert!(batch_calls(r#"{"method":"x"}"#).is_err());
        // 空数组
        assert!(batch_calls("[]").is_err());
        // 有项缺 method
        let err = batch_calls(r#"[{"params":{}}]"#).unwrap_err();
        assert!(err.contains("method"), "{err}");
        // 根本不是 JSON
        assert!(batch_calls("{oops").is_err());
    }
}