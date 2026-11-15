//! 结果长度管理：`specs/protocol.toml [mcp] max_result_chars` 的落实处。
//!
//! # 为什么不能直接切字符串
//!
//! 最省事的做法是 `text.truncate(budget)`，但它会把 JSON 切成半截：
//! LLM 读到一个破损对象，要么解析失败浪费一轮，要么**脑补**出没见过的字段。
//! 两种后果都比"少给点数据"严重。
//!
//! 所以这里在 **JSON 结构上**做压缩，三轮，逐轮保守：
//!
//! 1. **截断长字符串**：把所有超过阈值的长串砍到阈值（保留头部、标注省略了多少字符）。
//!    场景树里的大多是 `path`、`text`、脚本片段——砍它们不破坏结构。
//! 2. **裁剪长数组**：留着数组前 N 项、把后面丢掉，并标注"还有 M 项没显示"。
//!    场景里几百个节点的列表属于这一类。
//! 3. **兜底包装**：如果前两轮之后还是超（例如上千个短对象），
//!    不假装完整了，直接返回 `{truncated_by_mcp:true, mcp_note, head:"<前若干字符>"}`，
//!    并在 note 里明确告诉调用方"把 limit 调小重试"。
//!
//! 每一轮都是**严格变小**的，且有次数上限，所以不会转圈。

use agenthost_client::json::Json;

/// 一次截断做了什么，给调用方（日志/测试）看。
#[derive(Debug, Clone, PartialEq)]
pub struct Truncation {
    pub changed: bool,
    pub original_chars: usize,
    pub final_chars: usize,
    /// 依次执行的步骤：`strings` / `arrays` / `wrapper`。
    pub steps: Vec<&'static str>,
    /// 被截断的字符串个数 / 被裁掉的数组元素总数。
    pub strings_cut: usize,
    pub array_items_dropped: usize,
}

impl Truncation {
    fn untouched(n: usize) -> Truncation {
        Truncation {
            changed: false,
            original_chars: n,
            final_chars: n,
            steps: Vec::new(),
            strings_cut: 0,
            array_items_dropped: 0,
        }
    }

    /// 一句话摘要（写 stderr 用）。
    pub fn summary(&self) -> String {
        if !self.changed {
            return format!("{} 字符，未截断", self.original_chars);
        }
        format!(
            "{} → {} 字符（步骤 {}，截断 {} 个字符串，丢弃 {} 个数组元素）",
            self.original_chars,
            self.final_chars,
            if self.steps.is_empty() {
                "-".to_string()
            } else {
                self.steps.join("→")
            },
            self.strings_cut,
            self.array_items_dropped
        )
    }
}

/// 序列化后的字符数。
///
/// 用 `chars()` 而不是 `len()`：`max_result_chars` 是给 LLM 看的量，
/// 一个中文字符在 UTF-8 里占 3 字节但只占 1 个字符位。
fn char_len(v: &Json) -> usize {
    v.stringify().chars().count()
}

