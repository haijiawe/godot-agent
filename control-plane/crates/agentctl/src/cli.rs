//! 手写参数解析：子命令 + 全局选项 + 各子命令自己的选项。
//!
//! 为什么不用 clap：见 crate 根 Cargo.toml 顶部的说明（离线构建是硬约束）。
//! 手写的代价是选项表要自己维护，收益是**零依赖、错报文风可控**——
//! 用法错误的提示要直接告诉人下一步敲什么，而不是抛一段英文 usage。

use std::time::Duration;

use agenthost_client::json::Json;

/// 引擎默认监听的回环地址与端口（docs/05 §1；引擎侧 `--agent-port` 的默认值）。
pub const DEFAULT_HOST: &str = "127.0.0.1";
pub const DEFAULT_PORT: u16 = 4141;
/// 单次调用默认本地超时。比协议上限（30 s）短：调试时宁可早点报错，
/// 也不要在"引擎没反应"上干等半分钟。
pub const DEFAULT_TIMEOUT_MS: u64 = 10_000;
/// 握手时自报的客户端名。
pub const CLIENT_NAME: &str = "agentctl";

/// `tools.list` 的 detail 三档。
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Detail {
    /// 只回工具名（裸字符串数组）。
    Names,
    /// 回工具对象 + 参数数组（默认档）。
    Params,
    /// 与 params 同形；完整 JSON Schema 的正规入口是 `tools.schema`。
    Schema,
}

impl Detail {
    pub fn as_str(self) -> &'static str {
        match self {
            Detail::Names => "names",
            Detail::Params => "params",
            Detail::Schema => "schema",
        }
    }

    pub fn parse(s: &str) -> Result<Detail, String> {
        match s {
            "names" => Ok(Detail::Names),
            "params" => Ok(Detail::Params),
            "schema" => Ok(Detail::Schema),
            other => Err(format!(
                "--detail 只允许 names | params | schema，实际 {other:?}"
            )),
        }
    }
}

/// 所有子命令共享的选项。
#[derive(Debug, Clone)]
pub struct Global {
    pub host: String,
    pub port: u16,
    /// `--json`：原样输出，不排版、不加说明。
    pub json: bool,
    pub timeout_ms: u64,
    /// `--verbose`：请求/响应原文打到 stderr（stdout 只放结果）。
    pub verbose: bool,
    /// `--caps`：握手时申请的能力位。`None` = 一个都不限制（拿启动档全部）。
    pub caps: Option<Vec<String>>,
}

impl Default for Global {
    fn default() -> Self {
        Global {
            host: DEFAULT_HOST.to_string(),
            port: DEFAULT_PORT,
            json: false,
            timeout_ms: DEFAULT_TIMEOUT_MS,
            verbose: false,
            caps: None,
        }
    }
}

impl Global {
    /// `host:port`。IPv6 字面量要加方括号，否则 `::1:4141` 会被对端解析歪。
    pub fn addr(&self) -> String {
        if self.host.contains(':') && !self.host.starts_with('[') {
            format!("[{}]:{}", self.host, self.port)
        } else {
            format!("{}:{}", self.host, self.port)
        }
    }

    pub fn timeout(&self) -> Duration {
        Duration::from_millis(self.timeout_ms)
    }
}

/// 子命令。
#[derive(Debug, Clone)]
pub enum Command {
    /// 握手并打印 `agent.hello` 的结果。
    Hello,
    /// 调 `tools.list`。
    List(Detail),
    /// 调 `tools.call`。
    Call {
        tool: String,
        args: Json,
        dry_run: bool,
    },
    /// 调 `agent.stats`。
    Stats,
    /// 把文件里的 JSON 数组当成一条 JSON-RPC batch 发出去。
    Batch { file: String },
    /// 交互式：一行一个「方法名 + 参数」。
    Repl,
}

impl Command {
    pub fn name(&self) -> &'static str {
        match self {
            Command::Hello => "hello",
            Command::List(_) => "list",
            Command::Call { .. } => "call",
            Command::Stats => "stats",
            Command::Batch { .. } => "batch",
            Command::Repl => "repl",
        }
    }
}

/// 解析成功的产物。
pub enum Parsed {
    /// 打印帮助（`--help`，或跟在某个子命令后面看该命令的帮助）。
    Help(HelpTopic),
    /// 打印版本（`--version`）。
    Version,
    /// 真正要执行的命令。
    Run(Invocation),
}

