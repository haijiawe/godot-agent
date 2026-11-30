//! 工具 schema：`specs/tools/*.toml` 的 Rust 投影 + JSON Schema 渲染。
//!
//! 这个 crate 的职责只有两件，别的都不该进来：
//!
//! 1. **承载体**：`tools_gen`（生成物，`tools/gen-schema.py` 产出）把 114 个工具的契约
//!    变成静态表。要改契约改 toml，不要改生成物。
//! 2. **渲染**：把契约渲染成 MCP 的 `inputSchema`（JSON Schema draft-07 片段）。
//!
//! 零依赖：JSON 是手写的。理由不是"省一个包"，而是（a）构建机可能没网，
//! （b）schema 输出的每个字节都要能对着 `specs/tools/*.toml` 解释，
//! （c）serde 的 `Option::is_none` 默认行为会把 `null`/缺字段搞混，而这里必须精确。
//!
//! 为什么 `namespace` 取「名字首段」而不是「定义文件的 namespace」：
//! `resource.toml` 里住着 `fs.read` / `engine.info` / `render.screenshot`，`scene.toml`
//! 里住着 `editor.undo` / `editor.selection.get`。跨文件是刻意的（一个文件 = 一组一起读的
//! 工具），而 agent 看见的、`tools.list` 分组的、MCP 客户端索引的，都是**名字**。
//! 定义文件放在 `ToolDef::source` 里，回答"改契约去哪个文件"。

// 文件名带 `.gen` 是为了让"这是生成物"一眼可辨（check-layout.py 也按这个标记豁免
// 硬编码字面量检查）。Rust 的模块名不能带点，所以用 #[path] 把 tools.gen.rs 挂成
// 模块 tools_gen —— 生成器只写数据文件，路径映射由这里手写，两边都不会跑偏。
#[path = "tools.gen.rs"]
pub mod tools_gen;

pub use tools_gen::{find, ParamSpec, ParamTy, ReturnsSpec, ToolDef, TOOLS};

/// 全部工具（按名字升序）。
pub fn all() -> &'static [ToolDef] {
    TOOLS
}

/// 按命名空间（名字首段）过滤。
pub fn by_namespace(ns: &str) -> Vec<&'static ToolDef> {
    TOOLS.iter().filter(|t| t.namespace == ns).collect()
}

/// 按层级（T1 / T2 / T3）过滤。
pub fn by_tier(tier: &str) -> Vec<&'static ToolDef> {
    TOOLS.iter().filter(|t| t.tier == tier).collect()
}

/// 出现过的命名空间，升序去重。
pub fn namespaces() -> Vec<&'static str> {
    let mut v: Vec<&'static str> = TOOLS.iter().map(|t| t.namespace).collect();
    v.sort_unstable();
    v.dedup();
    v
}

/// 工具总数（114 是 specs 的现状，不是硬编码的期望值 —— 测试里才对账）。
pub fn count() -> usize {
    TOOLS.len()
}

/// 把 JSON 字符串字面量转义。中文原样保留（输出是 UTF-8）。
fn json_escape(s: &str) -> String {
    let mut out = String::with_capacity(s.len() + 2);
    for ch in s.chars() {
        match ch {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            c if (c as u32) < 0x20 => out.push_str(&format!("\\u{:04x}", c as u32)),
            c => out.push(c),
        }
    }
    out
}

fn json_string(s: &str) -> String {
    format!("\"{}\"", json_escape(s))
}

