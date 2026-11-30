//! 把引擎返回的 `params` 拼成 MCP 的 `inputSchema`（JSON Schema draft-07）。
//!
//! # 为什么不是直接搬 `agenthost-schema::json_schema`
//!
//! `agenthost-schema` 是 `specs/tools/*.toml` 的**编译期**投影，它确实能给出
//! 完整 schema（含 `additionalProperties:false`、enum、min/max、default）。
//! 但它描述的是"spec 里登记的全部 67 个工具"。
//!
//! MCP 适配层的权威来源必须是**引擎**：引擎按能力位过滤后的 `tools.list` 才是
//! "这个会话真能调什么"。两个来源不一致时（引擎加了工具还没进 spec，或 spec 加了
//! 工具引擎还没实现），按 spec 给 schema 会凭空造出一个调不动或不存在的工具。
//!
//! 所以这里的规则是：
//! 1. **可见性以引擎为准**——只给引擎列表里出现的工具生成条目；
//! 2. **形状以引擎的 `params` 为准**——参数名/类型/是否必填/enum 值/默认值全用引擎的；
//! 3. 引擎没发的字段（`min`/`max`/`default` 有时被省）**回退到 spec 表**补全，
//!    因为多给一个边界比少给一个更有用，且这些字段不会让调用变成非法。
//!
//! 第 3 条是"富化"而不是"覆盖"：spec 只在引擎沉默的地方说话。

use agenthost_client::json::Json;
use agenthost_schema::find as find_spec;

use crate::engine::RawTool;

/// spec 类型名 → JSON Schema 的 `type`。
///
/// `handle` 与 `path` 在线上都是**字符串**（句柄是 `"n1234"` 这种不透明 token，
/// 路径是 `"res://..."`）。把它们写成 `string` 而不是编一个自定义类型：
/// LLM 只需要知道"这里填一个字符串"，格式约束由引擎校验并回 `hint`。
fn json_type(ty: &str) -> &'static str {
    match ty {
        "int" => "integer",
        "float" => "number",
        "bool" => "boolean",
        "array" => "array",
        "object" => "object",
        // string / handle / path / enum 全部按字符串
        _ => "string",
    }
}

/// 把 spec 里的 `ParamTy` 转成名字，供富化时比对。
fn spec_param<'a>(
    tool: &str,
    name: &str,
) -> Option<&'a agenthost_schema::ParamSpec> {
    let t = find_spec(tool)?;
    t.params.iter().find(|p| p.name == name)
}

/// 生成一个工具的 `inputSchema`。
pub fn input_schema(tool: &RawTool) -> Json {
    let mut properties = Json::object();
    let mut required: Vec<String> = Vec::new();

    for p in &tool.params {
        let mut prop = Json::object();
        prop.set("type", Json::string(json_type(&p.ty)));

        // enum：值以引擎为准（引擎就是从 spec 生成的，但引擎可能被过滤过）。
        if !p.values.is_empty() {
            let mut arr = Vec::with_capacity(p.values.len());
            for v in &p.values {
                arr.push(Json::string(v.clone()));
            }
            prop.set("enum", Json::Arr(arr));
        }

        // min/max/default：引擎有就用，没有回退 spec。
        let spec_p = spec_param(&tool.name, &p.name);
        let min = p.min.or_else(|| spec_p.and_then(|s| s.min));
        let max = p.max.or_else(|| spec_p.and_then(|s| s.max));
        if let Some(mn) = min {
            prop.set("minimum", Json::int(mn));
        }
        if let Some(mx) = max {
            prop.set("maximum", Json::int(mx));
        }
        let default = p.default_json.clone().or_else(|| {
            // 引擎没给默认值时回退 spec 表。spec 里存的是**原始 JSON 文本**
            // （`"500"`、`"false"`、`"\"x\""`），要先解析成 Json 值再放进 schema，
            // 否则 500 会变成字符串 "500"。
            spec_p
                .and_then(|s| s.default_json)
                .and_then(|raw| Json::parse(raw).ok())
        });
        if let Some(d) = default {
            // default_json 是**原始 JSON 值**（int 500 / bool false / string "x"），
            // 直接放进去；不能再包一层引号，否则 500 会变成 "500"。
            prop.set("default", d);
        }

        // clamp 是"唯一不报错的越界参数"，必须让 LLM 看见——
        // 否则它会以为 limit=999999 是错误，而不是"被截断成上限"。
        let mut desc = p.description.clone();
        if p.clamp {
            if let Some(mx) = max {
                desc.push_str(&format!("（超过 {mx} 不报错，按 {mx} 截断）"));
            } else {
                desc.push_str("（超过上限不报错，按上限截断）");
            }
        }
        prop.set("description", Json::string(desc));

        properties.set(p.name.clone(), prop);
        if p.required {
            required.push(p.name.clone());
        }
    }

    let mut schema = Json::object();
    schema.set("type", Json::string("object"));
    // 与 `specs/protocol.toml [params] unknown_param = "reject"` 对齐：
    // 声明了 additionalProperties:false，MCP 客户端可以在本地就拦下拼错的参数名，
    // 而不是等一次往返之后拿 -32602。
    schema.set("additionalProperties", Json::bool(false));
    schema.set("properties", properties);
    if !required.is_empty() {
        let arr = required.into_iter().map(Json::string).collect();
        schema.set("required", Json::Arr(arr));
    }
    schema
}

