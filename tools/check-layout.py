#!/usr/bin/env python3
"""check-layout.py — 目录规则检查器。

把 specs/layout.toml（机器可读真相）与实际磁盘状态、各目录 README 头部块、
以及代码里的依赖方向做比对。任何漂移都是失败。

设计原则（见 docs/10-directory-rules.md）：
  1. 规则必须能被脚本检查，否则不是规则，是愿望。
  2. 只报"能证明的"问题，不猜。看不出来就 warn 而不是 error。
  3. 输出必须能让 agent 直接照做：每条都带路径 + 该干什么。

用法：
    python tools/check-layout.py              # 报告，error 时退出码 1
    python tools/check-layout.py --strict     # warn 也算失败（CI 用）
    python tools/check-layout.py --quiet      # 只在失败时输出
"""

from __future__ import annotations

import argparse
import fnmatch
import re
import sys
import tomllib
from collections import Counter
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LAYOUT = ROOT / "specs" / "layout.toml"

# Windows 控制台默认 GBK，中文会变乱码；输出统一走 UTF-8
try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    sys.stderr.reconfigure(encoding="utf-8", errors="replace")
except (AttributeError, OSError):
    pass

HEADER_RE = re.compile(r"<!--\s*dir\b(.*?)-->", re.S)
FIELD_RE = re.compile(r"^([a-z_]+)\s*:\s*(.*)$")
LIST_RE = re.compile(r"^\[(.*)\]$")

TEXT_SUFFIXES = {
    ".md", ".toml", ".py", ".ps1", ".rs", ".cpp", ".h", ".json",
    ".yaml", ".yml", ".txt", ".cfg", ".gd", ".tscn", ".godot", ".in",
    ".patch", ".sconstruct", ".pyproject",
}

ABSOLUTE_PATH_RE = re.compile(r"(?<![\w/\.])(?:[A-Za-z]:\\|/home/[\w]|/Users/[\w]|/opt/[\w])")

# 生成的代码目录：错误码字面量允许出现在这里
GEN_DIR_MARKERS = ("/gen/", "\\gen\\", "gen.rs", "errors.gen.h")


class Report:
    def __init__(self) -> None:
        self.items: list[tuple[str, str, str]] = []  # (level, path, message)

    def error(self, path: str, message: str) -> None:
        self.items.append(("ERROR", path, message))

    def warn(self, path: str, message: str) -> None:
        self.items.append(("WARN", path, message))

    def ok(self) -> bool:
        return not any(lvl == "ERROR" for lvl, _, _ in self.items)

    def counts(self) -> Counter:
        return Counter(lvl for lvl, _, _ in self.items)


def rel(p: Path) -> str:
    try:
        r = p.relative_to(ROOT)
    except ValueError:
        return str(p)
    s = r.as_posix()
    return s if s else "."


def parse_list(raw: str) -> list[str]:
    raw = raw.strip()
    m = LIST_RE.match(raw)
    if not m:
        # 允许裸字符串当作单元素
        return [raw] if raw else []
    inner = m.group(1).strip()
    if not inner:
        return []
    out = []
    for part in inner.split(","):
        part = part.strip().strip('"').strip("'")
        if part:
            out.append(part)
    return out


def parse_header(readme: Path) -> dict[str, object] | None:
    """解析 README 顶部的 <!-- dir ... --> 块。返回 None 表示缺失/不可解析。"""
    try:
        text = readme.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return None
    m = HEADER_RE.search(text)
    if not m:
        return None
    body = m.group(1)
    out: dict[str, object] = {}
    for line in body.splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        fm = FIELD_RE.match(line)
        if not fm:
            continue
        key, raw = fm.group(1), fm.group(2).strip()
        if key in {"depends", "forbidden", "file_types"} or raw.startswith("["):
            out[key] = parse_list(raw)
        elif key in {"layer", "max_files"}:
            try:
                out[key] = int(raw)
            except ValueError:
                out[key] = raw
        else:
            out[key] = raw
    return out


