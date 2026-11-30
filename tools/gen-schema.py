#!/usr/bin/env python3
"""gen-schema.py — 把 specs/tools/*.toml 生成成 Rust 静态表（+ 一份调试用 JSON）。

为什么要有这个脚本（docs/10-directory-rules.md 规则 5：一份事实来源）：
    specs/tools/*.toml 里写着 78 个工具的机器可读契约：参数名、类型、上下界、默认值、
    能力位、tier、可能返回的错误码。引擎侧 C++ 手写了一份参数表，Rust 侧如果也手写，
    两份一旦不一致，`tools.schema` 就会骗 agent —— agent 按 schema 传 depth=2，
    引擎按 3 执行，双方都不报错，只是结果不对。这种错误最难查。

    所以 Rust 侧不手写：这里从 toml 生成，--check 让不一致在提交前炸出来。

产物：
    control-plane/crates/schema/src/tools.gen.rs   默认生成（Rust 静态表，只有数据）
    control-plane/crates/schema/tools.json         仅 --json 时生成（MCP 调试 / 外部工具）

用法：
    python tools/gen-schema.py                    # 生成/覆盖 Rust
    python tools/gen-schema.py --check            # 只校验，不写文件；不一致退出码 1
    python tools/gen-schema.py --json             # 额外生成 tools.json
    python tools/gen-schema.py --out-rs PATH      # 覆盖 Rust 输出路径（相对仓库根）
    python tools/gen-schema.py --out-json PATH    # 覆盖 JSON 输出路径

-----------------------------------------------------------------------------
时间戳与幂等（同 tools/gen-protocol.py，别改成"每次运行都刷新时间"）

    生成物头部有"生成时间: <UTC ISO8601>"。如果它每次都刷新，文件内容就永远在变：
    --check 永久失败、git 每次提交都脏、评审里全是噪声。做法是 **内容不变就不写文件**：
      1. 比较时剔除"生成时间"那一行，其余逐字节比；
      2. 相同 → 完全不碰文件（mtime 也不变）；
      3. 只有内容真变了，才写入新的时间戳。
    所以时间戳的含义是"**内容最后一次变化**的时间"。tools.json 里的时间戳也单独占一行，
    同样在比较时剔除。
-----------------------------------------------------------------------------
"""

from __future__ import annotations

import argparse
import datetime as _dt
import json
import sys
import tomllib
from pathlib import Path

# 仓库根：从本文件位置推导，绝不写死盘符（docs/10 规则 7：根可以随便挪）
ROOT = Path(__file__).resolve().parent.parent
SPEC_DIR = ROOT / "specs" / "tools"

DEFAULT_RS = Path("control-plane/crates/schema/src/tools.gen.rs")
DEFAULT_JSON = Path("control-plane/crates/schema/tools.json")

# 时间戳那一行的识别键：比较内容时整行剔除
TIME_KEY = "生成时间:"

# specs/tools/*.toml 头注释里允许出现的参数类型（超集，新增类型先改这里）
PARAM_TYPES = {
    "string": "String",
    "int": "Int",
    "float": "Float",
    "bool": "Bool",
    "array": "Array",
    "object": "Object",
    "handle": "Handle",
    "path": "Path",
    "enum": "Enum",
}

TIERS = ("T1", "T2", "T3")

# Windows 控制台默认 GBK，中文会变乱码；输出统一走 UTF-8（同 check-layout.py）
try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    sys.stderr.reconfigure(encoding="utf-8", errors="replace")
except (AttributeError, OSError):
    pass


def die(msg: str) -> None:
    print(f"gen-schema: {msg}", file=sys.stderr)
    raise SystemExit(2)


def rel(p: Path) -> str:
    try:
        return p.relative_to(ROOT).as_posix()
    except ValueError:
        return str(p)