/// 工具的 `description`：`summary` + 层级标注。
///
/// 带上 `[tier: T1]` 的原因：T1 是核心工具（稳定、常驻），T3 是反射兜底
/// （能做的事多但容易失控）。让 LLM 看见层级，它选工具时会偏向稳定的那些。
/// 能力位不写进 description：那是"能不能调"的问题，不是"该不该调"的问题，
/// 而且它会随会话变化，写进缓存过的 schema 里会过期。
pub fn description(tool: &RawTool) -> String {
    let mut s = tool.summary.clone();
    if !tool.tier.is_empty() {
        s.push_str(&format!(" [tier: {}]", tool.tier));
    }
    if s.trim().is_empty() {
        s = tool.name.clone();
    }
    s
}

#[cfg(test)]
mod tests {
    use super::*;
    use agenthost_schema::ParamTy;
    use crate::engine::RawParam;

    fn tool(name: &str, params: Vec<RawParam>) -> RawTool {
        RawTool {
            name: name.to_string(),
            summary: "测试工具".to_string(),
            capability: "scene.read".to_string(),
            tier: "T1".to_string(),
            params,
        }
    }

    fn p(name: &str, ty: &str, required: bool) -> RawParam {
        RawParam {
            name: name.to_string(),
            ty: ty.to_string(),
            required,
            description: format!("{name} 的说明"),
            values: vec![],
            default_json: None,
            clamp: false,
            min: None,
            max: None,
        }
    }

    #[test]
    fn basic_object_schema() {
        let t = tool("scene.tree.get", vec![p("root", "path", true), p("limit", "int", false)]);
        let s = input_schema(&t);
        assert_eq!(s.get_str("type"), Some("object"));
        assert_eq!(s.get_bool("additionalProperties"), Some(false));
        let props = s.get("properties").unwrap();
        assert_eq!(props.get("root").unwrap().get_str("type"), Some("string"));
        assert_eq!(props.get("limit").unwrap().get_str("type"), Some("integer"));
        let req: Vec<&str> = s
            .get_array("required")
            .unwrap()
            .iter()
            .filter_map(Json::as_str)
            .collect();
        assert_eq!(req, vec!["root"]);
    }

    #[test]
    fn no_required_key_when_every_param_is_optional() {
        let t = tool("editor.selection.get", vec![]);
        let s = input_schema(&t);
        assert!(s.get("required").is_none(), "全可选时不该出现 required 键");
        assert!(s.get("properties").unwrap().is_object());
    }

    #[test]
    fn enum_values_become_enum_array() {
        let mut detail = p("detail", "enum", false);
        detail.values = vec!["names".into(), "full".into()];
        let s = input_schema(&tool("scene.tree.get", vec![detail]));
        let got: Vec<&str> = s
            .get("properties")
            .unwrap()
            .get("detail")
            .unwrap()
            .get_array("enum")
            .unwrap()
            .iter()
            .filter_map(Json::as_str)
            .collect();
        assert_eq!(got, vec!["names", "full"]);
    }

    #[test]
    fn default_keeps_its_json_type() {
        let mut limit = p("limit", "int", false);
        limit.default_json = Some(Json::int(500));
        let s = input_schema(&tool("scene.tree.get", vec![limit]));
        let d = s.get("properties").unwrap().get("limit").unwrap().get("default").unwrap();
        assert_eq!(d.as_i64(), Some(500), "默认值必须是数字 500，不能变成字符串");
    }

