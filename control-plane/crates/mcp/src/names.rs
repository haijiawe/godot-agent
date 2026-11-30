//! 工具名双向映射：引擎的点分名 ↔ MCP 的 snake_case 名。
//!
//! 为什么要映射而不是直接用点分名：MCP 对 `name` 有约束
//! （`^[a-zA-Z0-9_-]{1,64}$`，见 `specs/protocol.toml [mcp] tool_name_style`），
//! 而我们的工具名形如 `scene.node.create`。转换规则是机械的：`.` → `_`。
//!
//! 机械转换有一个真实风险：**两个点分名可能撞到同一个 MCP 名**。
//! 例如 `a.b_c` 与 `a_b.c` 都会变成 `a_b_c`。今天 78 个工具不会撞
//! （`no_collision_among_spec_tools` 这条测试盯着这件事），但只要有人新加一个
//! 下划线名字的工具就会撞——撞了之后 MCP 侧调用会静默打到另一个工具上，
//! 这是最难查的一类 bug。
//!
//! 所以这里做三件事：
//! 1. 建表时就检测冲突，冲突的后来者按确定性规则加后缀 `_2`/`_3`；
//! 2. 冲突不会安静地发生——`collisions()` 把冲突对记下来，调用方可打日志；
//! 3. 测试断言当前 spec 的 78 个工具零冲突，一旦有人撞上，测试立刻红。

use std::collections::BTreeMap;

/// MCP 对工具名的长度上限（`^[a-zA-Z0-9_-]{1,64}$`）。
pub const MCP_NAME_MAX_LEN: usize = 64;

/// 把引擎的点分名转成 MCP 的 snake_case 名。
///
/// 只替换 `.`：连字符与下划线原本合法，不动它们（动了就不可逆）。
pub fn to_mcp(dotted: &str) -> String {
    dotted.replace('.', "_")
}

/// 双向名表。
///
/// 内部用两张 `BTreeMap`：一张 MCP→点分（调用时查），一张点分→MCP（列表时查）。
/// 用 `BTreeMap` 而不是 `HashMap` 是为了输出顺序稳定——`tools/list` 的顺序
/// 每次都一样，diff 与日志才好看。
#[derive(Debug, Clone, Default)]
pub struct NameMap {
    to_dotted: BTreeMap<String, String>,
    to_mcp: BTreeMap<String, String>,
    /// 转换时撞名被改过的条目：(原点分名, 加后缀后的 MCP 名)。
    collisions: Vec<(String, String)>,
}

impl NameMap {
    /// 从一批点分名建表。输入顺序不影响结果（内部先排序）。
    pub fn from_names<'a, I>(names: I) -> NameMap
    where
        I: IntoIterator<Item = &'a str>,
    {
        let mut sorted: Vec<&str> = names.into_iter().collect();
        // 排序保证"谁先占住干净名字"不依赖输入顺序。
        sorted.sort_unstable();
        sorted.dedup();

        let mut map = NameMap::default();
        for dotted in sorted {
            let base = to_mcp(dotted);
            let mut candidate = base.clone();
            let mut n = 1u32;
            // 只在"已被**别的**点分名占住"时才加后缀；
            // 重复登记同一个名字（dedup 已挡住）不该触发。
            while map.to_dotted.contains_key(&candidate) {
                n += 1;
                candidate = format!("{base}_{n}");
            }
            if candidate != base {
                map.collisions.push((dotted.to_string(), candidate.clone()));
            }
            map.to_dotted.insert(candidate.clone(), dotted.to_string());
            map.to_mcp.insert(dotted.to_string(), candidate);
        }
        map
    }

    /// 点分名 → MCP 名。
    pub fn mcp_name(&self, dotted: &str) -> Option<&str> {
        self.to_mcp.get(dotted).map(String::as_str)
    }

    /// MCP 名 → 点分名。
    pub fn dotted_name(&self, mcp: &str) -> Option<&str> {
        self.to_dotted.get(mcp).map(String::as_str)
    }

    pub fn len(&self) -> usize {
        self.to_dotted.len()
    }

    pub fn is_empty(&self) -> bool {
        self.to_dotted.is_empty()
    }

    /// 建表时发生过撞名的条目。空 = 一切正常。
    pub fn collisions(&self) -> &[(String, String)] {
        &self.collisions
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn dots_become_underscores() {
        assert_eq!(to_mcp("scene.tree.get"), "scene_tree_get");
        assert_eq!(to_mcp("engine.classdb.describe"), "engine_classdb_describe");
        // 以下划线/连字符开头的段原样保留
        assert_eq!(to_mcp("a.b_c"), "a_b_c");
        assert_eq!(to_mcp("x-y.z"), "x-y_z");
    }

    #[test]
    fn round_trip_both_directions() {
        let map = NameMap::from_names(["scene.tree.get", "scene.node.find", "editor.undo"]);
        assert_eq!(map.mcp_name("scene.tree.get"), Some("scene_tree_get"));
        assert_eq!(map.dotted_name("scene_tree_get"), Some("scene.tree.get"));
        assert_eq!(map.mcp_name("nope.nope"), None);
        assert_eq!(map.dotted_name("nope_nope"), None);
        assert_eq!(map.len(), 3);
    }

    #[test]
    fn collision_gets_suffix_and_is_reported() {
        // a.b_c 与 a_b.c 都会变成 a_b_c。
        let map = NameMap::from_names(["a.b_c", "a_b.c"]);
        // 排序后 "a.b_c" < "a_b.c"（'.' = 0x2E < '_' = 0x5F），所以前者拿到干净名。
        assert_eq!(map.mcp_name("a.b_c"), Some("a_b_c"));
        assert_eq!(map.mcp_name("a_b.c"), Some("a_b_c_2"));
        assert_eq!(map.collisions().len(), 1);
        assert_eq!(map.collisions()[0].0, "a_b.c");
        // 加后缀之后双向仍然一致
        assert_eq!(map.dotted_name("a_b_c_2"), Some("a_b.c"));
    }

    #[test]
    fn input_order_does_not_matter() {
        let a = NameMap::from_names(["y.z", "x.y", "y.z"]);
        let b = NameMap::from_names(["x.y", "y.z"]);
        assert_eq!(a.len(), 2);
        assert_eq!(
            a.mcp_name("y.z").map(str::to_string),
            b.mcp_name("y.z").map(str::to_string)
        );
    }

    #[test]
    fn every_spec_tool_name_is_legal_for_mcp() {
        for t in agenthost_schema::all() {
            let m = to_mcp(t.name);
            assert!(
                m.len() <= MCP_NAME_MAX_LEN,
                "{} 转换后 {} 字符，超过 MCP 上限 {MCP_NAME_MAX_LEN}",
                t.name,
                m.len()
            );
            assert!(
                m.chars().all(|c| c.is_ascii_alphanumeric() || c == '_' || c == '-'),
                "{} 转换后含非法字符：{m}",
                t.name
            );
        }
    }

    /// 这条测试盯着"新增工具撞名"。撞了就说明该改工具名，而不是让后缀兜着。
    #[test]
    fn no_collision_among_spec_tools() {
        let names: Vec<&str> = agenthost_schema::all().iter().map(|t| t.name).collect();
        let map = NameMap::from_names(names);
        assert!(
            map.collisions().is_empty(),
            "工具名转 MCP 名时撞名：{:?}",
            map.collisions()
        );
        assert_eq!(map.len(), agenthost_schema::count());
    }
}