# =============================================================================
# 读事实来源
# =============================================================================
def load_specs() -> tuple[list[str], list[dict]]:
    """读 specs/tools/*.toml，返回 (文件名列表, 工具列表)。

    每个工具补两个字段（只在内存里用，不进生成物之外的任何地方）：
      _source  定义它的文件名，报告"改契约去哪个文件"时用
      _file_ns 定义文件声明的 namespace，用来发现"名字首段 != 文件 namespace"的跨域工具
    """
    files = sorted(SPEC_DIR.glob("*.toml"))
    if not files:
        die(f"在 {rel(SPEC_DIR)} 下没找到任何 *.toml")

    names: list[str] = []
    tools: list[dict] = []
    for fp in files:
        with fp.open("rb") as f:
            spec = tomllib.load(f)
        if "namespace" not in spec:
            die(f"{fp.name} 缺少顶层 namespace")
        names.append(fp.name)
        for t in spec.get("tool", []):
            t = dict(t)
            t["_source"] = fp.name
            t["_file_ns"] = spec["namespace"]
            tools.append(t)
    return names, tools


def req(table: dict, key: str, where: str):
    """取必填字段；缺了就报清楚是哪个工具缺哪个 key，别抛 KeyError 糊弄人。"""
    if key not in table:
        die(f"{where} 缺少字段 {key!r}")
    return table[key]


def as_int(v, where: str) -> int:
    if isinstance(v, bool):  # bool 是 int 的子类，必须挡在 int 前面
        die(f"{where} 是边界值，不能写 true/false")
    if isinstance(v, int):
        return v
    if isinstance(v, float) and v.is_integer():
        return int(v)
    die(f"{where} 只支持整数边界（float 参数请把边界写进 description），拿到 {v!r}")


def default_json_literal(v, where: str) -> str:
    """把 toml 默认值编码成一段 **JSON 文本**（保留类型：2 是 2，"2" 是 "2"）。"""
    if isinstance(v, bool):
        return "true" if v else "false"
    if isinstance(v, int):
        return str(v)
    if isinstance(v, float):
        return repr(v)
    if isinstance(v, str):
        return json.dumps(v, ensure_ascii=False)
    if isinstance(v, list):
        return json.dumps(v, ensure_ascii=False, separators=(",", ":"))
    die(f"{where} 的 default 类型不支持：{type(v).__name__}")