def effective_depth(relpath: str, exempt_prefixes: list[str]) -> int:
    """算深度时先剥掉被豁免的固定前缀（上游 Godot 强制的 modules/<name>/）。"""
    p = relpath
    for pref in sorted(exempt_prefixes, key=len, reverse=True):
        if p == pref:
            return 1
        if p.startswith(pref + "/"):
            p = "self/" + p[len(pref) + 1 :]
            break
    parts = [x for x in p.split("/") if x and x != "."]
    return len(parts)


def load_layout() -> dict:
    if not LAYOUT.exists():
        print(f"FATAL: 找不到 {LAYOUT}", file=sys.stderr)
        raise SystemExit(2)
    with LAYOUT.open("rb") as f:
        return tomllib.load(f)


def main() -> int:
    ap = argparse.ArgumentParser(description="校验目录规则")
    ap.add_argument("--strict", action="store_true", help="warn 也算失败")
    ap.add_argument("--quiet", action="store_true", help="只在失败时输出")
    ap.add_argument("--max-report", type=int, default=200, help="每类最多打印多少条")
    args = ap.parse_args()

    layout = load_layout()
    g = layout.get("global", {})
    max_depth: int = g.get("max_depth", 4)
    max_width: int = g.get("max_width", 15)
    max_lines: int = g.get("max_file_lines", 1500)
    max_files: int = g.get("max_files_per_dir", 60)
    max_purpose: int = g.get("max_purpose_chars", 80)
    exempt: list[str] = g.get("depth_exempt_prefixes", [])
    abs_check_dirs: list[str] = g.get("absolute_path_check_dirs", [])
    abs_allow: list[str] = g.get("absolute_path_allowlist", [])
    skip_names: set[str] = set(g.get("skip_dirs", []))
    forbidden_dirs: list[str] = [x.lower() for x in g.get("forbidden_dir_names", [])]
    forbidden_files: list[str] = g.get("forbidden_file_patterns", [])

    entries: dict[str, dict] = {}
    for e in layout.get("dir", []):
        p = e.get("path", "")
        if not p:
            r = Report()
            r.error("specs/layout.toml", "有一条 [[dir]] 没有 path")
            report(r, args)
            return 1
        entries[p] = e

    rep = Report()
    checked_dirs: list[str] = []
    on_disk: set[str] = set()

    # ---------------------------------------------------------------- 遍历磁盘
    for dirpath, dirnames, filenames in _walk(skip_names):
        relp = rel(dirpath)
        on_disk.add(relp)
        checked_dirs.append(relp)
        entry = entries.get(relp)

        # 规则 1：每个目录必须在 layout.toml 里登记
        if entry is None:
            rep.error(relp, "目录未在 specs/layout.toml 登记（规则 1：每个目录都要有声明的目的）")
            dirnames[:] = []
            continue

        status = entry.get("status", "active")
        if status not in ("active", "planned"):
            rep.error(relp, f"status 只能是 active/planned，当前是 {status!r}")

        # purpose 质量
        purpose = str(entry.get("purpose", "")).strip()
        if not purpose:
            rep.error(relp, "layout.toml 里 purpose 为空（规则 1）")
        elif len(purpose) > max_purpose:
            rep.warn(relp, f"purpose 有 {len(purpose)} 字，超过 {max_purpose}（说不清 = 没想清）")
        elif purpose in {"待补充", "todo", "TODO", "tbd", "?"}:
            rep.error(relp, f"purpose 是占位符 {purpose!r}，必须写真实目的")

        # 规则 3a：深度
        d = effective_depth(relp, exempt)
        if d > max_depth:
            rep.error(relp, f"深度 {d} 超过上限 {max_depth}（规则 3：分组，不要摊平）")

        # 规则 3b：宽度
        # 条目可以用 max_width 覆盖全局值。允许覆盖是为了让"编号系列"这类目录
        # （docs：编号即阅读顺序，INDEX 是地图）不必为了凑宽度去拆子目录，
        # 但覆盖必须写在 layout.toml 的注释里说明理由。
        width = len([x for x in dirnames if x not in skip_names]) + len(
            [f for f in filenames if f not in {"README.md"}]
        )
        max_width_here = int(entry.get("max_width", max_width))
        if width > max_width_here:
            rep.error(relp, f"直接子项 {width} 个，超过上限 {max_width_here}（规则 3：分组）")

        # 规则 1/2：README 头部块必须存在且与 layout 一致
        readme = dirpath / "README.md"
        header = parse_header(readme)
        if header is None:
            rep.error(relp, "缺少 README.md 或其顶部的 <!-- dir ... --> 头部块（规则 1）")
        else:
            _compare_header(rep, relp, header, entry, purpose)
            hmax = header.get("max_files")
            if isinstance(hmax, int) and hmax > 0:
                max_files_here = hmax
            else:
                max_files_here = int(entry.get("max_files", max_files))
        if header is None:
            max_files_here = int(entry.get("max_files", max_files))

        # 文件名规范 + 文件类型 + 单目录文件数 + 单文件行数
        allowed_types = [str(t).lower() for t in entry.get("file_types", [])]
        file_count = 0
        for f in sorted(filenames):
            fp = dirpath / f
            file_count += 1
            low = f.lower()

            for pat in forbidden_files:
                if fnmatch.fnmatch(low, pat.lower()):
                    rep.error(relp + "/" + f, f"文件名命中禁用模式 {pat!r}（规则 2）")

            if low in forbidden_dirs and low != "readme.md":
                rep.error(relp + "/" + f, f"文件名是禁用词（规则 2）：{f}")

            if allowed_types and f != "README.md":
                suffix = _suffix(fp)
                if suffix and suffix not in allowed_types:
                    rep.warn(
                        relp + "/" + f,
                        f"扩展名 {suffix} 不在该目录允许的类型 {allowed_types} 内（规则 3）",
                    )

            if suffix_is_text(fp) and f != ".sconsign.dblite":
                n = _line_count(fp)
                if n is not None and n > max_lines:
                    rep.warn(
                        relp + "/" + f,
                        f"{n} 行，超过 {max_lines}（规则 7：按概念拆，别靠一个巨文件）",
                    )

        if file_count > max_files_here:
            rep.warn(relp, f"文件数 {file_count} 超过上限 {max_files_here}（该拆了）")

        # 规则 7：可执行产物里不许硬编码绝对路径
        if _under_any(relp, abs_check_dirs):
            for fp in sorted(dirpath.rglob("*")):
                if not fp.is_file():
                    continue
                rf = rel(fp)
                if any(rf == a or rf.startswith(a.rstrip("/") + "/") for a in abs_allow):
                    continue
                if not suffix_is_text(fp) or _line_count(fp, cap=200_000) is None:
                    continue
                try:
                    text = fp.read_text(encoding="utf-8", errors="replace")
                except OSError:
                    continue
                for lineno, line in enumerate(text.splitlines(), 1):
                    if ABSOLUTE_PATH_RE.search(line):
                        rep.error(
                            rf,
                            f"第 {lineno} 行出现绝对路径（规则 7）：挪目录就会全废",
                        )
                        break

    # ------------------------------------------------ planned 目录不存在是正常的
    for p, e in entries.items():
        if e.get("status") == "planned" and p not in on_disk:
            continue
        if e.get("status", "active") == "active" and p not in on_disk:
            rep.error(p, "layout.toml 声明 status=active 但目录不存在")

    # ------------------------------------------------------------- 依赖方向（规则 4）
    _check_dependency_direction(rep, entries)

    # ------------------------------------------------------ 错误码字面量（规则 5）
    _check_error_code_literals(rep)

    # ------------------------------------------------ 补丁三件套（AGENTS 规则 1）
    _check_patch_companions(rep)

    # ------------------------------------------- 引擎内 HTTP 边界（AGENTS §2.3）
    _check_http_boundary(rep)

    report(rep, args, len(checked_dirs), len(entries))
    return 0 if (rep.ok() and not (args.strict and rep.counts().get("WARN"))) else 1