/// 一个参数的 JSON Schema 片段（不含外层 `"name":`）。
fn param_schema(p: &ParamSpec) -> String {
    let mut parts: Vec<String> = Vec::new();

    // 线上类型。handle / path 在线上都是字符串，真正的校验靠引擎侧参数表；
    // `x-agenthost-type` 是给 MCP 客户端和调试工具看的（前缀 x- 表示可忽略的扩展键）。
    match p.ty {
        ParamTy::String => parts.push("\"type\":\"string\"".to_string()),
        ParamTy::Int => parts.push("\"type\":\"integer\"".to_string()),
        ParamTy::Float => parts.push("\"type\":\"number\"".to_string()),
        ParamTy::Bool => parts.push("\"type\":\"boolean\"".to_string()),
        ParamTy::Array => parts.push("\"type\":\"array\"".to_string()),
        ParamTy::Object => parts.push("\"type\":\"object\"".to_string()),
        ParamTy::Handle => {
            parts.push("\"type\":\"string\"".to_string());
            parts.push("\"x-agenthost-type\":\"handle\"".to_string());
        }
        ParamTy::Path => {
            parts.push("\"type\":\"string\"".to_string());
            parts.push("\"x-agenthost-type\":\"path\"".to_string());
        }
        ParamTy::Enum => {
            parts.push("\"type\":\"string\"".to_string());
            let vals: Vec<String> = p.values.iter().map(|v| json_string(v)).collect();
            parts.push(format!("\"enum\":[{}]", vals.join(",")));
        }
    }

    if let Some(mn) = p.min {
        parts.push(format!("\"minimum\":{mn}"));
    }
    if let Some(mx) = p.max {
        parts.push(format!("\"maximum\":{mx}"));
    }
    // default_json 已经是合法 JSON 文本（int 2 / bool false / string "x"），原样插入，
    // 绝不能再包一层引号 —— 那样 `2` 会变成 `"2"`，客户端会当字符串优化掉。
    if let Some(dj) = p.default_json {
        parts.push(format!("\"default\":{dj}"));
    }
    parts.push(format!("\"description\":{}", json_string(p.description)));

    format!("{{{}}}", parts.join(","))
}

/// 一个工具完整的 `inputSchema`（MCP `tools/call` 的 `inputSchema` 字段直接用这个）。
pub fn schema_for(t: &ToolDef) -> String {
    let mut props: Vec<String> = Vec::new();
    let mut required: Vec<String> = Vec::new();
    for p in t.params {
        props.push(format!("{}:{}", json_string(p.name), param_schema(p)));
        if p.required {
            required.push(json_string(p.name));
        }
    }

    let mut parts: Vec<String> = Vec::new();
    parts.push("\"$schema\":\"http://json-schema.org/draft-07/schema#\"".to_string());
    parts.push(format!("\"title\":{}", json_string(t.name)));
    parts.push(format!("\"description\":{}", json_string(t.summary)));
    parts.push("\"type\":\"object\"".to_string());
    // 未知参数一律拒绝：specs/protocol.toml 的 [params] unknown_param = "reject"。
    // JSON Schema 侧先声明 additionalProperties:false，客户端就能在本地拦下来。
    parts.push("\"additionalProperties\":false".to_string());
    parts.push(format!("\"properties\":{{{}}}", props.join(",")));
    if !required.is_empty() {
        parts.push(format!("\"required\":[{}]", required.join(",")));
    }

    format!("{{{}}}", parts.join(","))
}

/// 按名字取 `inputSchema`。
///
/// 返回 `Option` 而不是无条件 `String`：未知工具名如果返回一个空 schema，
/// 调用方会把"工具不存在"当成"这个工具不要参数"，然后带着空参数去调用 —— 这是
/// 最容易骗过上层的一种错误。要"总能拿到一个 schema"的场景用 [`mcp_input_schema`]。
pub fn json_schema(name: &str) -> Option<String> {
    find(name).map(schema_for)
}