# =============================================================================
# 校验：spec 写错了就在这里失败，不要生成一份"看起来能用"的表
# =============================================================================
def validate(tools: list[dict]) -> None:
    seen: dict[str, str] = {}
    for t in tools:
        name = str(req(t, "name", f"{t['_source']} 的 [[tool]]"))
        where = f"{t['_source']}:{name}"

        # 名字：点分、全局唯一。重复比缺字段更危险（两份定义静默覆盖）
        if "." not in name:
            die(f"{where} 的 name 必须是点分（命名空间.动作）")
        if name in seen:
            die(f"工具 {name!r} 在 {seen[name]} 与 {t['_source']} 里重复定义")
        seen[name] = t["_source"]

        for k in ("summary", "capability", "tier"):
            v = str(req(t, k, where))
            if not v.strip():
                die(f"{where} 的 {k} 是空串")
        tier = str(t["tier"])
        if tier not in TIERS:
            die(f"{where} 的 tier={tier!r} 不在 {TIERS}")

        for k in ("undo", "dry_run", "async"):
            if k in t and not isinstance(t[k], bool):
                die(f"{where} 的 {k} 必须是 true/false")

        # undo=true 必须支持 dry_run（docs/07 §2：没有预演的写操作不许进门）
        if t.get("undo") is True and t.get("dry_run") is not True:
            die(f"{where} undo=true 但 dry_run 不是 true（docs/07：写操作必须可预演）")

        errors = req(t, "errors", where)
        if not isinstance(errors, list):
            die(f"{where} 的 errors 必须是字符串数组")
        for e in errors:
            if not isinstance(e, str) or not e.strip():
                die(f"{where} 的 errors 里有非字符串/空项：{e!r}")

        params = t.get("params", [])
        if not isinstance(params, list):
            die(f"{where} 的 params 必须是表数组（[[tool.params]]）")
        pnames: set[str] = set()
        for p in params:
            pname = str(req(p, "name", f"{where} 的 [[tool.params]]"))
            pwhere = f"{where}.{pname}"
            if pname in pnames:
                die(f"{pwhere} 参数名重复")
            pnames.add(pname)

            ptype = str(req(p, "type", pwhere))
            if ptype not in PARAM_TYPES:
                die(f"{pwhere} 的 type={ptype!r} 不在 {sorted(PARAM_TYPES)}")
            if "required" in p and not isinstance(p["required"], bool):
                die(f"{pwhere} 的 required 必须是 true/false")
            if not str(p.get("description", "")).strip():
                # 空描述 = 给 LLM 的空指针：它会照类型瞎猜
                die(f"{pwhere} 的 description 是空串（每个参数都要说清是什么）")

            if ptype == "enum":
                values = req(p, "values", pwhere)
                if not isinstance(values, list) or not values:
                    die(f"{pwhere} 是 enum 但 values 不是非空数组")
                for v in values:
                    if not isinstance(v, str) or not v.strip():
                        die(f"{pwhere} 的 values 里有非字符串/空项：{v!r}")
            else:
                if "values" in p:
                    die(f"{pwhere} type={ptype} 不该带 values（那是 enum 的字段）")

            if "default" in p:
                dj = default_json_literal(p["default"], pwhere)
                if ptype == "enum" and p["default"] not in p["values"]:
                    die(f"{pwhere} 的 default={p['default']!r} 不在 values 里")
                if ptype == "bool" and not isinstance(p["default"], bool):
                    die(f"{pwhere} 是 bool 但 default 不是 true/false")
                if ptype == "int" and not isinstance(p["default"], int):
                    die(f"{pwhere} 是 int 但 default 不是整数")
                _ = dj
                p["_default_json"] = dj
            else:
                p["_default_json"] = None

            has_min, has_max = "min" in p, "max" in p
            for k in ("min", "max"):
                if k in p:
                    p[f"_{k}"] = as_int(p[k], f"{pwhere} 的 {k}")
                    if ptype not in ("int", "float"):
                        die(f"{pwhere} type={ptype} 不该带 {k}（只有 int/float 有范围）")
                else:
                    p[f"_{k}"] = None
            if has_min and has_max and p["_min"] > p["_max"]:
                die(f"{pwhere} 的 min={p['_min']} > max={p['_max']}")
            if "default" in p and ptype == "int":
                if has_min and p["default"] < p["_min"]:
                    die(f"{pwhere} 的 default={p['default']} 小于 min={p['_min']}")
                if has_max and p["default"] > p["_max"]:
                    die(f"{pwhere} 的 default={p['default']} 大于 max={p['_max']}")

        returns = req(t, "returns", where)
        if not isinstance(returns, list) or not returns:
            die(f"{where} 的 returns 必须是非空数组（[[tool.returns]]）")
        for r in returns:
            fields = req(r, "fields", f"{where} 的 [[tool.returns]]")
            if not isinstance(fields, list) or not fields:
                die(f"{where} 的 returns.fields 必须是非空数组")
            for f in fields:
                if not isinstance(f, str) or not f.strip():
                    die(f"{where} 的 returns.fields 里有非字符串/空项：{f!r}")
            if "notes" in r and not isinstance(r["notes"], str):
                die(f"{where} 的 returns.notes 必须是字符串")