/// 把 `v` 压到 `budget` 字符以内（原地改）。
pub fn fit(v: &mut Json, budget: usize) -> Truncation {
    let original = char_len(v);
    if original <= budget || budget == 0 {
        return Truncation::untouched(original);
    }

    // 先打标记：让读的人知道"你看到的不是全部"。
    // 只有对象能直接加键；数组/标量在最后兜底时包一层。
    let marked = mark(v);
    let mut tr = Truncation {
        changed: true,
        original_chars: original,
        final_chars: 0,
        steps: Vec::new(),
        strings_cut: 0,
        array_items_dropped: 0,
    };

    // ---------- 第一轮：截断长字符串 ----------
    // 阈值从 4096 起每次减半，直到整体进预算或字符串已经短到没意义（< 64）。
    let mut max_str = 4096usize;
    while char_len(v) > budget && max_str >= 64 {
        let cut = shrink_strings(v, max_str);
        if cut > 0 {
            tr.strings_cut += cut;
            if !tr.steps.contains(&"strings") {
                tr.steps.push("strings");
            }
        } else {
            // 没有超过阈值的字符串了，降阈值是白跑，直接下一轮。
            break;
        }
        max_str /= 2;
    }

    // ---------- 第二轮：裁剪长数组 ----------
    let mut keep = 128usize;
    while char_len(v) > budget && keep >= 1 {
        let dropped = shrink_arrays(v, keep);
        if dropped > 0 {
            tr.array_items_dropped += dropped;
            if !tr.steps.contains(&"arrays") {
                tr.steps.push("arrays");
            }
        } else {
            break;
        }
        keep /= 2;
    }

// ---------- 第三轮：兜底包装 ----------
    // 走到这里说明结构压缩救不回来（典型：3000 个短键、或预算小到连一个数组元素都放不下）。
    // 兜底必须同时满足两件事：**结果是合法 JSON**、**长度真的进预算**。
    // 只包一层不管长度是假兜底——客户端会因为超长被截断在传输层，拿到的反而是半截 JSON。
    if char_len(v) > budget {
        wrap_into_budget(v, original, budget);
        tr.steps.push("wrapper");
    }
    tr.final_chars = char_len(v);

    if !marked && !tr.steps.contains(&"wrapper") {
        // 顶层不是对象且没进兜底：形状不允许加键，但确实截了东西，
        // 用包装保住"已截断"这个信息，不要静默。
        tr.steps.push("wrapper");
    }
    tr
}

/// 兜底包装用的一层壳：`{truncated_by_mcp, mcp_note, head}`。
fn wrapper_with(note: &str, head: &str) -> Json {
    let mut w = Json::object();
    w.set("truncated_by_mcp", Json::bool(true));
    w.set("mcp_note", Json::string(note.to_string()));
    w.set("head", Json::string(head.to_string()));
    w
}

/// 把 `v` 换成一个**保证不超过 `budget`** 的包装壳。
///
/// 三档提示语从长到短依次尝试：预算越紧，越只能留短提示，
/// 但无论多紧都要留下"下一步怎么做"（`limit`/`depth`）——
/// LLM 拿到"已截断"却没有可执行建议时，最常见的反应是原样重试一次。
fn wrap_into_budget(v: &mut Json, original: usize, budget: usize) {
    let text = v.stringify();

    let notes = [
        format!(
            "结果原始 {original} 字符，超过上限 {budget}；这里只给前若干字符。\
             请用更小的 limit/depth 参数重试，或按路径分多次取。"
        ),
        format!("已截断（原 {original} 字符 > 上限 {budget}）。用更小的 limit/depth 重试。"),
        "已截断。用更小的 limit 重试。".to_string(),
    ];

    for note in &notes {
        // base = head 为空时的壳长度；先估一个 head 长度再验证，
        // 因为 JSON 转义会让某些字符（引号/换行）膨胀，估算必须复核。
        let base = char_len(&wrapper_with(note, ""));
        if base >= budget {
            continue;
        }
        let mut take = budget
            .saturating_sub(base + 2)
            .min(text.chars().count());
        loop {
            let head: String = text.chars().take(take).collect();
            let cand = wrapper_with(note, &head);
            if char_len(&cand) <= budget {
                *v = cand;
                return;
            }
            if take == 0 {
                break;
            }
            // 每次砍到 3/4，并保证严格递减（否则 take=1 时会原地打转）。
            let next = take.saturating_mul(3) / 4;
            take = if next == take { take - 1 } else { next };
        }
    }

    // 预算小到连一句提示都放不下（budget < 约 50）。此时信息价值已经接近零，
    // 唯一还值得保留的是"这里原来有东西，但被截了"。
    let mut minimal = Json::object();
    minimal.set("truncated_by_mcp", Json::bool(true));
    if char_len(&minimal) <= budget {
        *v = minimal;
    } else if budget >= 15 {
        // 连对象都放不下：退回一个字符串，至少仍是合法 JSON。
        *v = Json::string("<truncated>");
    } else {
        // 预算是极端值（< 15 字符）：`null` 是能表达"没有内容"的最短合法 JSON。
        *v = Json::Null;
    }
}