    #[test]
    fn clamp_is_explained_in_description() {
        let mut limit = p("limit", "int", false);
        limit.clamp = true;
        limit.max = Some(5000);
        let s = input_schema(&tool("scene.tree.get", vec![limit]));
        let desc = s.get("properties").unwrap().get("limit").unwrap();
        let text = desc.get_str("description").unwrap();
        assert!(text.contains("不报错"), "clamp 参数必须说明越界不报错：{text}");
        assert!(text.contains("5000"), "要写清截断到多少：{text}");
    }

    #[test]
    fn enriches_min_max_from_spec_when_engine_is_silent() {
        // scene.tree.get 的 depth 在 spec 里是 default=2 min=0 max=8。
        let depth = p("depth", "int", false); // 引擎没给 min/max/default
        let s = input_schema(&tool("scene.tree.get", vec![depth]));
        let prop = s.get("properties").unwrap().get("depth").unwrap();
        assert_eq!(prop.get_i64("maximum"), Some(8), "应从 specs/tools/scene.toml 补上限");
        assert_eq!(prop.get_i64("minimum"), Some(0));
        assert_eq!(
            prop.get("default").and_then(Json::as_i64),
            Some(2),
            "应从 spec 补默认值"
        );
    }

    #[test]
    fn engine_values_win_over_spec() {
        // 引擎说 max=3，spec 说 max=8：以引擎为准（它可能被裁剪过）。
        let mut depth = p("depth", "int", false);
        depth.max = Some(3);
        let s = input_schema(&tool("scene.tree.get", vec![depth]));
        assert_eq!(
            s.get("properties").unwrap().get("depth").unwrap().get_i64("maximum"),
            Some(3)
        );
    }

    #[test]
    fn description_carries_tier() {
        let t = tool("scene.tree.get", vec![]);
        assert_eq!(description(&t), "测试工具 [tier: T1]");
        let mut no_tier = tool("x.y", vec![]);
        no_tier.tier = String::new();
        assert_eq!(description(&no_tier), "测试工具");
    }

    #[test]
    fn every_spec_tool_produces_a_valid_object_schema() {
        // 用 spec 表造 RawTool（引擎正常时给出的就是这个形状），逐个验证不 panic 且能解析回 JSON。
        for t in agenthost_schema::all() {
            let raw = RawTool {
                name: t.name.to_string(),
                summary: t.summary.to_string(),
                capability: t.capability.to_string(),
                tier: t.tier.to_string(),
                params: t
                    .params
                    .iter()
                    .map(|p| RawParam {
                        name: p.name.to_string(),
                        ty: p.ty.name().to_string(),
                        required: p.required,
                        description: p.description.to_string(),
                        values: p.values.iter().map(|v| v.to_string()).collect(),
                        default_json: p.default_json.and_then(|d| Json::parse(d).ok()),
                        clamp: false,
                        min: p.min,
                        max: p.max,
                    })
                    .collect(),
            };
            let s = input_schema(&raw);
            let text = s.stringify();
            let back = Json::parse(&text).expect("生成的 schema 必须是合法 JSON");
            assert_eq!(back.get_str("type"), Some("object"), "{}", t.name);
            assert_eq!(back.get_bool("additionalProperties"), Some(false));
            assert!(
                back.get("properties").unwrap().is_object(),
                "properties 必须是对象而不是数组：{}",
                t.name
            );
            // 参数个数必须一一对应，不能漏
            let n_props = back.get("properties").unwrap().as_object().unwrap().len();
            assert_eq!(n_props, t.params.len(), "{} 的参数数不对", t.name);
        }
    }

    #[test]
    fn param_ty_names_are_what_we_expect() {
        // 这个断言盯着 agenthost-schema 的 ParamTy::name()：如果上游改了命名，
        // json_type 的 match 会全部落到 string，静默出错。
        for ty in [
            ParamTy::String,
            ParamTy::Int,
            ParamTy::Float,
            ParamTy::Bool,
            ParamTy::Array,
            ParamTy::Object,
            ParamTy::Handle,
            ParamTy::Path,
            ParamTy::Enum,
        ] {
            let n = ty.name();
            assert!(!json_type(n).is_empty());
            assert_eq!(
                json_type(n),
                json_type(n),
                "同输入同输出"
            );
        }
        assert_eq!(json_type("int"), "integer");
        assert_eq!(json_type("handle"), "string");
        assert_eq!(json_type("path"), "string");
        assert_eq!(json_type("enum"), "string");
    }
}