def error_names_outside_protocol(tools: list[dict]) -> list[str]:
    """工具声明的错误码名是否都在 specs/protocol.toml 里。

    名字写错不会让任何检查失败，只会让 tools.schema 告诉 agent 一个不存在的错误
    —— 所以这里主动对比，并把它当警告报出来（修 specs 是仓库主人的事）。
    """
    proto = ROOT / "specs" / "protocol.toml"
    if not proto.is_file():
        return []
    with proto.open("rb") as f:
        spec = tomllib.load(f)
    known = {str(e.get("name")) for e in spec.get("error", [])}
    bad: set[str] = set()
    for t in tools:
        for e in t.get("errors", []):
            if e not in known:
                bad.add(e)
    return sorted(bad)


# =============================================================================
# 字符串转义
# =============================================================================
def escape_rust(s: str) -> str:
    out: list[str] = []
    for ch in s:
        if ch == "\\":
            out.append("\\\\")
        elif ch == '"':
            out.append('\\"')
        elif ch == "\n":
            out.append("\\n")
        elif ch == "\r":
            out.append("\\r")
        elif ch == "\t":
            out.append("\\t")
        elif ord(ch) < 0x20:
            out.append("\\u{%x}" % ord(ch))
        else:
            out.append(ch)  # 中文原样保留：文件是 UTF-8 无 BOM
    return "".join(out)


def rs(s: str | None) -> str:
    return "None" if s is None else f'Some("{escape_rust(s)}")'


def rs_list(items: list[str]) -> str:
    return "&[" + ", ".join(f'"{escape_rust(x)}"' for x in items) + "]"


