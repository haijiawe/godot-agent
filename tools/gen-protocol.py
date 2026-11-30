#!/usr/bin/env python3
"""gen-protocol.py — 把 specs/protocol.toml 生成成两侧代码里的常量。

为什么要有这个脚本（docs/10-directory-rules.md 规则 5）：
    错误码 / 方法名 / 事件名只允许有一个事实来源。手写 -32700 这种字面量，
    第一次能对上，第三次就一定漂移。所以：specs/protocol.toml 写一遍，
    这里生成 C++（引擎侧）与 Rust（控制面）两侧常量，而
    tools/check-layout.py 拒绝生成物之外出现的错误码字面量。

产物：
    engine/modules/agenthost/protocol/errors.gen.h     默认生成（C++）
    control-plane/crates/protocol/src/generated.rs     仅 --rust 时生成

用法：
    python tools/gen-protocol.py                 # 生成/覆盖 C++
    python tools/gen-protocol.py --check         # 只校验，不写文件；不一致退出码 1
    python tools/gen-protocol.py --rust          # 额外生成 Rust
    python tools/gen-protocol.py --out-cpp PATH  # 覆盖输出路径（相对路径按仓库根解析）

------------------------------------------------------------------------------
时间戳与幂等（重要，别改成"每次运行都刷新时间"）

    生成物头部有"生成时间: <UTC ISO8601>"。如果这个时间每次都刷新，文件内容
    就永远在变：--check 会永久失败、git 每次提交都显示脏、代码评审里全是噪声。

    做法是 **内容不变就不写文件**：
      1. 比较时剔除"生成时间"那一行，其余逐字节比（时间戳不进内容比较）；
      2. 相同 → 完全不碰文件，mtime 也不变；
      3. 只有内容真的变了，才写入新的时间戳。
    所以时间戳的含义是"**内容最后一次变化**的时间"，不是"最后一次运行的
    时间"。这也是 --check 能连跑两次都通过的原因。

    （没有采用 --frozen-time / SOURCE_DATE_EPOCH 那套：那需要调用方记住多传
    一个参数，忘了就又变成"每次都变"，而"内容变才写"不需要任何人记住任何事。）
------------------------------------------------------------------------------
"""

from __future__ import annotations

import argparse
import datetime as _dt
import re
import sys
import tomllib
from pathlib import Path

# 仓库根：从本文件位置推导，绝不写死盘符（docs/10 规则 7：根可以随便挪）
ROOT = Path(__file__).resolve().parent.parent
SPEC = ROOT / "specs" / "protocol.toml"

DEFAULT_CPP = Path("engine/modules/agenthost/protocol/errors.gen.h")
DEFAULT_RUST = Path("control-plane/crates/protocol/src/generated.rs")

# 时间戳那一行的识别键：比较内容时整行剔除
TIME_KEY = "生成时间:"

# 转写标识符时认的"词"：字母数字连写为一词，其余字符（. / _ - $ 空格）都算分隔符
WORD_RE = re.compile(r"[A-Za-z0-9]+")

# Windows 控制台默认 GBK，中文会变乱码；输出统一走 UTF-8（同 check-layout.py）
try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    sys.stderr.reconfigure(encoding="utf-8", errors="replace")
except (AttributeError, OSError):
    pass


# =============================================================================
# 读事实来源
# =============================================================================
def load_spec() -> dict:
    if not SPEC.is_file():
        die(f"找不到事实来源 {SPEC}")
    with SPEC.open("rb") as f:
        return tomllib.load(f)


def req(table: dict, key: str, where: str):
    """取必填字段；缺了就报清楚哪个 key 缺，别抛 KeyError 糊弄人。"""
    if key not in table:
        die(f"specs/protocol.toml 的 {where} 缺少字段 {key!r}")
    return table[key]


def die(msg: str) -> None:
    print(f"gen-protocol: {msg}", file=sys.stderr)
    raise SystemExit(2)


# =============================================================================
# 标识符转写
# =============================================================================
def words(raw: str) -> list[str]:
    """'agent.hello' → ['agent', 'hello']；'$/cancel' → ['cancel']；'parse_error' → ['parse', 'error']。"""
    return WORD_RE.findall(raw)


def pascal(raw: str) -> str:
    parts = words(raw)
    if not parts:
        die(f"无法把 {raw!r} 转成 PascalCase")
    return "".join(p[0].upper() + p[1:] for p in parts)


def screaming_snake(raw: str) -> str:
    parts = words(raw)
    if not parts:
        die(f"无法把 {raw!r} 转成 SCREAMING_SNAKE")
    return "_".join(p.upper() for p in parts)