def _walk(skip_names: set[str]):
    for dirpath, dirnames, filenames in __import__("os").walk(ROOT):
        cur = Path(dirpath)
        # 剪枝：按名字跳过 + 跳过不在 layout 覆盖范围的隐藏工具目录
        dirnames[:] = sorted(
            d for d in dirnames if d not in skip_names
        )
        if cur == ROOT:
            dirnames[:] = [d for d in dirnames if d not in {"node_modules"}]
        yield cur, dirnames, sorted(filenames)


def _suffix(p: Path) -> str:
    name = p.name.lower()
    # 处理 .gen.h / .d.ts 这类双后缀
    if name.endswith(".gen.h"):
        return ".h"
    if name.endswith(".gen.cpp"):
        return ".cpp"
    return p.suffix.lower()


def suffix_is_text(p: Path) -> bool:
    s = _suffix(p)
    if s in TEXT_SUFFIXES:
        return True
    return p.name in {"SConstruct", "SCsub", "config.py", "Makefile", "Cargo.toml"}


def _line_count(p: Path, cap: int | None = None) -> int | None:
    try:
        if p.stat().st_size > (8 * 1024 * 1024):
            return None
        data = p.read_bytes()
    except OSError:
        return None
    return data.count(b"\n") + (0 if data.endswith(b"\n") or not data else 1)