# =============================================================================
# 渲染：Rust 静态表
# =============================================================================
def render_rs(files: list[str], tools: list[dict], stamp: str) -> str:
    L: list[str] = []
    a = L.append

    a("// GENERATED BY tools/gen-schema.py — DO NOT EDIT")
    a(f"// 源文件: specs/tools/*.toml（{len(files)} 个文件：{', '.join(files)}；共 {len(tools)} 个工具）")
    a(f"// {TIME_KEY} {stamp}（UTC；含义：内容最后一次变化的时间，不是最后一次运行）")
    a("//")
    a("// 改工具契约只改 specs/tools/*.toml，然后: python tools/gen-schema.py")
    a("// 校验（提交前）: python tools/gen-schema.py --check")
    a("//")
    a("// 这个文件里没有任何逻辑，只有数据。行为（all/find/by_namespace/by_tier/json_schema）")
    a("// 在同 crate 的 lib.rs 里手写。界线固定，是为了让\"改契约\"永远只动 toml。")
    a("")
    a("#![allow(clippy::unreadable_literal)]")
    a("")

    # ---- 类型 ----
    a("/// 参数在线上（JSON）的类型。和 specs/tools/*.toml 的 `type = \"...\"` 一一对应。")
    a("#[derive(Debug, Clone, Copy, PartialEq, Eq)]")
    a("pub enum ParamTy {")
    for wire, variant in PARAM_TYPES.items():
        a(f"    {variant},")
    a("}")
    a("")
    a("impl ParamTy {")
    a("    /// 线上类型名（与 spec 里写的那串一致，用于 tools.json / 调试输出）。")
    a("    pub const fn name(self) -> &'static str {")
    a("        match self {")
    for wire, variant in PARAM_TYPES.items():
        a(f'            ParamTy::{variant} => "{wire}",')
    a("        }")
    a("    }")
    a("}")
    a("")

    # ---- 结构 ----
    a("/// 一个参数的契约。`min`/`max` 只对 int/float 有意义；`values` 只对 enum 有意义。")
    a("#[derive(Debug, Clone, Copy)]")
    a("pub struct ParamSpec {")
    a("    pub name: &'static str,")
    a("    pub ty: ParamTy,")
    a("    pub required: bool,")
    a("    /// 默认值的 **JSON 文本**（保留类型：int 2 / bool false / string \"x\"）。None = 无默认值。")
    a("    pub default_json: Option<&'static str>,")
    a("    pub min: Option<i64>,")
    a("    pub max: Option<i64>,")
    a("    pub values: &'static [&'static str],")
    a("    pub description: &'static str,")
    a("}")
    a("")
    a("/// 返回值说明：字段名列表（给 LLM 看能拿到什么），notes 是补充语义。")
    a("#[derive(Debug, Clone, Copy)]")
    a("pub struct ReturnsSpec {")
    a("    pub fields: &'static [&'static str],")
    a("    pub notes: Option<&'static str>,")
    a("}")
    a("")
    a("/// 一个工具的完整契约。")
    a("#[derive(Debug, Clone, Copy)]")
    a("pub struct ToolDef {")
    a("    pub name: &'static str,")
    a("    /// 名字首段（不是定义文件的 namespace：resource.toml 里也有 fs.* / engine.* 工具）。")
    a("    pub namespace: &'static str,")
    a("    /// 定义它的 spec 文件，改契约就去这里。")
    a("    pub source: &'static str,")
    a("    pub capability: &'static str,")
    a("    /// T1 核心 / T2 扩展 / T3 反射兜底。")
    a("    pub tier: &'static str,")
    a("    pub undo: bool,")
    a("    pub dry_run: bool,")
    a("    pub is_async: bool,")
    a("    pub errors: &'static [&'static str],")
    a("    pub summary: &'static str,")
    a("    pub params: &'static [ParamSpec],")
    a("    pub returns: ReturnsSpec,")
    a("}")
    a("")

    # ---- 工具表（按名字排序，diff 稳定、命名空间自然聚在一起）----
    a(f"/// {len(tools)} 个工具，按名字升序。")
    a("pub static TOOLS: &[ToolDef] = &[")
    for t in tools:
        name = str(t["name"])
        ns = name.split(".")[0]
        a(f"    // {name}    ({t['_source']})")
        a("    ToolDef {")
        a(f'        name: "{escape_rust(name)}",')
        a(f'        namespace: "{escape_rust(ns)}",')
        a(f'        source: "specs/tools/{escape_rust(str(t["_source"]))}",')
        a(f'        capability: "{escape_rust(str(t["capability"]))}",')
        a(f'        tier: "{escape_rust(str(t["tier"]))}",')
        a(
            "        undo: {}, dry_run: {}, is_async: {},".format(
                "true" if t.get("undo") else "false",
                "true" if t.get("dry_run") else "false",
                "true" if t.get("async") else "false",
            )
        )
        a(f'        summary: "{escape_rust(str(t["summary"]))}",')
        a(f"        errors: {rs_list([str(e) for e in t['errors']])},")
        params = t.get("params", [])
        if params:
            a("        params: &[")
            for p in params:
                a(
                    "            ParamSpec {{ name: \"{n}\", ty: ParamTy::{ty}, required: {rq}, "
                    "default_json: {dj}, min: {mn}, max: {mx}, values: {vals}, description: \"{desc}\" }},".format(
                        n=escape_rust(str(p["name"])),
                        ty=PARAM_TYPES[str(p["type"])],
                        rq="true" if p.get("required") else "false",
                        dj=rs(p["_default_json"]),
                        mn="None" if p["_min"] is None else f"Some({p['_min']})",
                        mx="None" if p["_max"] is None else f"Some({p['_max']})",
                        vals=rs_list([str(v) for v in p.get("values", [])]),
                        desc=escape_rust(str(p["description"])),
                    )
                )
            a("        ],")
        else:
            # 显式空表 + 注释：让"这个工具真的没参数"和"生成器漏读了参数"可区分
            a("        params: &[], // 无参数：spec 里没有 [[tool.params]] 块")
        r = t["returns"][0]
        a(
            "        returns: ReturnsSpec {{ fields: {}, notes: {} }},".format(
                rs_list([str(f) for f in r["fields"]]),
                rs(r.get("notes")),
            )
        )
        a("    },")
    a("];")
    a("")
    a("/// 按名字查一个工具（O(n)，n = 44，不值得建索引）。")
    a("pub fn find(name: &str) -> Option<&'static ToolDef> {")
    a("    TOOLS.iter().find(|t| t.name == name)")
    a("}")
    a("")
    return "\n".join(L)