def unique_names(items: list[dict], kind: str) -> dict[str, str]:
    """{'agent.hello': 'AgentHello', ...} —— raw 名 → 常量后缀。

    顺带检查转写后是否撞名：撞了就是真问题（两条协议名会变成同一个常量），
    直接失败比生成一份互相覆盖的常量好。
    """
    mapping: dict[str, str] = {}
    owner: dict[str, str] = {}  # suffix → raw
    for item in items:
        raw = req(item, "name", f"[[{kind}]]")
        suffix = pascal(raw)
        if suffix in owner:
            die(f"{kind} 名 {raw!r} 与 {owner[suffix]!r} 转写后都是 {suffix!r}，会撞常量")
        owner[suffix] = raw
        mapping[raw] = suffix
    return mapping


# =============================================================================
# 字符串转义
# =============================================================================
def escape_cpp(s: str) -> str:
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
            out.append("\\x%02x" % ord(ch))
        else:
            out.append(ch)  # 中文原样保留：文件是 UTF-8 无 BOM
    return "".join(out)


def escape_rust(s: str) -> str:
    # Rust 的 \\ \" \n \r \t 与 C 一致；控制字符用 \u{..}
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
            out.append(ch)
    return "".join(out)


def cpp_str(s: str | None) -> str:
    return "nullptr" if s is None else f'"{escape_cpp(s)}"'


def rust_str(s: str | None) -> str:
    return "None" if s is None else f'Some("{escape_rust(s)}")'