/// 给 MCP 用的总能返回值的版本：工具不在表里时返回"无参数对象"。
///
/// 只在 `tools.list` 已经过滤过名字的路径上使用；其它路径请用 [`json_schema`]。
pub fn mcp_input_schema(name: &str) -> String {
    match find(name) {
        Some(t) => schema_for(t),
        None => "{\"$schema\":\"http://json-schema.org/draft-07/schema#\",\
                 \"type\":\"object\",\"additionalProperties\":false,\"properties\":{}}"
            .to_string(),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// 唯一允许"没有参数"的两个工具。写死是为了让新增的无参工具必须动这个测试 ——
    /// 评审时能看见"又多了一个不收参数的工具"，而不是被静默接受。
    const NO_PARAM_GOLDEN: [&str; 5] = ["audio.bus.list", "editor.selection.get", "engine.info", "logs.list", "scene.new"];

    #[test]
    fn tool_count_is_114() {        // 44 -> 46：新增 editor_ui.control.press（按控件名按下编辑器按钮）与
        // resource.reimport_all（全工程强制重导入，TaskQueue 的第二个生产者）。
        // 46 -> 47：新增 engine.classdb.create（ClassDB 反射实例化任意可实例化类，
        //           返回句柄；材质/网格等子资源的创建入口，capability engine.reflect.create，
        //           T3，危险档授予——只构造对象，不执行任意方法）。
        // 47 -> 52：新增 runtime 命名空间 5 个（运行时闭环：state.get / action.list
        //           复用 scene.read / engine.read；time.set 复用 engine.control；
        //           action.press / action.release 复用 input。不新增能力位）。
        // 52 -> 55：新增 logs 命名空间 2 个（logs.list / logs.read，能力位 engine.read）
        //           与 script.test_run（能力位 engine.script，危险档：能执行代码就能绕开策略）。
        //           都不新增能力位。
        // 55 -> 57：script.create / script.patch（+2，能力位复用 fs.write）。
        //           它们不新增能力位，但把"agent 自己写测试"补成完整链路。
        // 57 -> 64：新增 7 个危险/反射工具（fs.delete、engine.settings.set、
        //           editor.run.scene、engine.quit、engine.script.eval、
        //           engine.classdb.call / set）。它们补的是"能力位已授予但无工具"的洞，
        //           全部 T3（fs.delete 为 T2 写档，其余危险档/full 档）。
        // 64 -> 67：P4 新增 runtime.step（异步等帧）、resource.get / resource.set
        //           （资源句柄的实例级属性读写）。classdb.create 的 properties 是加参数，
        //           不是加工具。
        // 67 -> 78：P5 域宽度 +11（animation 3、tilemap/gridmap 4、audio 2、
        //           resource.material 2）。
        // 78 -> 79：P8 补 editor.redo（撤销的逆操作进栈，specs/tools/scene.toml）。
        // 79 -> 90：P8 P5 深度补齐（+11，全部 T2）：animation 3（stop/queue/blend）、
        //           tilemap.paint、gridmap.paint、audio 5（bus.create/delete、
        //           effect.add/remove/set）、resource.material.texture。
        // 90 -> 101：P9 补 editor_ui 3（menu.run/control.list/control.select）、
        //           animation 5（clip.create/track.add/keyframe.list/set/remove）、
        //           audio 2（layout.save/load）、script 1（script.check）。
        // 101 -> 103：P11 补 resource 生命周期 2（load/save）。
        // 103 -> 105：P12 补 resource.create / resource.release。
        // 105 -> 108：P13 补 scene.node.rename / scene.node.duplicate / scene.signal.disconnect。
        // 108 -> 114：P14 补 scene.node.group.add/remove、scene.instantiate、
        //             scene.signal.emit、scene.save、scene.new。
        assert_eq!(count(), 114, "specs/tools/*.toml 里的工具数变了（不是 114）");
    }

    #[test]
    fn names_are_unique_and_dotted() {
        let mut seen = std::collections::HashSet::new();
        for t in all() {
            assert!(seen.insert(t.name), "工具名重复：{}", t.name);
            assert!(t.name.contains('.'), "工具名不是点分：{}", t.name);
            assert!(!t.summary.trim().is_empty(), "{} 的 summary 是空的", t.name);
            assert!(
                !t.capability.trim().is_empty(),
                "{} 的 capability 是空的",
                t.name
            );
            assert!(
                t.source.starts_with("specs/tools/"),
                "{} 的 source 不是 specs/tools/ 下的文件：{}",
                t.name,
                t.source
            );
        }
    }

    #[test]
    fn namespace_is_first_segment() {
        for t in all() {
            let first = t.name.split('.').next().unwrap();
            assert_eq!(t.namespace, first, "{} 的 namespace 与名字首段不一致", t.name);
        }
    }

    #[test]
    fn only_known_tools_have_no_params() {
        let mut actual: Vec<&str> = all()
            .iter()
            .filter(|t| t.params.is_empty())
            .map(|t| t.name)
            .collect();
        actual.sort_unstable();
        assert_eq!(
            actual, NO_PARAM_GOLDEN,
            "无参工具的集合变了：如果是新工具确实不收参数，把它加进 NO_PARAM_GOLDEN"
        );
    }

    #[test]
    fn every_param_has_description() {
        for t in all() {
            for p in t.params {
                assert!(
                    !p.description.trim().is_empty(),
                    "{}.{} 的 description 是空的（LLM 会照类型瞎猜）",
                    t.name,
                    p.name
                );
                assert!(!p.name.trim().is_empty(), "{} 有空参数名", t.name);
            }
        }
    }

    #[test]
    fn tiers_are_valid() {
        for t in all() {
            assert!(
                matches!(t.tier, "T1" | "T2" | "T3"),
                "{} 的 tier 非法：{}",
                t.name,
                t.tier
            );
        }
    }

    #[test]
    fn undo_implies_dry_run() {
        // docs/07：没有预演的写操作不许进门。生成器会失败，这里再守一道。
        for t in all() {
            if t.undo {
                assert!(t.dry_run, "{} 撤销但不可预演", t.name);
            }
        }
    }

    #[test]
    fn enum_params_carry_values_and_valid_default() {
        for t in all() {
            for p in t.params {
                if p.ty == ParamTy::Enum {
                    assert!(!p.values.is_empty(), "{}.{} 是 enum 但无 values", t.name, p.name);
                    if let Some(dj) = p.default_json {
                        // default_json 是 JSON 文本：字符串型枚举的默认值是带引号的
                        let bare = dj.trim_matches('"');
                        assert!(
                            p.values.contains(&bare),
                            "{}.{} 的 default={} 不在 values 里",
                            t.name,
                            p.name,
                            dj
                        );
                    }
                } else {
                    assert!(
                        p.values.is_empty(),
                        "{}.{} 不是 enum 却有 values",
                        t.name,
                        p.name
                    );
                }
            }
        }
    }

    #[test]
    fn default_json_keeps_type() {
        for t in all() {
            for p in t.params {
                let Some(dj) = p.default_json else { continue };
                let ok = match p.ty {
                    ParamTy::Int => dj.parse::<i64>().is_ok(),
                    ParamTy::Bool => dj == "true" || dj == "false",
                    ParamTy::String | ParamTy::Enum | ParamTy::Handle | ParamTy::Path => {
                        dj.starts_with('"') && dj.ends_with('"')
                    }
                    _ => true,
                };
                assert!(ok, "{}.{} 的 default_json={} 与类型 {:?} 不匹配", t.name, p.name, dj, p.ty);
            }
        }
    }

    #[test]
    fn int_ranges_are_sane() {
        for t in all() {
            for p in t.params {
                if let (Some(mn), Some(mx)) = (p.min, p.max) {
                    assert!(mn <= mx, "{}.{} 的 min > max", t.name, p.name);
                    if let Some(dj) = p.default_json {
                        let d: i64 = dj.parse().unwrap();
                        assert!(d >= mn && d <= mx, "{}.{} 的 default 越界", t.name, p.name);
                    }
                }
            }
        }
    }

    #[test]
    fn find_unknown_returns_none() {
        assert!(find("scene.tree.get").is_some());
        assert!(find("").is_none());
        assert!(find("no.such.tool").is_none());
        assert!(json_schema("no.such.tool").is_none());
        // 但 MCP 的总函数版本必须给东西，不能 panic
        assert!(mcp_input_schema("no.such.tool").starts_with('{'));
    }

    #[test]
    fn depth_bounds_survive_into_json_schema() {
        let s = json_schema("scene.tree.get").expect("scene.tree.get 必须存在");
        assert!(s.contains("\"depth\""), "schema 里没有 depth：{s}");
        assert!(s.contains("\"maximum\":8"), "depth 的 maximum 不是 8：{s}");
        assert!(s.contains("\"minimum\":0"), "depth 的 minimum 不是 0：{s}");
        assert!(s.contains("\"default\":2"), "depth 的 default 不是数字 2：{s}");
        // handle 在线上是字符串，但必须带扩展标记，否则客户端不知道要传句柄而不是随便一串
        assert!(s.contains("\"x-agenthost-type\":\"handle\""), "handle 类型没标出来：{s}");
    }

    #[test]
    fn bool_default_is_not_a_string() {
        // scene.node.get 有 include_defaults=false：必须是 JSON 的 false，不能是 "false"
        let s = json_schema("scene.node.get").expect("scene.node.get 必须存在");
        assert!(s.contains("\"default\":false"), "bool 默认值被写成了字符串：{s}");
        assert!(!s.contains("\"default\":\"false\""), "bool 默认值带上了引号：{s}");
    }

    #[test]
    fn required_params_are_listed() {
        let s = json_schema("scene.node.get").expect("scene.node.get 必须存在");
        assert!(s.contains("\"required\":[\"handle\"]"), "必填参数没进 required：{s}");
        // 无必填参数的工具不该出现 required 键（空数组容易被客户端当成"必须传空"）
        let s2 = json_schema("scene.tree.get").unwrap();
        assert!(!s2.contains("\"required\""), "无必填参数却写了 required：{s2}");
    }

    #[test]
    fn json_schema_is_balanced_and_total() {
        for t in all() {
            let s = schema_for(t);
            assert!(s.starts_with('{') && s.ends_with('}'), "{} 的 schema 边界不对", t.name);
            let mut depth = 0i32;
            let mut in_str = false;
            let mut esc = false;
            for ch in s.chars() {
                if in_str {
                    if esc {
                        esc = false;
                    } else if ch == '\\' {
                        esc = true;
                    } else if ch == '"' {
                        in_str = false;
                    }
                    continue;
                }
                match ch {
                    '"' => in_str = true,
                    '{' | '[' => depth += 1,
                    '}' | ']' => depth -= 1,
                    _ => {}
                }
                assert!(depth >= 0, "{} 的 schema 括号失衡", t.name);
            }
            assert_eq!(depth, 0, "{} 的 schema 括号不平", t.name);
            assert!(!in_str, "{} 的 schema 字符串没闭合", t.name);
            // schema 里每个参数名都必须出现
            for p in t.params {
                assert!(s.contains(&format!("\\\"{}\\\":", p.name)) || s.contains(&format!("\"{}\":", p.name)));
            }
        }
    }

    #[test]
    fn grouping_helpers_cover_everything() {
        let total: usize = namespaces().iter().map(|ns| by_namespace(ns).len()).sum();
        assert_eq!(total, count(), "by_namespace 漏了工具");
        let tiers: usize = ["T1", "T2", "T3"].iter().map(|t| by_tier(t).len()).sum();
        assert_eq!(tiers, count(), "by_tier 漏了工具（出现了非法 tier？）");
        assert_eq!(namespaces(), {
            let mut v = namespaces();
            v.sort_unstable();
            v
        }, "namespaces() 没排序");
        assert!(by_namespace("scene").iter().all(|t| t.namespace == "scene"));
    }

    #[test]
    fn tier_counts_are_stable() {
        // 这些数字变了就是 spec 变了，值得在 diff 里看见一眼
        // T3 6 -> 7：engine.classdb.create 是 T3（反射创建，危险档可见），
        //            前 6 个是 editor_ui 的输入注入/对话框工具。
        // runtime 5 个：T1 +2（state.get / action.list）、T2 +3（time.set /
        // action.press / action.release）。T3 不变——它们是危险档的能力位，
        // 但不是 T3 风险级。
        // +2 T1（logs.list / logs.read）、+1 T2（script.test_run）。
        // +2 T2（script.create / script.patch）。
        // +1 T2（fs.delete）/+6 T3（engine.settings.set、editor.run.scene、
        // engine.quit、engine.script.eval、engine.classdb.call / set）。
        // P4：+1 T1（resource.get）、+2 T2（resource.set、runtime.step）。
        // P5：+5 T1（animation.list、tilemap.get_cell、gridmap.get_cell、
        //           audio.bus.list、resource.material.get）、
        //     +6 T2（animation.play/seek、tilemap.set_cell、gridmap.set_cell、
        //           audio.bus.set、resource.material.set）。
        // P8：+1 T1（editor.redo）。
        // P8 P5 深度：+11 T2，T1 不变。
        // 90 -> 101：P9 +3 T1（control.list、keyframe.list、script.check）
        //           +8 T2（menu.run、control.select、clip.create、track.add、
        //           keyframe.set、keyframe.remove、audio.layout.save/load）。
        // 101 -> 103：P11 +1 T1（resource.load）、+1 T2（resource.save）。
        // 103 -> 105：P12 +1 T1（resource.release）、+1 T2（resource.create）。
        // 105 -> 108：P13 +2 T1（scene.node.rename / scene.node.duplicate）、
        //             +1 T2（scene.signal.disconnect）。
        // 108 -> 114：P14 +3 T1（scene.node.group.add/remove、scene.instantiate）、
        //             +3 T2（scene.signal.emit、scene.save、scene.new）。
        assert_eq!(by_tier("T1").len(), 44);
        assert_eq!(by_tier("T2").len(), 57);
        assert_eq!(by_tier("T3").len(), 13);
    }

    #[test]
    fn param_count_is_stable() {
        // 数字变了就是 spec 变了，值得在 diff 里看见一眼。
        //
        // 变动史（改这个数字时必须写清楚为什么）：
        //   121 -> 120：删掉 `resource.reimport` 的 `force` 参数。
        //              它从来没影响过行为，"留一个不起作用的参数等于骗调用方"。
        //   120 -> 111：5 个 T3 工具各自删掉内层 `dry_run` + `confirm`（-10）。
        //              这两个参数属于 `tools.call` 的**层参数**，写进工具 `args`
        //              会和信封打架（docs/16 的 7.26）；`command.run` 的确认票
        //              改由 `params.confirm` 传，`allow_risk` 成了 T2 命令的新旋钮。
        //              +1 是 `resource.reimport` 的 `async`。
        //   111 -> 114：新增 `editor_ui.control.press`（+1 工具 / +3).
        //              面板上的"发送"按钮既不是对话框按钮、也不接受合成鼠标事件，
        //              只能按控件名直接触发 pressed；测试要能点通它。
        //   114 -> 115：新增 `resource.reimport_all`（+1 工具 / +1 参数 limit）。
        //              它是 TaskQueue 的第二个生产者：全工程重导入必须分帧，
        //              同步跑会把主线程按死几十秒，连 agent 自己的请求都进不来。
        //   115 -> 113：`fs.write` 与 `scene.node.delete` 删掉自带的 `confirm` 参数
        //              （-2）。这两个工具原先各自实现了一套自造令牌：令牌绑的是自己的
        //              私有指纹，dispatcher 那道确认门签发的票它们根本不认，两条路径
        //              互相死锁——带 token 重试仍被判成没确认，而且它们回 -32012 时没给
        //              confirm_request，dispatcher 只能判成工具实现错误（-32603），
        //              客户端拿到一个没人能处理的内部错误。现在统一走 `params.confirm`，
        //              工具只在 `!ctx.confirmed` 时回 -32012。
        //   113 -> 114：新增 `engine.classdb.create`（+1 工具 / +1 参数 class）。
        //              v1 只收类名：不做构造参数（收到 args 键按未知参数拒 -32602），
        //              dry_run/confirm 是 tools.call 层参数，不进工具 args。
        //   114 -> 122：新增 runtime 5 个工具（+8 参数）：state.get 2
        //              （paths/properties）、action.list 1（filter）、time.set 2
        //              （scale/frozen）、action.press 2（action/strength）、
        //              action.release 1（action）。
        //   122 -> 127：新增 logs 2 个工具（+3：source/lines/level）与 script.test_run
        //              （+2：path/timeout_ms）。
        //   127 -> 134：新增 script.create（+3：path/content/overwrite）与
        //              script.patch（+4：path/old/new/replace_all）。
        //   134 -> 152：新增 7 个工具（+18 参数）：fs.delete 2、engine.settings.set 4、
        //              editor.run.scene 2、engine.quit 1、engine.script.eval 2、
        //              engine.classdb.call 3、engine.classdb.set 4。
        //   152 -> 155：P3 截图能力（+3 参数）：render.screenshot +view/save_to，
        //              editor_ui.screenshot +save_to。
        //   155 -> 163：P4 句柄属性与步进（+8 参数）：resource.get 2
        //              （handle/properties）、resource.set 4
        //              （handle/property/value/value_type）、runtime.step 1（frames）、
        //              engine.classdb.create +1（properties 属性包）。
        //   163 -> 202：P5 域宽度（+39 参数）：animation 6、tilemap/gridmap 22、
        //              audio 3、resource.material 8。
        //   202 -> 205：P8 +2（editor.redo 的 steps/agent_only）、
        //              +1（engine.stats 的 reset）。
        //   205 -> 235：P8 P5 深度 +30（animation 9、tilemap/gridmap 7、
        //              audio 10、material.texture 4）。
        let n: usize = all().iter().map(|t| t.params.len()).sum();
        //   235 -> 277：P9 新增 11 个工具的参数（editor_ui 6、animation 24、
        //               audio 3、script 1）。
        //   277 -> 280：material set/texture 的 save、audio.layout.save 的 set_default。
        //   280 -> 285：P11 新增 resource.load 2（path/type）、resource.save 3
        //               （handle/path/overwrite）。
        //   285 -> 287：P12 新增 resource.create 1（type）、resource.release 1（handle）。
        //   287 -> 296：P13 新增 scene.node.rename 2、scene.node.duplicate 3、
        //               scene.signal.disconnect 4。
        //   296 -> 310：P14 新增 scene.node.group.add 3、group.remove 2、
        //               scene.instantiate 3、scene.signal.emit 3、
        //               scene.save 3、scene.new 0。
        assert_eq!(n, 310, "参数总数变了（原 235）");
    }
}