# =============================================================================
# 渲染：tools.json（MCP 调试 / 外部工具用）
# =============================================================================
def render_json(files: list[str], tools: list[dict], stamp: str) -> str:
    doc: dict = {
        # 这行单独成行，比较时被 strip_time 剔除（保证幂等）
        "生成时间": f"{stamp}（UTC；含义：内容最后一次变化的时间）",
        "generated_by": "tools/gen-schema.py — DO NOT EDIT",
        "source": [f"specs/tools/{n}" for n in files],
        "count": len(tools),
        "tools": [],
    }
    for t in tools:
        name = str(t["name"])
        item = {
            "name": name,
            "namespace": name.split(".")[0],
            "source": f"specs/tools/{t['_source']}",
            "capability": str(t["capability"]),
            "tier": str(t["tier"]),
            "undo": bool(t.get("undo")),
            "dry_run": bool(t.get("dry_run")),
            "async": bool(t.get("async")),
            "errors": [str(e) for e in t["errors"]],
            "summary": str(t["summary"]),
            "params": [],
            "returns": {
                "fields": [str(f) for f in t["returns"][0]["fields"]],
                "notes": t["returns"][0].get("notes"),
            },
        }
        for p in t.get("params", []):
            pj: dict = {
                "name": str(p["name"]),
                "type": str(p["type"]),
                "required": bool(p.get("required")),
                "description": str(p["description"]),
            }
            if "default" in p:
                pj["default"] = p["default"]
            if p["_min"] is not None:
                pj["min"] = p["_min"]
            if p["_max"] is not None:
                pj["max"] = p["_max"]
            if p.get("values"):
                pj["values"] = [str(v) for v in p["values"]]
            item["params"].append(pj)
        doc["tools"].append(item)
    # 末尾留一个换行：POSIX 文本文件惯例，也让 diff 不会显示 "\ No newline"
    return json.dumps(doc, ensure_ascii=False, indent=2) + "\n"