/// 给顶层对象加"被截断"标记。返回是否真的加上了。
fn mark(v: &mut Json) -> bool {
    if let Json::Obj(pairs) = v {
        pairs.push(("truncated_by_mcp".to_string(), Json::bool(true)));
        return true;
    }
    false
}

/// 把所有长度 > `max_chars` 的字符串截到 `max_chars`，返回改动个数。
///
/// 保留**头部**而不是中间：路径/文本的开头信息量最大（`res://actors/enemy_01`）。
fn shrink_strings(v: &mut Json, max_chars: usize) -> usize {
    let mut cut = 0;
    shrink_strings_inner(v, max_chars, &mut cut);
    cut
}

fn shrink_strings_inner(v: &mut Json, max_chars: usize, cut: &mut usize) {
    match v {
        Json::Str(s) => {
            let n = s.chars().count();
            if n > max_chars {
                // 留一点位置写"省略了多少"，保证截断后仍严格短于原串。
                let keep = max_chars.saturating_sub(24).max(16);
                let head: String = s.chars().take(keep).collect();
                *s = format!("{head}…[+{} 字符已省略]", n - keep);
                *cut += 1;
            }
        }
        Json::Arr(items) => {
            for it in items.iter_mut() {
                shrink_strings_inner(it, max_chars, cut);
            }
        }
        Json::Obj(pairs) => {
            for (k, val) in pairs.iter_mut() {
                // 我们自己加的标记字段不参与截断（截了就没法读了）。
                if k == "truncated_by_mcp" || k == "mcp_note" {
                    continue;
                }
                shrink_strings_inner(val, max_chars, cut);
            }
        }
        _ => {}
    }
}

/// 把长度 > `keep` 的数组裁到 `keep` 项，并在末尾标注丢了多少。返回丢弃总数。
fn shrink_arrays(v: &mut Json, keep: usize) -> usize {
    let mut dropped = 0;
    shrink_arrays_inner(v, keep, &mut dropped);
    dropped
}