#[derive(Debug, Clone)]
pub struct Invocation {
    pub global: Global,
    pub command: Command,
}

/// 帮助的主题：主帮助，或某个子命令的帮助。
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum HelpTopic {
    Main,
    Hello,
    List,
    Call,
    Stats,
    Batch,
    Repl,
}

impl HelpTopic {
    fn of(command_name: &str) -> HelpTopic {
        match command_name {
            "hello" => HelpTopic::Hello,
            "list" => HelpTopic::List,
            "call" => HelpTopic::Call,
            "stats" => HelpTopic::Stats,
            "batch" => HelpTopic::Batch,
            "repl" => HelpTopic::Repl,
            _ => HelpTopic::Main,
        }
    }

    pub fn text(self) -> &'static str {
        match self {
            HelpTopic::Main => HELP_MAIN,
            HelpTopic::Hello => HELP_HELLO,
            HelpTopic::List => HELP_LIST,
            HelpTopic::Call => HELP_CALL,
            HelpTopic::Stats => HELP_STATS,
            HelpTopic::Batch => HELP_BATCH,
            HelpTopic::Repl => HELP_REPL,
        }
    }
}

/// 解析过程中的子命令种类（先记种类，选项校验完再组装 [`Command`]）。
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum Kind {
    Hello,
    List,
    Call,
    Stats,
    Batch,
    Repl,
}

impl Kind {
    fn of(word: &str) -> Option<Kind> {
        match word {
            "hello" => Some(Kind::Hello),
            "list" => Some(Kind::List),
            "call" => Some(Kind::Call),
            "stats" => Some(Kind::Stats),
            "batch" => Some(Kind::Batch),
            "repl" => Some(Kind::Repl),
            _ => None,
        }
    }

    fn name(self) -> &'static str {
        match self {
            Kind::Hello => "hello",
            Kind::List => "list",
            Kind::Call => "call",
            Kind::Stats => "stats",
            Kind::Batch => "batch",
            Kind::Repl => "repl",
        }
    }

    /// 这个子命令接受哪些非全局选项（全局选项对所有子命令都成立）。
    fn own_options(self) -> &'static [&'static str] {
        match self {
            Kind::Hello | Kind::Stats | Kind::Repl => &[],
            Kind::List => &["--detail"],
            Kind::Call => &["--args", "--dry-run"],
            Kind::Batch => &["--file"],
        }
    }
}

/// 取一个选项后面的值。抽出来是因为手写解析里这个形状出现 7 次。
fn take_value(argv: &[String], i: &mut usize, what: &str) -> Result<String, String> {
    *i += 1;
    argv.get(*i)
        .cloned()
        .ok_or_else(|| format!("{what} 后面要跟一个值"))
}