# =============================================================================
# 时间戳 / 幂等比较
# =============================================================================
def utc_stamp() -> str:
    return _dt.datetime.now(_dt.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def strip_time(text: str) -> str:
    """剔除"生成时间"行，得到用于比较的稳定内容。"""
    return "\n".join(line for line in text.split("\n") if TIME_KEY not in line)


# =============================================================================
# 渲染：C++
# =============================================================================
def render_cpp(spec: dict, stamp: str) -> str:
    version = int(req(spec, "version", "根"))
    wire = str(req(spec, "wire", "根"))
    wire_label = str(spec.get("wire_label", ""))
    port = int(req(spec, "default_port", "根"))
    max_frame = int(req(spec, "max_frame_bytes", "根"))
    bin_threshold = int(req(spec, "binary_threshold", "根"))

    conn = req(spec, "connection", "根")
    binary = req(spec, "binary", "根")
    errors = list(req(spec, "error", "根"))
    methods = list(req(spec, "method", "根"))
    events = list(req(spec, "event", "根"))

    if not errors:
        die("specs/protocol.toml 里一条 [[error]] 都没有，协议不成立")

    err_names = unique_names(errors, "error")
    method_names = unique_names(methods, "method")
    event_names = unique_names(events, "event")

    L: list[str] = []
    a = L.append

    # ---- 文件头 ----
    a("// GENERATED BY tools/gen-protocol.py — DO NOT EDIT")
    a("// 源文件: specs/protocol.toml")
    a(f"// {TIME_KEY} {stamp}（UTC；含义：内容最后一次变化的时间，不是最后一次运行）")
    a("//")
    a("// 为什么是生成物：错误码 / 方法名 / 事件名只有一个事实来源（specs/protocol.toml）。")
    a("// 手写成 -32700 这种字面量必然漂移，tools/check-layout.py 会拒绝生成物之外的字面量。")
    a("// 改协议只改 toml，然后: python tools/gen-protocol.py")
    a("//")
    a("// 编码注意：本文件是 UTF-8 无 BOM，且含中文字符串。MSVC 在 GBK 代码页(936)下")
    a("// 不加 /utf-8 会把这些字节按 GBK 解释，报 C4819 + C2001（字符串字面量未闭合）。")
    a("// Godot 自身构建已加该开关：platform/windows/detect.py 里 env.AppendUnique(CCFLAGS=[\"/utf-8\"])。")
    a("// 你自己的独立编译单元若 include 本文件，也要加 /utf-8。")
    a("")
    a("#pragma once")
    a("")
    a("namespace agenthost::rpc {")
    a("")

    # ---- 协议版本与全局标量 ----
    a("// ===========================================================================")
    a("// 协议版本与全局标量")
    a("// ===========================================================================")
    a("")
    a(f"inline constexpr int kProtocolVersion = {version};")
    a(f'// 帧里 "jsonrpc" 成员的字面值。JSON-RPC 2.0 钉死为 "2.0"。')
    a(f'inline constexpr const char *kWireVersion = "{escape_cpp(wire)}";')
    if wire_label:
        a(f'// 协议名声，只用于文档与日志，**不进线上帧**。')
        a(f'inline constexpr const char *kWireLabel = "{escape_cpp(wire_label)}";')
    a(f"inline constexpr int kDefaultPort = {port};")
    a(f"inline constexpr int kMaxFrameBytes = {max_frame};")
    a(f"// 超过这个字节数的载荷走二进制旁路（文本帧只留引用）")
    a(f"inline constexpr int kBinaryThreshold = {bin_threshold};")
    a(f'inline constexpr const char *kBinaryReferenceField = "{escape_cpp(str(req(binary, "reference_field", "[binary]")))}";')
    a("")
    a(f"inline constexpr int kHandshakeTimeoutMs = {int(req(conn, 'handshake_timeout_ms', '[connection]'))};")
    a(f"inline constexpr int kHeartbeatMs = {int(req(conn, 'heartbeat_ms', '[connection]'))};")
    a(f"inline constexpr int kIdleTimeoutMs = {int(req(conn, 'idle_timeout_ms', '[connection]'))};")
    a(f"inline constexpr int kMaxPeers = {int(req(conn, 'max_peers', '[connection]'))};")
    a(f"inline constexpr bool kTokenRequired = {'true' if req(conn, 'token_required', '[connection]') else 'false'};")
    a("")

    # ---- 错误码枚举 ----
    a("// ===========================================================================")
    a("// 错误码")
    a("//")
    a("// 数值就是 JSON-RPC 线上的数值：-32700..-32600 标准区，-32001..-32099 我们保留。")
    a("// 增删错误码只改 specs/protocol.toml；删改字段必须提升 version。")
    a("// ===========================================================================")
    a("")
    a("enum class ErrorCode : int {")
    for e in errors:
        code = int(req(e, "code", "[[error]]"))
        a(f"    {pascal(str(req(e, 'name', '[[error]]')))} = {code},")
    a("};")
    a("")
    a(f"inline constexpr int kErrorCount = {len(errors)};")
    a("")
    for e in errors:
        raw = str(req(e, "name", "[[error]]"))
        suffix = err_names[raw]
        hint = e.get("hint")
        a(f"// {raw}")
        a(f'inline constexpr const char *kErrorName{suffix} = "{escape_cpp(raw)}";')
        a(f"inline constexpr const char *kErrorMessage{suffix} = {cpp_str(str(req(e, 'message', '[[error]]')))};")
        a(f"inline constexpr const char *kErrorHint{suffix} = {cpp_str(None if hint is None else str(hint))};")
        a(f"inline constexpr const char *kErrorRetry{suffix} = {cpp_str(str(req(e, 'retry', '[[error]]')))};")
        a("")

    # ---- 查表函数（只有查表，没有业务逻辑）----
    a("// ===========================================================================")
    a("// 错误码查表：按 code 取值，只做搬运，不含业务逻辑")
    a("// ===========================================================================")
    a("")

    def lookup(fn: str, pick) -> None:
        a(f"inline const char *{fn}(ErrorCode code) {{")
        a("    switch (code) {")
        for e in errors:
            raw = str(req(e, "name", "[[error]]"))
            suffix = err_names[raw]
            a(f"        case ErrorCode::{suffix}:")
            a(f"            return {pick(suffix)};")
        a("    }")
        a("    return nullptr;")
        a("}")
        a("")

    lookup("error_name", lambda s: f"kErrorName{s}")
    lookup("error_message", lambda s: f"kErrorMessage{s}")
    lookup("error_hint", lambda s: f"kErrorHint{s}")
    lookup("error_retry", lambda s: f"kErrorRetry{s}")

    # ---- 方法名 ----
    a("// ===========================================================================")
    a("// 控制面方法名（工具方法 scene.* / resource.* 在 specs/tools/*.toml，不在这里）")
    a("// ===========================================================================")
    a("")
    for m in methods:
        raw = str(req(m, "name", "[[method]]"))
        a(f'inline constexpr const char *kMethod{method_names[raw]} = "{escape_cpp(raw)}";')
    a("")

    # ---- 事件名 ----
    a("// ===========================================================================")
    a("// 事件名（服务端主动推送的通知帧）")
    a("// ===========================================================================")
    a("")
    for ev in events:
        raw = str(req(ev, "name", "[[event]]"))
        a(f'inline constexpr const char *kEvent{event_names[raw]} = "{escape_cpp(raw)}";')
    a("")

    # ---- 二进制旁路 ----
    kinds = list(req(binary, "kinds", "[binary]"))
    a("// ===========================================================================")
    a("// 二进制旁路帧类型")
    a("//")
    a("// 文本帧只给引用（kBinaryReferenceField），实体走二进制帧。")
    a("// ===========================================================================")
    a("")
    a("enum class BinaryKind : unsigned char {")
    kind_seen: set[str] = set()
    for k in kinds:
        name = pascal(str(req(k, "name", "[binary].kinds")))
        if name in kind_seen:
            die(f"[binary].kinds 里 {name!r} 重复")
        kind_seen.add(name)
        a(f"    {name} = 0x{int(req(k, 'id', '[binary].kinds')):02X},")
    a("};")
    a("")
    a('// 头部布局："u8:kind" 这种字符串由编解码侧解析，顺序即线上顺序')
    a("inline constexpr const char *kBinaryHeaderLayout[] = {")
    for field in req(binary, "header_layout", "[binary]"):
        a(f'    "{escape_cpp(str(field))}",')
    a("};")
    a("")

    a("} // namespace agenthost::rpc")
    a("")
    return "\n".join(L)


# =============================================================================
# 渲染：Rust（--rust 才走；crates/protocol 尚未创建）
# =============================================================================
def render_rust(spec: dict, stamp: str) -> str:
    version = int(req(spec, "version", "根"))
    errors = list(req(spec, "error", "根"))
    methods = list(req(spec, "method", "根"))
    events = list(req(spec, "event", "根"))

    # 转写撞名检查：生成前失败，好过生成一份互相覆盖的常量
    unique_names(errors, "error")
    unique_names(methods, "method")
    unique_names(events, "event")

    L: list[str] = []
    a = L.append

    a("// GENERATED BY tools/gen-protocol.py — DO NOT EDIT")
    a("// 源文件: specs/protocol.toml")
    a(f"// {TIME_KEY} {stamp}（UTC；含义：内容最后一次变化的时间，不是最后一次运行）")
    a("//")
    a("// 改协议只改 specs/protocol.toml，然后: python tools/gen-protocol.py --rust")
    a("")
    a("#![allow(clippy::unreadable_literal)]")
    a("")
    a(f"pub const PROTOCOL_VERSION: i32 = {version};")
    a("")

    # ---- 错误码 ----
    a("/// JSON-RPC 2.0 错误码。数值就是线上的数值，不要另建映射表。")
    a("#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash)]")
    a("pub enum ErrorCode {")
    for e in errors:
        name = pascal(str(req(e, "name", "[[error]]")))
        code = int(req(e, "code", "[[error]]"))
        doc = str(req(e, "message", "[[error]]")).replace("\n", " ")
        a(f"    /// {doc}")
        a(f"    {name} = {code},")
    a("}")
    a("")
    a("impl ErrorCode {")
    a("    /// 线上数值（i32）。")
    a("    pub const fn wire_code(self) -> i32 {")
    a("        self as i32")
    a("    }")
    a("")
    a("    /// 机器名（snake_case），日志与 data.error_name 用。")
    a("    pub const fn name(self) -> &'static str {")
    a("        match self {")
    for e in errors:
        name = pascal(str(req(e, "name", "[[error]]")))
        a(f'            ErrorCode::{name} => "{escape_rust(str(req(e, "name", "[[error]]")))}",')
    a("        }")
    a("    }")
    a("")
    a("    /// 给人看的一句话。")
    a("    pub const fn message(self) -> &'static str {")
    a("        match self {")
    for e in errors:
        name = pascal(str(req(e, "name", "[[error]]")))
        a(f'            ErrorCode::{name} => "{escape_rust(str(req(e, "message", "[[error]]")))}",')
    a("        }")
    a("    }")
    a("")
    a("    /// 能让 agent 自我纠正的一句话；没有就是 None。")
    a("    pub const fn hint(self) -> Option<&'static str> {")
    a("        match self {")
    for e in errors:
        name = pascal(str(req(e, "name", "[[error]]")))
        hint = e.get("hint")
        a(f"            ErrorCode::{name} => {rust_str(None if hint is None else str(hint))},")
    a("        }")
    a("    }")
    a("")
    a("    /// 重试策略标记（none 以外的语义由控制面解释）。")
    a("    pub const fn retry(self) -> &'static str {")
    a("        match self {")
    for e in errors:
        name = pascal(str(req(e, "name", "[[error]]")))
        a(f'            ErrorCode::{name} => "{escape_rust(str(req(e, "retry", "[[error]]")))}",')
    a("        }")
    a("    }")
    a("")
    a("    /// 线上的 i32 → 强类型。未知码返回 None，由调用方兜底。")
    a("    pub const fn from_wire(code: i32) -> Option<Self> {")
    a("        match code {")
    for e in errors:
        name = pascal(str(req(e, "name", "[[error]]")))
        code = int(req(e, "code", "[[error]]"))
        a(f"            {code} => Some(ErrorCode::{name}),")
    a("            _ => None,")
    a("        }")
    a("    }")
    a("}")
    a("")

    # ---- 方法名 ----
    a("// ---------------------------------------------------------------------------")
    a("// 控制面方法名")
    a("// ---------------------------------------------------------------------------")
    a("")
    for m in methods:
        raw = str(req(m, "name", "[[method]]"))
        a(f'pub const METHOD_{screaming_snake(raw)}: &str = "{escape_rust(raw)}";')
    a("")

    # ---- 事件名 ----
    a("// ---------------------------------------------------------------------------")
    a("// 事件名")
    a("// ---------------------------------------------------------------------------")
    a("")
    for ev in events:
        raw = str(req(ev, "name", "[[event]]"))
        a(f'pub const EVENT_{screaming_snake(raw)}: &str = "{escape_rust(raw)}";')
    a("")
    return "\n".join(L)


# =============================================================================
# 写盘 / 校验
# =============================================================================
def rel(p: Path) -> str:
    try:
        return p.relative_to(ROOT).as_posix()
    except ValueError:
        return str(p)


def resolve(override: str | None, default: Path) -> Path:
    p = Path(override) if override else default
    return p if p.is_absolute() else (ROOT / p)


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
        print(f"          → 跑 python tools/gen-protocol.py 重新生成")
        return False

    path.parent.mkdir(parents=True, exist_ok=True)
    # 显式 UTF-8 无 BOM + LF：生成物里有中文，别让 Windows 默认编码掺进来
    path.write_bytes(text.encode("utf-8"))
    print(f"[{label}] 已写入  {rel(path)}")
    return True


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(
        description="specs/protocol.toml → 两侧协议常量",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog=(
            "幂等：内容不变就不写文件，所以 --check 连跑两次都通过。\n"
            "时间戳只反映内容最后一次变化的时间。"
        ),
    )
    ap.add_argument("--check", action="store_true", help="只校验生成物与源一致；不一致退出码 1，不写文件")
    ap.add_argument("--rust", action="store_true", help="额外生成 Rust（control-plane/crates/protocol）")
    ap.add_argument("--out-cpp", default=None, metavar="PATH", help=f"覆盖 C++ 输出路径（默认 {DEFAULT_CPP.as_posix()}）")
    ap.add_argument("--out-rust", default=None, metavar="PATH", help=f"覆盖 Rust 输出路径（默认 {DEFAULT_RUST.as_posix()}）")
    args = ap.parse_args(argv)

    spec = load_spec()
    stamp = utc_stamp()

    ok = True
    ok &= emit(resolve(args.out_cpp, DEFAULT_CPP), render_cpp(spec, stamp), args.check, "C++")

    if args.rust:
        rust_path = resolve(args.out_rust, DEFAULT_RUST)
        if not args.check and rust_path == (ROOT / DEFAULT_RUST):
            # crates/protocol 还没登记成 active：建目录可以，但别忘了 README 头部块，
            # 否则 check-layout.py 会报"缺少 README.md 或其头部块"。
            print("[Rust] 注意：control-plane/crates/protocol/README.md 需与 specs/layout.toml 头部块一致")
        ok &= emit(rust_path, render_rust(spec, stamp), args.check, "Rust")
    elif args.check and (ROOT / DEFAULT_RUST).exists():
        # --check 必须把 Rust 侧也校验掉，否则"只改 spec 忘了重新生成 Rust"会静默通过。
        # 但只在生成物**已经存在**时才校验：还没建 crate 的机器上不该因此报错。
        ok &= emit(ROOT / DEFAULT_RUST, render_rust(spec, stamp), True, "Rust")
    else:
        # 不带 --rust 时不生成 Rust 侧（它只属于控制面，引擎侧构建不需要它）。
        # 注意报告里不能说"生成物还不存在"——它很可能存在，只是这次没要求重新生成。
        print("跳过 Rust（未加 --rust；不重新生成 control-plane/crates/protocol/src/generated.rs）")

    if args.check and not ok:
        print("FAIL  —  生成物与 specs/protocol.toml 不一致")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())