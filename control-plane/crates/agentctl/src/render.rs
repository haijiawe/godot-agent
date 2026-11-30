//! 人读排版：表格、字段、各种结果页，以及 `--json` 用的信封重建。
//!
//! 两条输出纪律（src/README.md）：
//! 1. `--json` 必须原样：这个模块**不参与** `--json` 路径，那条路上只走
//!    `Json::stringify()` 与 [`response_envelope`] / [`error_envelope`]。
//! 2. 人读模式才排版，而且排版只为了**看得清**，不为了好看。
//!
//! 表格对齐的老问题：中文在终端里占两个字符宽，`str::len()` 按字节算、`chars().count()`
//! 按码位算，两者都会让含中文的列错位。这里的 [`width`] 按**显示宽度**算，
//! 并且规定**表头只写英文/数字**——中英混排时任何宽度算法都会出现"看起来差一格"，
//! 索性不让它出现；中文说明一律放在表格下方。

use agenthost_client::json::Json;
use agenthost_client::rpc::RpcError;
use agenthost_protocol::JSONRPC_VERSION;

use crate::cli::Detail;

/// 一个字符在终端里占几格。
///
/// 只覆盖东亚宽字符的常用区段：CJK 汉字、假名、谚文、全角标点、以及 emoji。
/// 不追求 Unicode EastAsianWidth 的完整实现——这个工具的表头是英文，
/// 中文只出现在最后一列（不需要补齐），所以这里的精度够用，且不必引 unicode-width。
fn char_width(c: char) -> usize {
    let u = c as u32;
    let wide = matches!(u,
        0x1100..=0x115F      // 谚文字母
        | 0x2E80..=0x303E    // CJK 部首、标点
        | 0x3041..=0x33FF    // 假名、CJK 兼容
        | 0x3400..=0x4DBF    // CJK 扩展 A
        | 0x4E00..=0x9FFF    // CJK 基本区
        | 0xA000..=0xA4CF    // 彝文
        | 0xAC00..=0xD7A3    // 谚文音节
        | 0xF900..=0xFAFF    // CJK 兼容表意
        | 0xFE30..=0xFE6F    // CJK 兼容形式
        | 0xFF00..=0xFF60    // 全角 ASCII
        | 0xFFE0..=0xFFE6    // 全角符号
        | 0x1F300..=0x1F64F  // emoji
        | 0x1F900..=0x1F9FF
        | 0x20000..=0x3FFFD  // CJK 扩展 B 及以后
    );
    if wide {
        2
    } else {
        1
    }
}

/// 字符串的显示宽度（终端格数）。
pub fn width(s: &str) -> usize {
    s.chars().map(char_width).sum()
}

/// 右侧补空格到 `target` 格。已经够宽就原样返回（不截断：截断会让信息丢失，
/// 表格宽一点比丢字段好）。
fn pad(s: &str, target: usize) -> String {
    let w = width(s);
    if w >= target {
        return s.to_string();
    }
    let mut out = String::with_capacity(s.len() + (target - w));
    out.push_str(s);
    for _ in 0..(target - w) {
        out.push(' ');
    }
    out
}

fn render_line(cells: &[String], widths: &[usize], last: usize) -> String {
    let mut line = String::new();
    for (i, cell) in cells.iter().enumerate() {
        if i == last {
            line.push_str(cell);
        } else {
            // +2 是列间距：两格在终端里最容易看出列边界
            line.push_str(&pad(cell, widths[i] + 2));
        }
    }
    line.push('\n');
    line
}

/// 排一张表。最后一列不补齐（行尾空格没有意义，还会让 `grep -n` 的输出难看）。
pub fn table(headers: &[&str], rows: &[Vec<String>]) -> String {
    let last = headers.len().saturating_sub(1);
    let mut widths: Vec<usize> = headers.iter().map(|h| width(h)).collect();
    for row in rows {
        for i in 0..last {
            if let Some(cell) = row.get(i) {
                widths[i] = widths[i].max(width(cell));
            }
        }
    }
    let header_cells: Vec<String> = headers.iter().map(|h| h.to_string()).collect();
    let mut out = render_line(&header_cells, &widths, last);
    for row in rows {
        // 行比表头短时补空串，避免越界；长出来的列丢弃（表头定义列集）
        let cells: Vec<String> = (0..headers.len())
            .map(|i| row.get(i).cloned().unwrap_or_default())
            .collect();
        out.push_str(&render_line(&cells, &widths, last));
    }
    out
}