/// 解析命令行（不含 argv[0]）。
///
/// 选项放在子命令前后都行：`agentctl --json list` 与 `agentctl list --json` 等价。
/// 为什么统一处理：人写命令时习惯差别很大，为这点自由让解析器按两个阶段跑很划算。
pub fn parse(argv: &[String]) -> Result<Parsed, String> {
    let mut global = Global::default();
    let mut kind: Option<Kind> = None;
    let mut positional: Vec<String> = Vec::new();
    let mut help = false;
    let mut version = false;
    // 记下出现过的**子命令专属**选项，最后按子命令校验：`hello --args '{}'` 是用法错误，
    // 而不是被静默忽略——静默忽略会让人以为参数生效了。
    // 全局选项（--host/--port/--caps/--timeout-ms/--json/--verbose）不记，
    // 它们对每个子命令都成立。
    let mut seen: Vec<&'static str> = Vec::new();
    let mut detail = Detail::Params;
    // 先只记下 --args 的**原文**，等 --help/--version 都处理完再解析：
    // 否则 `agentctl call --help --args x` 会因为 x 不是 JSON 而先报用法错误——
    // 人只是想看帮助，不该被自己的笔误挡在门外。
    let mut args_raw: Option<String> = None;
    let mut dry_run = false;
    let mut file: Option<String> = None;

    let mut i = 0;
    while i < argv.len() {
        let a = argv[i].as_str();
        match a {
            "-h" | "--help" => help = true,
            "-V" | "--version" => version = true,
            "--json" => global.json = true,
            "--verbose" => global.verbose = true,
            "--host" => global.host = take_value(argv, &mut i, "--host")?,
            "--port" => {
                let v = take_value(argv, &mut i, "--port")?;
                global.port = v
                    .parse::<u16>()
                    .map_err(|_| format!("--port 要 1..65535 的整数，实际 {v:?}"))?;
                if global.port == 0 {
                    return Err("--port 不能是 0".to_string());
                }
            }
            "--timeout-ms" => {
                let v = take_value(argv, &mut i, "--timeout-ms")?;
                global.timeout_ms = v
                    .parse::<u64>()
                    .map_err(|_| format!("--timeout-ms 要正整数，实际 {v:?}"))?;
                if global.timeout_ms == 0 {
                    return Err("--timeout-ms 必须大于 0（0 等于立刻超时）".to_string());
                }
            }
            "--caps" => {
                let v = take_value(argv, &mut i, "--caps")?;
                let list: Vec<String> = v
                    .split(',')
                    .map(str::trim)
                    .filter(|s| !s.is_empty())
                    .map(str::to_string)
                    .collect();
                if list.is_empty() {
                    return Err("--caps 不能为空（不限制就别传 --caps）".to_string());
                }
                global.caps = Some(list);
            }
            "--detail" => {
                let v = take_value(argv, &mut i, "--detail")?;
                detail = Detail::parse(&v)?;
                seen.push("--detail");
            }
            "--args" => {
                args_raw = Some(take_value(argv, &mut i, "--args")?);
                seen.push("--args");
            }
            "--dry-run" => {
                dry_run = true;
                seen.push("--dry-run");
            }
            "--file" => {
                file = Some(take_value(argv, &mut i, "--file")?);
                seen.push("--file");
            }
            other if other.starts_with('-') => {
                return Err(format!("不认识的选项：{other}（--help 看用法）"));
            }
            other => {
                if kind.is_none() {
                    kind = Some(Kind::of(other).ok_or_else(|| {
                        format!("不认识子命令：{other}（可选：hello/list/call/stats/batch/repl）")
                    })?);
                } else {
                    positional.push(other.to_string());
                }
            }
        }
        i += 1;
    }

    let name = kind.map(Kind::name).unwrap_or("");
    // 选项 × 子命令 的合法性检查放在最后：这样 `agentctl call --help --args x`
    // 依然能看到帮助（--help 先于校验返回），符合人的直觉。
    if help {
        return Ok(Parsed::Help(HelpTopic::of(name)));
    }
    if version && kind.is_none() {
        return Ok(Parsed::Version);
    }
    let kind = match kind {
        Some(k) => k,
        None => {
            return Err(
                "缺少子命令（hello/list/call/stats/batch/repl；--help 看完整用法）".to_string(),
            )
        }
    };
    for opt in &seen {
        if !kind.own_options().contains(opt) {
            return Err(format!(
                "{} 不接受 {}（该命令自己的选项：{}；--help 看用法）",
                kind.name(),
                opt,
                if kind.own_options().is_empty() {
                    "无".to_string()
                } else {
                    kind.own_options().join(" ")
                }
            ));
        }
    }

    let command = match kind {
        Kind::Hello => Command::Hello,
        Kind::List => Command::List(detail),
        Kind::Call => {
            if positional.is_empty() {
                return Err("call 要给工具名：agentctl call <tool> [--args '{}'] [--dry-run]"
                    .to_string());
            }
            if positional.len() > 1 {
                return Err(format!(
                    "call 只接受一个工具名，多出来的：{}",
                    positional[1..].join(" ")
                ));
            }
            // 到这里 --help/--version 已经返回过了，才轮到 --args 的内容校验
            let args = match &args_raw {
                Some(raw) => {
                    let parsed =
                        Json::parse(raw).map_err(|e| format!("--args 不是合法 JSON：{e}"))?;
                    if !parsed.is_object() {
                        return Err(
                            "--args 必须是 JSON 对象：tools.call 的 args 是对象，不是数组或标量"
                                .to_string(),
                        );
                    }
                    parsed
                }
                None => Json::object(),
            };
            Command::Call {
                tool: positional[0].clone(),
                args,
                dry_run,
            }
        }
        Kind::Stats => Command::Stats,
        Kind::Batch => Command::Batch {
            file: file.ok_or_else(|| "batch 要给 --file <路径>".to_string())?,
        },
        Kind::Repl => Command::Repl,
    };
    if !positional.is_empty() && kind != Kind::Call {
        return Err(format!("多出来的参数：{}", positional.join(" ")));
    }

    Ok(Parsed::Run(Invocation {
        global,
        command,
    }))
}