def _compare_header(rep: Report, relp: str, header: dict, entry: dict, purpose: str) -> None:
    hp = str(header.get("purpose", "")).strip()
    if hp != purpose:
        rep.error(
            f"{relp}/README.md",
            f"头部块 purpose 与 layout.toml 不一致：README={hp!r} layout={purpose!r}",
        )
    ho = str(header.get("owner", "")).strip()
    eo = str(entry.get("owner", "")).strip()
    if ho != eo:
        rep.error(f"{relp}/README.md", f"头部块 owner={ho!r} 与 layout owner={eo!r} 不一致")
    hl = header.get("layer")
    el = entry.get("layer")
    if hl != el:
        rep.error(f"{relp}/README.md", f"头部块 layer={hl!r} 与 layout layer={el!r} 不一致")
    hd = header.get("depends")
    ed = list(entry.get("depends", []))
    if isinstance(hd, list) and set(hd) != set(ed):
        rep.error(
            f"{relp}/README.md",
            f"头部块 depends={hd} 与 layout depends={ed} 不一致（集合须相等）",
        )
    hf = header.get("forbidden")
    ef = list(entry.get("forbidden", []))
    if isinstance(hf, list) and set(hf) != set(ef):
        rep.error(
            f"{relp}/README.md",
            f"头部块 forbidden={hf} 与 layout forbidden={ef} 不一致",
        )


def _under_any(relp: str, prefixes: list[str]) -> bool:
    if relp == ".":
        return False
    return any(relp == p or relp.startswith(p.rstrip("/") + "/") for p in prefixes)


def _check_patch_companions(rep: Report) -> None:
    """每个 patch 必须带同名 `.md` 与一条**提到它**的 ADR（AGENTS 规则 1）。

    这两件事以前只写在 engine/patches/README.md 里，靠自觉——补丁 0001 就缺了
    这两件（2026-11-29 才补上）。现在缺了直接 error：没有说明的补丁等于把
    "为什么改上游"丢给下一个人去猜。
    """
    pdir = ROOT / "engine" / "patches"
    if not pdir.is_dir():
        return
    adr_dir = ROOT / "adr"
    adr_text = ""
    if adr_dir.is_dir():
        for f in sorted(adr_dir.glob("*.md")):
            try:
                adr_text += f.read_text(encoding="utf-8", errors="replace")
            except OSError:
                continue
    for patch in sorted(pdir.glob("*.patch")):
        if not patch.with_suffix(".md").exists():
            rep.error(rel(patch), "补丁缺同名 .md（为什么必须改上游、改了哪几行、上游修复后怎么撤）")
        if patch.name not in adr_text:
            rep.error(rel(patch), f"补丁没有对应 ADR：adr/*.md 里没有任何一篇提到 {patch.name}")