/// 把一个值压成一行：字符串去掉 JSON 的引号转义（表格里读着舒服），
/// 其它类型直接用紧凑 JSON。
pub fn cell(value: &Json) -> String {
    match value {
        Json::Str(s) => s.replace('\n', "\\n").replace('\r', ""),
        Json::Null => "null".to_string(),
        other => other.stringify(),
    }
}

/// 摘要：太长就截断，给批量结果这种"一眼看个大概"的场景用。
pub fn brief(value: &Json, max: usize) -> String {
    let text = value.stringify();
    if text.chars().count() <= max {
        return text;
    }
    let kept: String = text.chars().take(max).collect();
    format!("{kept}…")
}

fn indent(text: &str, prefix: &str) -> String {
    let mut out = String::new();
    for line in text.lines() {
        out.push_str(prefix);
        out.push_str(line);
        out.push('\n');
    }
    out
}

/// 按字段逐行打印任意 JSON。
///
/// 对象 → `key: value` 每行一条；嵌套对象再缩进一层；数组压成一行
/// （`[3 项] [...]`），因为调试时最常见的数组是"路径列表"，压行更好扫。
pub fn fields(value: &Json, prefix: &str) -> String {
    match value {
        Json::Obj(pairs) => {
            if pairs.is_empty() {
                return format!("{prefix}（空对象）\n");
            }
            let mut out = String::new();
            for (key, v) in pairs {
                match v {
                    Json::Obj(inner) if !inner.is_empty() => {
                        out.push_str(&format!("{prefix}{key}:\n"));
                        out.push_str(&fields(v, &format!("{prefix}  ")));
                    }
                    Json::Arr(items) if !items.is_empty() => {
                        out.push_str(&format!(
                            "{prefix}{key}: [{} 项] {}\n",
                            items.len(),
                            brief(v, 160)
                        ));
                    }
                    _ => out.push_str(&format!("{prefix}{key}: {}\n", cell(v))),
                }
            }
            out
        }
        Json::Arr(items) => {
            if items.is_empty() {
                return format!("{prefix}（空数组）\n");
            }
            let mut out = String::new();
            for (i, item) in items.iter().enumerate() {
                out.push_str(&format!("{prefix}[{i}] {}\n", cell(item)));
            }
            out
        }
        other => format!("{prefix}{}\n", cell(other)),
    }
}

/// `agent.hello` 结果的展示。
///
/// 为什么单独写一个而不是用 [`fields`]：这个结果的键名（`engine.string`、
/// `limits.max_batch_size`）正是人最需要一眼看到的，交给通用渲染会被压成
/// 一行或多行嵌套。这里手工对齐成两列，值是什么就是什么。
pub fn render_hello(result: &Json) -> String {
    let missing = "（引擎没给）";
    let mut out = String::new();
    let push = |out: &mut String, label: &str, value: String| {
        out.push_str(&format!("{label:<15} {value}\n"));
    };

    push(
        &mut out,
        "session_id",
        result.get_str("session_id").unwrap_or(missing).to_string(),
    );

    let engine = result.get("engine");
    // engine.string 是"这是什么引擎"的正解。真引擎的 engine 对象里**没有** version 键
    // （版本串拼在 string 里），所以这里要兜底，而不是直接 get_str("version")。
    let engine_string = engine
        .and_then(|e| e.get_str("string"))
        .or_else(|| engine.and_then(|e| e.get_str("version")))
        .unwrap_or(missing)
        .to_string();
    push(&mut out, "engine.string", engine_string);
    if let Some(e) = engine {
        let mut extras = Vec::new();
        for key in ["status", "build", "platform"] {
            if let Some(v) = e.get_str(key) {
                extras.push(format!("{key}={v}"));
            }
        }
        if let Some(headless) = e.get_bool("headless") {
            extras.push(format!("headless={headless}"));
        }
        if !extras.is_empty() {
            push(&mut out, "engine", extras.join("  "));
        }
    }
    push(
        &mut out,
        "mode",
        result.get_str("mode").unwrap_or(missing).to_string(),
    );

    let caps: Vec<String> = result
        .get_array("capabilities")
        .map(|list| {
            list.iter()
                .map(|c| c.as_str().unwrap_or("?").to_string())
                .collect()
        })
        .unwrap_or_default();
    if caps.is_empty() {
        push(
            &mut out,
            "capabilities",
            "（空：会话零能力位，所有工具都不可见——检查 --caps 是否请求了启动档没有的位）"
                .to_string(),
        );
    } else {
        push(
            &mut out,
            "capabilities",
            format!("{} 个：{}", caps.len(), caps.join(", ")),
        );
    }

    match result.get_i64("tool_count") {
        Some(n) => push(&mut out, "tool_count", n.to_string()),
        None => push(&mut out, "tool_count", missing.to_string()),
    }
    if let Some(etag) = result.get_str("tools_etag") {
        push(&mut out, "tools_etag", etag.to_string());
    }

    match result.get("limits") {
        Some(limits) => {
            let mut parts = Vec::new();
            for key in [
                "max_batch_size",
                "max_frame_bytes",
                "max_request_timeout_ms",
            ] {
                if let Some(v) = limits.get(key) {
                    parts.push(format!("{key}={}", cell(v)));
                }
            }
            push(
                &mut out,
                "limits",
                if parts.is_empty() {
                    missing.to_string()
                } else {
                    parts.join("  ")
                },
            );
        }
        None => push(&mut out, "limits", missing.to_string()),
    }

    out.push_str("\n说明：capabilities 是本次会话真正拿到的位（请求集合 ∩ 启动档）；\n");
    out.push_str("      工具数少于预期时，先比这里的能力位与 `agentctl list` 的结果。\n");
    out
}

