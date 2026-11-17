#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""提交前机械检查：把"必须绿"的几项串成一条命令。

    python tools/pre-commit.py            # 逐项跑，任何一项 FAIL 就以 1 退出
    python tools/pre-commit.py --quiet    # 只打印失败项
    python tools/pre-commit.py --skip-rust

为什么需要这个脚本
------------------
仓库里有几项检查一红就说明有东西漂了，但它们分散在几条命令里：
生成物是否最新（gen-protocol / gen-schema）、目录规则是否守住（check-layout）、
所有 Python 是否还能编译、仓库里有没有混进不该进的东西。人记不住，
于是常常漏跑一条，而漏跑的那条恰好就是会发现问题的那个。

它做什么、不做什么
------------------
只跑**不需要引擎**的检查：不构建、不起 Godot、不跑集成测试。那些要么几十秒
要么几分钟，不适合放在每次提交的路径上（它们在 CI 与
`tests/integration/run_engine.py` 里）。这里的目标是"几秒内给出可信结论"。

安装成 git hook
---------------
本脚本不改 `.git/hooks`（那是本地状态、不进版本库，改了别人也拿不到）。想让它
每次提交自动跑，往 `.git/hooks/pre-commit` 放两行：

    #!/bin/sh
    exec python tools/pre-commit.py

（Linux/macOS 上别忘了 `chmod +x`。）确实有急事要跳过：

    git commit --no-verify
"""

from __future__ import annotations

import argparse
import fnmatch
import py_compile
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
TOOLS = REPO / "tools"
CONTROL_PLANE = REPO / "control-plane"

# 遍历时跳过的目录：第三方、构建产物、缓存。它们不属于"我们写的代码"。
SKIP_PARTS = {"target", ".godot", "__pycache__", ".work", "dist", ".git", "node_modules", "bin", "obj"}

# 与 specs/layout.toml 的 forbidden_file_patterns 保持一致。
# 刻意不在这里"只写一半"：检查器与规则表不一致时，人会开始不信任检查器。
FORBIDDEN_FILE_PATTERNS = [
    "*.log",
    "*_old.*",
    "*_backup.*",
    "*_bak.*",
    "*.bak",
    "*.orig",
    "*.rej",
    "*~",
    "tmp_*",
    "temp_*",
    "untitled*",
]


def _walk_py() -> list[Path]:
    out: list[Path] = []
    for p in REPO.rglob("*.py"):
        if any(part in SKIP_PARTS for part in p.parts):
            continue
        out.append(p)
    return sorted(out)


def check_python_syntax() -> tuple[bool, str]:
    """所有 Python 文件都能编译。比 flake8 轻，但能把"语法坏了"挡在提交前。"""
    bad: list[str] = []
    for p in _walk_py():
        try:
            # doraise：语法错误直接抛，不要静默写 .pyc。
            # cfile=None：**不要**落 .pyc —— 提交前检查不该往工作树里塞缓存文件。
            py_compile.compile(str(p), doraise=True, cfile=None, optimize=-1)
        except py_compile.PyCompileError as exc:
            bad.append(f"{p.relative_to(REPO)}: {exc.msg}")
    if bad:
        return False, "\n".join(bad)
    return True, f"编译通过 {len(_walk_py())} 个文件"


def check_forbidden_files() -> tuple[bool, str]:
    """仓库里不许出现日志、备份、编辑器残渣。"""
    hit: list[str] = []
    for p in REPO.rglob("*"):
        if not p.is_file():
            continue
        if any(part in SKIP_PARTS for part in p.parts):
            continue
        low = p.name.lower()
        if any(fnmatch.fnmatch(low, pat.lower()) for pat in FORBIDDEN_FILE_PATTERNS):
            hit.append(str(p.relative_to(REPO)))
    if hit:
        return False, "\n".join(hit)
    return True, "没有禁用文件"


def _run(cmd: list[str], cwd: Path) -> tuple[bool, str]:
    result = subprocess.run(
        cmd, cwd=str(cwd), capture_output=True, text=True, encoding="utf-8", errors="replace"
    )
    body = ((result.stdout or "") + "\n" + (result.stderr or "")).strip()
    return result.returncode == 0, body


def run_check_layout() -> tuple[bool, str]:
    return _run([sys.executable, str(TOOLS / "check-layout.py"), "--quiet"], REPO)


def run_gen_protocol() -> tuple[bool, str]:
    return _run([sys.executable, str(TOOLS / "gen-protocol.py"), "--check"], REPO)


def run_gen_schema() -> tuple[bool, str]:
    return _run([sys.executable, str(TOOLS / "gen-schema.py"), "--check"], REPO)


def run_cargo_test() -> tuple[bool, str]:
    return _run(["cargo", "test", "--workspace", "--offline", "--quiet"], CONTROL_PLANE)


# (显示名, 函数, 失败时给用户看的下一步)
# 顺序刻意从"最快"到"最慢"：前面的红了几秒内就知道，不用等后面的。
CHECKS = [
    (
        "目录规则",
        run_check_layout,
        "按报告里的路径改；purpose/头部块与 specs/layout.toml 不一致时，以 layout.toml 为准同步 README",
    ),
    (
        "协议生成物",
        run_gen_protocol,
        "跑 python tools/gen-protocol.py，把生成物一起提交",
    ),
    (
        "工具契约生成物",
        run_gen_schema,
        "跑 python tools/gen-schema.py，把生成物一起提交",
    ),
    (
        "Python 语法",
        check_python_syntax,
        "按报出的文件与信息修语法错误（py_compile 的信息足够定位）",
    ),
    (
        "禁用文件",
        check_forbidden_files,
        "删掉它们（构建日志写 %TEMP%，备份交给 git）",
    ),
    (
        "Rust 测试",
        run_cargo_test,
        "cd control-plane 再跑一次去掉 --offline，看是不是缺依赖",
    ),
]


def main() -> int:
    ap = argparse.ArgumentParser(description="提交前的机械检查（不需要引擎）")
    ap.add_argument("--quiet", action="store_true", help="只在失败时输出")
    ap.add_argument("--skip-rust", action="store_true", help="跳过 cargo test（它最慢）")
    args = ap.parse_args()

    failures: list[str] = []
    for name, fn, next_step in CHECKS:
        if args.skip_rust and name == "Rust 测试":
            if not args.quiet:
                print(f"[SKIP] {name}")
            continue

        if not args.quiet:
            print(f"[..]   {name}", end="", flush=True)
        ok, detail = fn()

        if not args.quiet:
            print("\r" + ("[OK]   " if ok else "[FAIL] ") + name)
        elif not ok:
            print(f"[FAIL] {name}")

        if not ok:
            failures.append(name)
            for line in detail.splitlines():
                print("       " + line)
            print(f"       → 下一步：{next_step}")

    print()
    if failures:
        print(f"结论：FAIL（{len(failures)} 项）— {'、'.join(failures)}")
        return 1
    print("结论：PASS（全部通过）")
    return 0


if __name__ == "__main__":
    sys.exit(main())