/// 解析 REPL 的一行输入。
///
/// 支持两种写法：
/// - `tools.list {"detail":"names"}` —— 方法名 + 参数（参数可省）
/// - `{"method":"tools.list","params":{...}}` —— 直接写请求对象
///
/// 返回 `Ok(None)` 表示"该退出了"（`quit` / `exit` / `q`）。
pub fn parse_repl_line(line: &str) -> Result<Option<(String, Option<Json>)>, String> {
    let text = line.trim();
    if text.eq_ignore_ascii_case("quit") || text.eq_ignore_ascii_case("exit") || text == "q" {
        return Ok(None);
    }
    if text.starts_with('{') {
        let value = Json::parse(text).map_err(|e| format!("不是合法 JSON：{e}"))?;
        let method = value
            .get_str("method")
            .ok_or_else(|| "JSON 请求对象里缺 method 字段".to_string())?
            .to_string();
        return Ok(Some((method, value.get("params").cloned())));
    }
    let mut parts = text.splitn(2, char::is_whitespace);
    let method = parts.next().unwrap_or("").trim().to_string();
    if method.is_empty() {
        return Err("缺方法名：写 `tools.list` 或 `tools.list {\"detail\":\"names\"}`".to_string());
    }
    let rest = parts.next().unwrap_or("").trim();
    if rest.is_empty() {
        return Ok(Some((method, None)));
    }
    let params = Json::parse(rest).map_err(|e| format!("参数不是合法 JSON：{e}"))?;
    Ok(Some((method, Some(params))))
}

const HELP_MAIN: &str = "\
agentctl —— 引擎工具面的调试命令行（不做传输：WebSocket 与握手全用 agenthost-client）

用法：
  agentctl <command> [options]

命令：
  hello          连上并发 agent.hello：session_id / 引擎 / 模式 / 能力位 / 工具数 / 上限
  list           调 tools.list，排成人读表（工具名 / tier / capability / 摘要 + 参数）
  call <tool>    调 tools.call，跑一个工具
  stats          调 agent.stats（引擎不支持时会明确告诉你，不会崩）
  batch          把 --file 里的 JSON 数组当成一条 JSON-RPC batch 发出去
  repl           交互式：一行一个「方法名 + 参数」，quit 退出

全局选项（放在命令前后都行）：
  --host <host>       引擎主机，默认 127.0.0.1
  --port <port>       引擎端口，默认 4141
  --caps <a,b,c>      握手申请的能力位（逗号分隔）。不传 = 不限制，拿启动档全部；
                      传了就必须每一条都在启动档里，否则整条 hello 被拒（capability_denied）
  --timeout-ms <n>    单次调用的本地超时，默认 10000
  --json              原样输出 JSON：不排版、不加中文说明（错误也走 JSON）
  --verbose           把每条请求/响应原文打到 stderr（stdout 只放结果）
  -h, --help          显示帮助；跟在子命令后面看该子命令的帮助
  -V, --version       显示版本

退出码：
  0  成功
  1  引擎返回错误（协议层或引擎业务层，具体看输出里的 code）
  2  连不上引擎，或握手被拒
  3  参数/用法错误（agentctl 自己拒绝执行）

例子：
  agentctl hello
  agentctl --caps scene.read,engine.read hello
  agentctl list --detail names
  agentctl list --detail schema
  agentctl call scene.tree.get --args '{\"root\":\"/root/Main\",\"limit\":50}'
  agentctl call scene.node.create --args '{\"parent\":\"/root/Main\",\"type\":\"Node3D\"}' --dry-run
  agentctl batch --file batch.json
  agentctl repl
";

const HELP_HELLO: &str = "\
agentctl hello —— 握手并把 agent.hello 的结果打出来

用法：
  agentctl hello [--host <h>] [--port <p>] [--caps a,b,c] [--json] [--verbose]