def _check_http_boundary(rep: Report) -> None:
    """HTTP/TLS 头只许出现在 `dispatch/llm_stream.*`（AGENTS §2.3、ADR 0007）。

    引擎内只允许一条 LLM 循环。这条检查把"第二处 HTTP 逻辑"挡在 include 这一层：
    想加 `HTTPClient`/`HTTPRequest` 就得先改这张白名单，而改白名单必须在 review 里
    说清为什么。挡不住自己写 socket（那只能靠 review），但挡住"顺手加个请求"的常见路径。
    """
    base = ROOT / "engine" / "modules" / "agenthost"
    if not base.is_dir():
        return
    allowed = {"dispatch/llm_stream.h", "dispatch/llm_stream.cpp"}
    pat = re.compile(
        r'^\s*#\s*include\s+"core/io/(?:http_client|http_request|tls_options|stream_peer_tls)\.h"'
    )
    for fp in sorted(list(base.rglob("*.cpp")) + list(base.rglob("*.h"))):
        key = rel(fp).replace("engine/modules/agenthost/", "")
        if key in allowed:
            continue
        try:
            text = fp.read_text(encoding="utf-8", errors="replace")
        except OSError:
            continue
        if pat.search(text):
            rep.error(rel(fp), "引擎内 HTTP 只许出现在 dispatch/llm_stream.*（AGENTS §2.3、ADR 0007）")


def _check_dependency_direction(rep: Report, entries: dict[str, dict]) -> None:
    """扫 C++ #include，检查两件事（规则 4）：

    1. 模块内子目录之间：下层不许依赖上层，也不许依赖 forbidden 里列出的目录；
    2. 引擎头（core/ scene/ servers/ editor/ …）：某个目录的 forbidden 里写了同名项，
       就真的不许 include 它。

    归属目录取**最深的已登记路径**。以前只取 agenthost/ 下的第一段，于是
    tools/builtin/scene 这类更深条目的 forbidden 永远不会被读到——写在 specs 里、
    看起来像约束，实际一条都没检查过（2026-11-29 修）。

    模块根（register_types.cpp 那两个引导文件）不参与：它是引擎的入口，按定义
    同时认识 runtime/ 与 core/，没有"属于哪一层"这回事。
    """
    base = ROOT / "engine" / "modules" / "agenthost"
    if not base.is_dir():
        return
    prefix = "engine/modules/agenthost"
    sub_dirs = sorted(
        (p for p in entries if p.startswith(prefix + "/")),
        key=len,
        reverse=True,
    )
    idx: dict[str, str] = {}  # 第一段子目录名 -> layout path（跨目录依赖按它归类）
    for p in sub_dirs:
        sub = p[len(prefix) + 1 :].split("/")[0]
        idx.setdefault(sub, p)
    layer_of = {p: int(e.get("layer", 99)) for p, e in entries.items()}
    forbidden_of = {p: set(e.get("forbidden", [])) for p, e in entries.items()}

    engine_head_re = re.compile(r"^(core|scene|servers|editor|platform|drivers|main|modules)/")
    include_re = re.compile(r'^\s*#\s*include\s+"([^"]+)"', re.M)

    def _own_entry(relpath: str) -> str | None:
        """文件属于哪个已登记目录：取最长的匹配前缀。"""
        for d in sub_dirs:
            if relpath.startswith(d + "/"):
                return d
        return None

    for fp in sorted(list(base.rglob("*.cpp")) + list(base.rglob("*.h"))):
        rf = rel(fp)
        own = _own_entry(rf)
        if own is None:
            continue
        own_sub = own[len(prefix) + 1 :].split("/")[0]
        own_layer = layer_of.get(own, 99)
        own_forbidden = forbidden_of.get(own, set())
        try:
            text = fp.read_text(encoding="utf-8", errors="replace")
        except OSError:
            continue
        for inc in include_re.findall(text):
            m = re.search(r"agenthost/([A-Za-z0-9_\-]+)/", inc)
            if not m:
                head = engine_head_re.match(inc)
                if head and head.group(1) in own_forbidden:
                    rep.error(
                        rf,
                        f'依赖了 forbidden 列表里的引擎头 {head.group(1)}/（规则 4）：#include "{inc}"',
                    )
                continue
            dep = m.group(1)
            if dep == own_sub or dep not in idx:
                continue
            dep_layer = layer_of.get(idx[dep], 99)
            if dep_layer > own_layer:
                rep.error(
                    rf,
                    f"依赖方向违规：layer {own_layer} 的 {own_sub} 依赖了 layer {dep_layer} 的 {dep}（规则 4）",
                )
            elif dep in own_forbidden:
                rep.error(rf, f"依赖了 forbidden 列表里的 {dep}（规则 4）")