# =============================================================================
# 写盘 / 校验
# =============================================================================
def utc_stamp() -> str:
    return _dt.datetime.now(_dt.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def strip_time(text: str) -> str:
    """剔除"生成时间"行，得到用于比较的稳定内容。"""
    return "\n".join(line for line in text.split("\n") if TIME_KEY not in line)


def mismatch_detail(old: str, new: str) -> str:
    """指出**哪一段**不一致：首个差异行 + 该行前后几行。

    只说"过期了"会让人重新 diff 一遍；直接指出第几行，修起来才快。
    """
    a = strip_time(old).split("\n")
    b = strip_time(new).split("\n")
    out: list[str] = []
    n = min(len(a), len(b))
    first = None
    for i in range(n):
        if a[i] != b[i]:
            first = i
            break
    if first is None:
        if len(a) == len(b):
            return ""
        first = n
        out.append(f"          行数不同：现有 {len(a)} 行，应为 {len(b)} 行")
    else:
        out.append(f"          首个差异在第 {first + 1} 行")
    lo = max(0, first - 1)
    for i in range(lo, min(first + 2, len(a))):
        out.append(f"          - 现有 {i + 1}: {a[i][:160]}")
    for i in range(lo, min(first + 2, len(b))):
        out.append(f"          + 应为 {i + 1}: {b[i][:160]}")
    return "\n".join(out)


def emit(path: Path, text: str, check: bool, label: str) -> bool:
    """写或校验。返回 True = 生成物与源一致（或已写出）；False = --check 下不一致。"""
    old = path.read_text(encoding="utf-8", errors="replace") if path.is_file() else None

    # 关键：比较时剔除时间戳行，所以"内容没变"就完全不碰文件
    if old is not None and strip_time(old) == strip_time(text):
        print(f"[{label}] 最新    {rel(path)}")
        return True

    if check:
        state = "缺失" if old is None else "过期"
        print(f"[{label}] {state}    {rel(path)}")
        if old is not None:
            detail = mismatch_detail(old, text)
            if detail:
                print(detail)
        print("          → 跑 python tools/gen-schema.py 重新生成")
        return False

    path.parent.mkdir(parents=True, exist_ok=True)
    # 显式 UTF-8 无 BOM + LF：生成物里全是中文，别让 Windows 默认编码掺进来
    path.write_bytes(text.encode("utf-8"))
    print(f"[{label}] 已写入  {rel(path)}")
    return True


def resolve(override: str | None, default: Path) -> Path:
    p = Path(override) if override else default
    return p if p.is_absolute() else (ROOT / p)


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(
        description="specs/tools/*.toml → Rust 静态表（+ 可选 JSON）",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog=(
            "幂等：内容不变就不写文件，所以 --check 连跑两次都通过。\n"
            "时间戳只反映内容最后一次变化的时间。"
        ),
    )
    ap.add_argument("--check", action="store_true", help="只校验生成物与源一致；不一致退出码 1，不写文件")
    ap.add_argument("--json", action="store_true", help=f"额外生成 {DEFAULT_JSON.as_posix()}")
    ap.add_argument("--out-rs", default=None, metavar="PATH", help=f"覆盖 Rust 输出路径（默认 {DEFAULT_RS.as_posix()}）")
    ap.add_argument("--out-json", default=None, metavar="PATH", help=f"覆盖 JSON 输出路径（默认 {DEFAULT_JSON.as_posix()}）")
    args = ap.parse_args(argv)

    files, tools = load_specs()
    validate(tools)
    tools.sort(key=lambda t: str(t["name"]))  # 排序后才渲染：diff 稳定

    # 跨命名空间工具：名字首段 != 定义文件 namespace。这不是错误（fs.* 就住在 resource.toml），
    # 但值得说一声——有人按文件名找工具会找不到。
    cross = [str(t["name"]) for t in tools if str(t["name"]).split(".")[0] != str(t["_file_ns"])]
    if cross:
        print(f"[info] {len(cross)} 个跨文件工具（按名字首段归组）：{', '.join(cross)}")

    bad = error_names_outside_protocol(tools)
    if bad:
        print(
            f"[WARN] 这些错误码名不在 specs/protocol.toml 里：{', '.join(bad)}"
            "（tools.schema 会告诉 agent 一个不存在的错误）"
        )

    stamp = utc_stamp()
    n_params = sum(len(t.get("params", [])) for t in tools)

    ok = True
    ok &= emit(resolve(args.out_rs, DEFAULT_RS), render_rs(files, tools, stamp), args.check, "Rust")
    if ok or not args.check:
        print(f"       {len(files)} 个 spec 文件 → {len(tools)} 个工具 / {n_params} 个参数")

    json_path = resolve(args.out_json, DEFAULT_JSON)
    if args.json:
        if not args.check:
            # specs/layout.toml 里 control-plane/crates/schema 允许的类型是 [.rs, .toml, .md]，
            # 没有 .json —— 生成它会让 check-layout.py 报一条 warn。改 specs 不是本脚本的事。
            print("[WARN] tools.json 的扩展名不在 specs/layout.toml 的 file_types 里（会有一条 warn）")
        ok &= emit(json_path, render_json(files, tools, stamp), args.check, "JSON")
    elif args.check and json_path.is_file():
        # --check 必须把已存在的 JSON 也校验掉，否则"改了 spec 忘了重新生成"会静默通过。
        ok &= emit(json_path, render_json(files, tools, stamp), True, "JSON")
    else:
        print("跳过 JSON（加 --json 才生成 control-plane/crates/schema/tools.json）")

    if args.check and not ok:
        print("FAIL  —  生成物与 specs/tools/*.toml 不一致")
    elif ok:
        print("OK    —  生成物与 specs/tools/*.toml 一致")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())