打什么：
  session_id      本次会话标识（是标识，不是密钥）
  engine.string   引擎版本串（唯一的「这是什么引擎」的正解；engine 对象里没有 version 键）
  mode            会话模式：read / write / …
  capabilities    本次会话真正拿到的能力位
  tool_count      当前会话可见工具数
  limits          max_batch_size / max_frame_bytes / max_request_timeout_ms

--caps 语义（协议规定，不做部分授予）：
  不传        → 拿启动档全部能力位
  传了        → 请求集合 ∩ 启动档；只要有一条不在启动档里，整条 hello 失败（capability_denied）
  所以：只申请你真正需要的。想看引擎到底开了多少，就别传 --caps。

退出码：0 成功；1 引擎拒绝；2 连不上/握手失败；3 用法错误
";

const HELP_LIST: &str = "\
agentctl list —— 调 tools.list，排成人读表

用法：
  agentctl list [--detail names|params|schema] [--host <h>] [--port <p>] [--json]

--detail 三档：
  names    只回工具名（最省，适合「有没有这个工具」）
  params   回工具对象 + 参数数组（默认；表后逐个工具列参数）
  schema   与 params 同形；完整 JSON Schema 的正规入口是 tools.schema

人读模式：表头用英文（NAME/TIER/CAPABILITY/SUMMARY），说明文字用中文放表下——
中英混排会让列宽对不齐。

退出码：0 成功；1 引擎返回错误；2 连不上/握手失败；3 用法错误
";

const HELP_CALL: &str = "\
agentctl call —— 调 tools.call

用法：
  agentctl call <tool> [--args '<json>'] [--dry-run] [--host <h>] [--port <p>] [--json]

  <tool>        工具名，例如 scene.tree.get（不是 JSON-RPC 方法名：
                scene.tree.get 是 tools.call 的 params.name，不是 method）
  --args        工具参数，JSON 对象，默认 {}
  --dry-run     只演练不落地。注意它在外层：params 里与 name/args 同级，
                不是塞进 args 里面

人读模式：先一行 ok / ms / undo_seq（有 dry_run 也一并给出），
再按字段逐行打印 result。--json 原样输出整条响应信封。

退出码：0 成功；1 引擎返回错误；2 连不上/握手失败；3 用法错误
";

const HELP_STATS: &str = "\
agentctl stats —— 调 agent.stats

用法：
  agentctl stats [--host <h>] [--port <p>] [--json] [--verbose]

引擎侧可能根本没实现这个方法（回 method_not_found）。
那不是 agentctl 的问题：这里会把它当普通错误原样展示，退出码 1，不会崩。

退出码：0 成功；1 引擎返回错误；2 连不上/握手失败；3 用法错误
";

const HELP_BATCH: &str = "\
agentctl batch —— 把文件里的 JSON 数组当成一条 JSON-RPC batch 发出去

用法：
  agentctl batch --file <路径> [--host <h>] [--port <p>] [--json]