def _check_error_code_literals(rep: Report) -> None:
    """错误码/方法名的字面量只允许出现在生成的代码里（规则 5）。

    两种豁免，都是为了不误报——一条检查如果经常报假警报，人就会开始无视它：

    1. **整文件豁免**（文件头 20 行内出现下列任一标记）：
       - `GENERATED BY tools/`：生成物。以前只按文件名后缀判断（`.gen.h`/`gen.rs`），
         结果 Rust 侧 `generated.rs` 被判为手写代码而误报；
       - `allow-error-literal`：这个文件是**校验协议**而不是**使用协议**的地方
         （典型是 protocol crate 的单元测试，它必须写出裸数值才能验证映射对不对）。
    2. **单行豁免**：行内出现 `allow-error-literal` 注释。
    """
    pat = re.compile(r"-(?:320[0-9]{2}|326[0-9]{2}|32700)")
    head_markers = ("GENERATED BY tools/", "allow-error-literal")
    line_marker = "allow-error-literal"
    roots = [ROOT / "engine", ROOT / "control-plane"]
    for root in roots:
        if not root.is_dir():
            continue
        for fp in sorted(list(root.rglob("*.cpp")) + list(root.rglob("*.h")) + list(root.rglob("*.rs"))):
            rf = rel(fp)
            if any(mk in rf for mk in GEN_DIR_MARKERS):
                continue
            try:
                text = fp.read_text(encoding="utf-8", errors="replace")
            except OSError:
                continue
            head = "\n".join(text.splitlines()[:20])
            if any(mk in head for mk in head_markers):
                continue
            for lineno, line in enumerate(text.splitlines(), 1):
                m = pat.search(line)
                if m is None:
                    continue
                if line_marker in line:
                    continue
                # 数值出现在行内注释之后，属于说明而不是代码
                if "//" in line[: m.start()]:
                    continue
                rep.warn(
                    rf,
                    f"第 {lineno} 行硬编码了错误码（规则 5：应从 specs/protocol.toml 生成）",
                )
                break


def report(rep: Report, args, n_dirs: int = 0, n_entries: int = 0) -> None:
    counts = rep.counts()
    n_err = counts.get("ERROR", 0)
    n_warn = counts.get("WARN", 0)
    failed = n_err > 0 or (args.strict and n_warn > 0)

    if args.quiet and not failed:
        return

    print(f"check-layout  {ROOT}")
    print(f"  layout       {LAYOUT.relative_to(ROOT)}  ({n_entries} 条登记)")
    print(f"  checked      {n_dirs} 个目录")
    print(f"  error {n_err}   warn {n_warn}")
    print()

    shown = 0
    for level in ("ERROR", "WARN"):
        group = [x for x in rep.items if x[0] == level]
        if not group:
            continue
        print(f"── {level} " + "─" * 60)
        for _, path, msg in group[: args.max_report]:
            print(f"  {path}\n      {msg}")
            shown += 1
        if len(group) > args.max_report:
            print(f"  … 还有 {len(group) - args.max_report} 条未显示（--max-report 提高上限）")
        print()

    if failed:
        print("FAIL  —  修完再提交（docs/10-directory-rules.md 是规则的人读版本）")
    else:
        print("PASS  —  目录规则、README 头部、依赖方向一致")


if __name__ == "__main__":
    sys.exit(main())