/// `tools.list` 结果的人读页。
pub fn render_tools_page(result: &Json, detail: Detail) -> String {
    let mut out = String::new();
    if result.get_bool("unchanged") == Some(true) {
        out.push_str(&format!(
            "工具清单没变（etag {}）。\n",
            result.get_str("etag").unwrap_or("？")
        ));
        return out;
    }
    let tools = match result.get_array("tools") {
        Some(tools) => tools,
        None => {
            out.push_str("引擎没回 tools 字段，原样给出：\n");
            out.push_str(&result.stringify());
            out.push('\n');
            return out;
        }
    };
    let count = result
        .get_i64("count")
        .unwrap_or(tools.len() as i64);
    let etag = result.get_str("etag").unwrap_or("？");
    out.push_str(&format!(
        "共 {count} 个工具（detail={}，etag={etag}）\n\n",
        detail.as_str()
    ));

    match detail {
        Detail::Names => {
            for tool in tools {
                if let Some(name) = tool.as_str() {
                    out.push_str(&format!("  {name}\n"));
                } else if let Some(name) = tool.get_str("name") {
                    out.push_str(&format!("  {name}\n"));
                }
            }
            out.push_str("\n说明：names 档只有名字，省字节但不含 tier/capability；");
            out.push_str("要看能力位就用 --detail params。\n");
            return out;
        }
        Detail::Params | Detail::Schema => {
            let mut rows: Vec<Vec<String>> = Vec::new();
            let mut tools_ref: Vec<(&str, &Json)> = Vec::new();
            for tool in tools {
                let name = tool.get_str("name").unwrap_or("(无名)");
                rows.push(vec![
                    name.to_string(),
                    tool.get_str("tier").unwrap_or("-").to_string(),
                    tool.get_str("capability").unwrap_or("-").to_string(),
                    tool.get_str("summary").unwrap_or("").to_string(),
                ]);
                tools_ref.push((name, tool));
            }
            out.push_str(&table(
                &["NAME", "TIER", "CAPABILITY", "SUMMARY"],
                &rows,
            ));
            out.push('\n');

            for (name, tool) in &tools_ref {
                out.push_str(&format!("{name} 的参数：\n"));
                out.push_str(&render_params(tool));
                // 工具级别的元信息只在 params/schema 档有，顺带说一下
                let mut flags = Vec::new();
                if tool.get_bool("undo") == Some(true) {
                    flags.push("undo");
                }
                if tool.get_bool("dry_run") == Some(true) {
                    flags.push("dry_run");
                }
                if tool.get_bool("async") == Some(true) {
                    flags.push("async");
                }
                if !flags.is_empty() {
                    out.push_str(&format!("  支持：{}\n", flags.join(" / ")));
                }
                out.push('\n');
            }

            out.push_str("说明：TIER 是工具的风险档；CAPABILITY 是调用它需要的能力位");
            out.push_str("（缺了就回 capability_denied）。REQ 是必填/可选，DEFAULT 只在引擎真声明了默认值时出现。\n");
            if detail == Detail::Schema {
                out.push_str(
                    "      schema 档与 params 同形（引擎按契约暂时省略 schema 字段）；\
                     完整 JSON Schema 的正规入口是 tools.schema。\n",
                );
            }
        }
    }
    out
}