文件格式：一个 JSON 数组，每项最少要有 method，可选 params：
  [
    {\"method\":\"tools.list\",\"params\":{\"detail\":\"names\"}},
    {\"method\":\"agent.stats\"}
  ]

为什么单独留一条命令：协议层 batch（一条数组帧、按序执行、逐条独立成败）
在真机上从来没实测过。这条命令就是拿来做这件事的。
上限 64 条（引擎 hello 的 limits.max_batch_size 可能更小）。
人读模式逐条打印 index / method / 成败摘要；--json 打逐条结果数组。

退出码：0 全部成功；1 有任意一条失败；2 连不上/握手失败；3 用法错误
";

const HELP_REPL: &str = "\
agentctl repl —— 交互式调试

用法：
  agentctl repl [--host <h>] [--port <p>] [--caps a,b,c] [--json] [--verbose]

提示符 agentctl> ，每行两种写法：
  tools.list {\"detail\":\"names\"}
  {\"method\":\"tools.call\",\"params\":{\"name\":\"scene.tree.get\",\"args\":{}}}
输入 quit（或 exit / q）退出；Ctrl-C 直接杀进程也行。

握手只做一次，之后的每行复用同一个会话——所以 repl 里能观察到
「连续调用下会话状态怎么变」（句柄会不会失效、撤销栈怎么长）。
回包用人读格式打印；错误打完整五项（code/name/message/hint/retry）+ 建议。

退出码：0 退出；2 连不上/握手失败；3 用法错误
";

#[cfg(test)]
mod tests {
    use super::*;

    fn argv(items: &[&str]) -> Vec<String> {
        items.iter().map(|s| s.to_string()).collect()
    }

    fn run(items: &[&str]) -> Result<Invocation, String> {
        match parse(&argv(items))? {
            Parsed::Run(inv) => Ok(inv),
            Parsed::Help(_) => Err("返回了帮助而不是命令".to_string()),
            Parsed::Version => Err("返回了版本而不是命令".to_string()),
        }
    }

    #[test]
    fn defaults_and_addr_shape() {
        let inv = run(&["hello"]).expect("hello 应该能解析");
        assert_eq!(inv.global.host, "127.0.0.1");
        assert_eq!(inv.global.port, DEFAULT_PORT);
        assert_eq!(inv.global.timeout_ms, DEFAULT_TIMEOUT_MS);
        assert_eq!(inv.global.addr(), "127.0.0.1:4141");
        assert!(inv.global.caps.is_none());
        assert!(!inv.global.json);
        // IPv6 字面量必须带方括号，否则 host:port 拼出来是歧义的
        let mut v6 = Global::default();
        v6.host = "::1".to_string();
        assert_eq!(v6.addr(), "[::1]:4141");
    }

    #[test]
    fn call_args_json_failure_is_a_usage_error() {
        let err = run(&["call", "scene.tree.get", "--args", "{oops"]).unwrap_err();
        assert!(err.contains("--args"), "错误里要提到是哪个选项：{err}");
        assert!(err.contains("JSON"), "错误里要说清是 JSON 解析失败：{err}");
        // 合法 JSON 但不是对象：tools.call 的 args 必须是对象
        let err = run(&["call", "scene.tree.get", "--args", "[1,2]"]).unwrap_err();
        assert!(err.contains("对象"), "数组要明确拒绝：{err}");
    }

    #[test]
    fn options_are_checked_against_their_command() {
        // --detail 只属于 list
        let err = run(&["hello", "--detail", "names"]).unwrap_err();
        assert!(err.contains("hello"), "{err}");
        assert!(err.contains("--detail"), "{err}");
        // --args 只属于 call（容易写错的地方：以为所有命令都能带参数）
        let err = run(&["stats", "--args", "{}"]).unwrap_err();
        assert!(err.contains("--args"), "{err}");
        // 未知子命令、未知选项、缺子命令都要有明确报错
        assert!(run(&["nope"]).unwrap_err().contains("不认识子命令"));
        assert!(run(&["hello", "--nope"]).unwrap_err().contains("不认识的选项"));
        assert!(run(&[]).unwrap_err().contains("缺少子命令"));
    }

    #[test]
    fn help_and_version_win_over_validation() {
        // `call --help --args x` 应该看到帮助，而不是先被 --args 校验拦下
        assert!(matches!(
            parse(&argv(&["call", "--help", "--args", "x"])),
            Ok(Parsed::Help(HelpTopic::Call))
        ));
        assert!(matches!(
            parse(&argv(&["--help"])),
            Ok(Parsed::Help(HelpTopic::Main))
        ));
        assert!(matches!(
            parse(&argv(&["--version"])),
            Ok(Parsed::Version)
        ));
    }

    #[test]
    fn repl_lines_accept_method_and_request_object() {
        let (method, params) = parse_repl_line("tools.list {\"detail\":\"names\"}")
            .unwrap()
            .expect("不是退出");
        assert_eq!(method, "tools.list");
        assert_eq!(params.unwrap().get_str("detail"), Some("names"));

        let (method, params) = parse_repl_line("agent.stats").unwrap().expect("不是退出");
        assert_eq!(method, "agent.stats");
        assert!(params.is_none());

        let (method, params) =
            parse_repl_line("{\"method\":\"tools.call\",\"params\":{\"name\":\"x\"}}")
                .unwrap()
                .expect("不是退出");
        assert_eq!(method, "tools.call");
        assert_eq!(params.unwrap().get_str("name"), Some("x"));

        assert!(parse_repl_line("quit").unwrap().is_none());
        assert!(parse_repl_line("tools.list {oops").is_err());
    }
}