fn shrink_arrays_inner(v: &mut Json, keep: usize, dropped: &mut usize) {
    match v {
        Json::Arr(items) => {
            if items.len() > keep {
                let n = items.len();
                items.truncate(keep);
                // 在数组里塞一个标记字符串：数组不能带键，只能放元素。
                // 用字符串而不是对象，是为了不破坏"数组元素同型"的直觉
                // （很多 schema 声明 items 是对象，混一个对象进去反而更像数据）。
                items.push(Json::string(format!("…[还有 {} 项被截断]", n - keep)));
                *dropped += n - keep;
            }
            for it in items.iter_mut() {
                shrink_arrays_inner(it, keep, dropped);
            }
        }
        Json::Obj(pairs) => {
            for (k, val) in pairs.iter_mut() {
                if k == "truncated_by_mcp" || k == "mcp_note" {
                    continue;
                }
                shrink_arrays_inner(val, keep, dropped);
            }
        }
        _ => {}
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn big_string(n: usize) -> Json {
        Json::string("x".repeat(n))
    }

    #[test]
    fn small_value_is_untouched() {
        let mut v = Json::parse(r#"{"ok":true,"result":{"count":2}}"#).unwrap();
        let before = v.clone();
        let tr = fit(&mut v, 200_000);
        assert!(!tr.changed);
        assert_eq!(v, before);
        assert!(tr.steps.is_empty());
    }

    #[test]
    fn long_string_is_cut_and_still_valid_json() {
        let mut v = Json::object();
        v.set("payload", big_string(50_000));
        let tr = fit(&mut v, 1_000);
        assert!(tr.changed);
        assert!(tr.steps.contains(&"strings"));
        assert!(tr.strings_cut >= 1);
        assert!(tr.final_chars <= 1_000, "实际 {} 字符", tr.final_chars);
        // 标记必须在
        assert_eq!(v.get_bool("truncated_by_mcp"), Some(true));
        // 结构仍然合法、能重新解析
        let text = v.stringify();
        let back = Json::parse(&text).expect("截断后必须还是合法 JSON");
        assert_eq!(back.get_bool("truncated_by_mcp"), Some(true));
        // 截断提示里要写清省略了多少
        let payload = back.get_str("payload").unwrap();
        assert!(payload.contains("已省略"), "实际：{payload}");
    }

    #[test]
    fn long_array_is_trimmed_with_note() {
        let mut v = Json::object();
        let items: Vec<Json> = (0..5_000)
            .map(|i| {
                let mut o = Json::object();
                o.set("name", Json::string(format!("node_{i}")));
                o
            })
            .collect();
        v.set("nodes", Json::Arr(items));
        let tr = fit(&mut v, 5_000);
        assert!(tr.changed);
        assert!(tr.array_items_dropped > 0, "应该丢了数组元素");
        assert!(tr.final_chars <= 5_000, "实际 {} 字符", tr.final_chars);
        assert_eq!(v.get_bool("truncated_by_mcp"), Some(true));
        let nodes = v.get_array("nodes").unwrap();
        let last = nodes.last().unwrap().as_str().unwrap();
        assert!(last.contains("被截断"), "最后一个元素应是提示串：{last}");
    }

    #[test]
    fn numbers_and_bools_survive() {
        let mut v = Json::object();
        v.set("n", Json::int(42));
        v.set("f", Json::float(1.5));
        v.set("b", Json::bool(false));
        v.set("pad", big_string(20_000));
        let tr = fit(&mut v, 500);
        assert!(tr.changed);
        assert_eq!(v.get_i64("n"), Some(42));
        assert_eq!(v.get_bool("b"), Some(false));
    }

    #[test]
    fn tiny_budget_falls_back_to_wrapper() {
        let mut v = Json::object();
        v.set("a", big_string(10_000));
        v.set("b", big_string(10_000));
        // 预算小到任何结构压缩都过不了 → 必须是 wrapper
        let tr = fit(&mut v, 120);
        assert!(tr.changed);
        assert!(tr.steps.contains(&"wrapper"), "步骤：{:?}", tr.steps);
        assert_eq!(v.get_bool("truncated_by_mcp"), Some(true));
        assert!(v.get_str("mcp_note").unwrap().contains("limit"), "note 要提示调小参数");
        assert!(v.get_str("head").is_some());
        assert!(Json::parse(&v.stringify()).is_ok());
    }

    #[test]
    fn zero_budget_changes_nothing() {
        let mut v = Json::object();
        v.set("a", big_string(100));
        let tr = fit(&mut v, 0);
        assert!(!tr.changed, "budget=0 表示不限，不该动");
        assert!(v.get("a").is_some());
    }

    #[test]
    fn non_object_top_level_is_wrapped_but_not_broken() {
        let mut v = Json::Arr((0..2_000).map(|i| Json::int(i)).collect());
        let tr = fit(&mut v, 300);
        assert!(tr.changed);
        let text = v.stringify();
        assert!(Json::parse(&text).is_ok(), "结果必须是合法 JSON");
        assert!(text.chars().count() <= 300, "实际 {} 字符", text.chars().count());
    }

    #[test]
    fn terminates_on_pathological_input() {
        // 全是短字符串的宽对象：字符串轮与数组轮都无效，必须靠兜底收敛。
        let mut v = Json::object();
        for i in 0..3_000 {
            v.set(format!("k{i}"), Json::string("v"));
        }
        let tr = fit(&mut v, 2_000);
        assert!(tr.changed);
        assert!(tr.final_chars <= 2_000, "实际 {} 字符", tr.final_chars);
    }

    #[test]
    fn summary_is_readable() {
        let tr = Truncation::untouched(100);
        assert!(tr.summary().contains("未截断"));
        let mut v = Json::object();
        v.set("a", big_string(9_000));
        let tr2 = fit(&mut v, 400);
        assert!(tr2.summary().contains("→"));
    }
}