/// 一个工具的 params 表。
fn render_params(tool: &Json) -> String {
    let params = match tool.get_array("params") {
        Some(params) => params,
        None => return "  （引擎没给 params 字段）\n".to_string(),
    };
    if params.is_empty() {
        return "  （无参数）\n".to_string();
    }
    let mut rows: Vec<Vec<String>> = Vec::new();
    for param in params {
        let required = if param.get_bool("required") == Some(true) {
            "必填"
        } else {
            "可选"
        };
        let default = param
            .get("default")
            .map(|v| cell(v))
            .unwrap_or_else(|| "-".to_string());
        let range = match (param.get("min"), param.get("max")) {
            (Some(min), Some(max)) => format!("{}..{}", cell(min), cell(max)),
            (Some(min), None) => format!(">={}", cell(min)),
            (None, Some(max)) => format!("<={}", cell(max)),
            (None, None) => "-".to_string(),
        };
        let values = match param.get_array("values") {
            Some(values) if !values.is_empty() => values
                .iter()
                .map(|v| cell(v))
                .collect::<Vec<_>>()
                .join("|"),
            _ => "-".to_string(),
        };
        rows.push(vec![
            param.get_str("name").unwrap_or("?").to_string(),
            param.get_str("type").unwrap_or("?").to_string(),
            required.to_string(),
            default,
            range,
            values,
            param.get_str("description").unwrap_or("").to_string(),
        ]);
    }
    let table_text = table(
        &["NAME", "TYPE", "REQ", "DEFAULT", "RANGE", "VALUES", "DESC"],
        &rows,
    );
    indent(&table_text, "  ")
}

/// `tools.call` 结果的展示：先一行 `ok / ms / undo_seq`，再逐字段。
pub fn render_call_result(result: &Json) -> String {
    let mut out = String::new();
    let ok = match result.get_bool("ok") {
        Some(true) => "true",
        Some(false) => "false",
        None => "?",
    };
    let ms = result
        .get_i64("ms")
        .map(|v| v.to_string())
        .unwrap_or_else(|| "?".to_string());
    let undo = result
        .get_i64("undo_seq")
        .map(|v| v.to_string())
        .unwrap_or_else(|| "-".to_string());
    out.push_str(&format!("ok={ok}  ms={ms}  undo_seq={undo}"));
    if let Some(dry) = result.get_bool("dry_run") {
        out.push_str(&format!("  dry_run={dry}"));
    }
    out.push('\n');

    let known = ["ok", "ms", "undo_seq", "dry_run"];
    match result.as_object() {
        Some(pairs) => {
            for (key, value) in pairs {
                if known.contains(&key.as_str()) {
                    continue;
                }
                if key == "result" {
                    out.push_str("result:\n");
                    out.push_str(&indent(&fields(value, ""), "  "));
                } else {
                    out.push_str(&format!("{key}: {}\n", cell(value)));
                }
            }
        }
        // 不是对象就别硬排版了：原样给，免得"整理"出一个假结构
        None => out.push_str(&fields(result, "")),
    }
    out
}

/// REPL 里的一条回包：不带 `ok/ms` 假设（那条命令可能是任意方法）。
pub fn render_reply(result: &Json) -> String {
    fields(result, "")
}

/// 重建成功响应的信封（`--json` 用）。
///
/// 为什么要重建：client 的 `call` 只把 `result` 交出来，`id` 在 `Client::last_request_id`
/// 里。`--json` 的纪律是"原样输出"，所以这里必须把信封拼回协议形状，
/// 而不是只打一个裸的 result（那样调用方拿到的就不是一条 JSON-RPC 响应了）。
pub fn response_envelope(id: i64, result: &Json) -> Json {
    Json::obj([
        ("jsonrpc", Json::string(JSONRPC_VERSION)),
        ("id", Json::Int(id)),
        ("result", result.clone()),
    ])
}

/// 重建错误响应的信封（`--json` 用）。形状严格按协议：`error` 里只有
/// `code` / `message` / 可选 `data`。**不**往里塞 name/retry——那是本地表算出来的，
/// 塞进去就成了一条引擎从未发出的帧。
///
/// `id` 是 `Option`：本地连接层失败时没有请求 id，协议里这时 `id` 就是 `null`
/// （与"请求无法解析"的响应用同一个约定），不能编一个数字出来。
pub fn error_envelope(id: Option<i64>, err: &RpcError) -> Json {
    let mut error = Json::obj([
        ("code", Json::int(err.code as i64)),
        ("message", Json::string(err.message.clone())),
    ]);
    if let Some(data) = &err.data {
        error.set("data", data.clone());
    }
    Json::obj([
        ("jsonrpc", Json::string(JSONRPC_VERSION)),
        (
            "id",
            match id {
                Some(id) => Json::Int(id),
                None => Json::Null,
            },
        ),
        ("error", error),
    ])
}

#[cfg(test)]
mod tests {
    use super::*;
    use agenthost_protocol::ErrorCode;

    #[test]
    fn width_counts_cjk_as_two_cells() {
        assert_eq!(width("abc"), 3);
        assert_eq!(width("中文"), 4);
        assert_eq!(width("a中b"), 4);
        assert_eq!(width(""), 0);
        // 补齐到目标宽度后，显示宽度必须正好等于目标——这是表格对齐的根
        assert_eq!(width(&pad("中文", 10)), 10);
        assert_eq!(width(&pad("abcdef", 4)), 6); // 已经够宽：不截断
    }

    #[test]
    fn table_columns_line_up_in_display_width() {
        // 行里混中文，但表头是英文：验证前两列（需要补齐的列）对齐
        let rows = vec![
            vec!["a".to_string(), "read".to_string(), "很长的中文摘要一".to_string()],
            vec!["bbb".to_string(), "write".to_string(), "短".to_string()],
        ];
        let text = table(&["NAME", "TIER", "SUMMARY"], &rows);
        let lines: Vec<&str> = text.lines().collect();
        // 只看前两列：每行在 "SUMMARY" 之前的部分宽度应当一致
        let prefix_width = lines[0].find("SUMMARY").unwrap();
        assert_eq!(lines[0][..prefix_width].len(), prefix_width);
        for line in &lines {
            let cut = line.len().min(prefix_width);
            assert_eq!(width(&line[..cut]), prefix_width, "行没对齐：{line:?}");
        }
    }

    #[test]
    fn call_result_puts_ok_ms_undo_on_the_first_line() {
        let result = Json::obj([
            ("ok", Json::bool(true)),
            ("ms", Json::int(12)),
            ("undo_seq", Json::int(7)),
            ("result", Json::obj([("path", Json::string("/root/Main"))])),
        ]);
        let text = render_call_result(&result);
        let first = text.lines().next().unwrap();
        assert!(first.contains("ok=true"), "{text}");
        assert!(first.contains("ms=12"), "{text}");
        assert!(first.contains("undo_seq=7"), "{text}");
        assert!(text.contains("result:"));
        assert!(text.contains("/root/Main"));
    }

    #[test]
    fn envelopes_keep_the_protocol_shape() {
        let id = 9;
        let ok = response_envelope(id, &Json::obj([("count", Json::int(3))]));
        assert_eq!(ok.get_str("jsonrpc"), Some(JSONRPC_VERSION));
        assert_eq!(ok.get_i64("id"), Some(id));
        assert_eq!(ok.get("result").and_then(|v| v.get_i64("count")), Some(3));

        let err = RpcError {
            code: ErrorCode::CapabilityDenied.wire_code(),
            message: ErrorCode::CapabilityDenied.message().to_string(),
            hint: None,
            data: Some(Json::obj([("missing", Json::Arr(vec![Json::string("x")]))])),
            local: false,
            needs_handshake: false,
        };
        let bad = error_envelope(Some(id), &err);
        assert_eq!(bad.get_str("jsonrpc"), Some(JSONRPC_VERSION));
        assert_eq!(bad.get_i64("id"), Some(id));
        let error = bad.get("error").expect("error 对象");
        assert_eq!(
            error.get_i64("code"),
            Some(ErrorCode::CapabilityDenied.wire_code() as i64)
        );
        // 只有 code/message/data 三键：不许把本地的 name/retry 混进帧里
        assert_eq!(error.as_object().map(|p| p.len()), Some(3));
    }
}