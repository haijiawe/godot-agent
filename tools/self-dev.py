#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""自开发循环的机械闸门与本地备份。

这不是"让 agent 自动改代码"的黑盒：代码仍由 agent（或人）在仓库里改。
这个脚本负责把"改完到底算不算完成"变成一条可重复的命令，并把提交前的
本地备份做成一个不会碰网络的 git bundle。

用法（从仓库根或任意目录都行）：

    python tools/self-dev.py check
    python tools/self-dev.py rust
    python tools/self-dev.py status
    python tools/self-dev.py bundle
    python tools/self-dev.py github                 # 只看远端，不推送
    python tools/self-dev.py github --push          # 显式推送当前分支

``check`` 跑的是不依赖真引擎的那一半：目录规则、两份生成物、Python 单测、
集成测试自检、Rust workspace 测试。真引擎回归仍然用 tests/integration/run_engine.py，
因为它需要本机 build 出来的 Godot 二进制，不能塞进这个脚本假装能跨机器跑。

环境变量：
    PYTHON  覆盖 Python 解释器（默认 sys.executable）
    CARGO   覆盖 cargo 可执行文件（默认 PATH 里的 cargo）
"""

import argparse
import os
import shutil
import subprocess
import sys
from datetime import datetime
from pathlib import Path

for _stream in (sys.stdout, sys.stderr):
    try:
        _stream.reconfigure(encoding="utf-8")
    except (AttributeError, OSError):
        pass

ROOT = Path(__file__).resolve().parents[1]
DIST = ROOT / "dist"


def _python() -> str:
    return os.environ.get("PYTHON") or sys.executable


def _cargo() -> str | None:
    return os.environ.get("CARGO") or shutil.which("cargo")


def _run(cmd: list[str], cwd: Path = ROOT, quiet: bool = False) -> int:
    printable = " ".join(str(x) for x in cmd)
    print(f"\n$ {printable}")
    try:
        proc = subprocess.run(
            [str(x) for x in cmd],
            cwd=str(cwd),
            text=True,
            encoding="utf-8",
            errors="replace",
            stdout=subprocess.PIPE if quiet else None,
            stderr=subprocess.STDOUT if quiet else None,
        )
    except FileNotFoundError as e:
        print(f"找不到可执行文件：{e.filename}")
        return 127
    if quiet and proc.stdout:
        print(proc.stdout.rstrip())
    return proc.returncode


def _step(name: str, cmd: list[str], cwd: Path = ROOT, quiet: bool = False) -> bool:
    print(f"\n=== {name} ===")
    code = _run(cmd, cwd=cwd, quiet=quiet)
    if code == 0:
        print(f"PASS  {name}")
        return True
    print(f"FAIL  {name}（退出码 {code}）")
    return False


def cmd_check(_args) -> int:
    py = _python()
    cargo = _cargo()
    results = []
    results.append(_step("目录规则", [py, "tools/check-layout.py"]))
    results.append(_step("协议生成物", [py, "tools/gen-protocol.py", "--check"]))
    results.append(_step("工具契约生成物", [py, "tools/gen-schema.py", "--check"]))
    results.append(_step("Python 单测", [py, "tests/unit/run.py"]))
    results.append(_step("集成测试自检", [py, "tests/integration/run_all.py", "--self-test-only"]))
    if cargo is None:
        print("\nFAIL  Rust：PATH 里找不到 cargo；用 CARGO 指定 cargo.exe 后重跑")
        results.append(False)
    else:
        results.append(_step("Rust workspace",
                             [cargo, "test", "--workspace", "--offline", "--quiet"],
                             cwd=ROOT / "control-plane", quiet=True))

    failed = [i for i, ok in enumerate(results) if not ok]
    print("\n" + "=" * 60)
    if failed:
        print(f"自开发检查：{len(results) - len(failed)}/{len(results)} 通过；失败 {len(failed)} 项")
        print("先修第一条失败；Rust 失败用 `python tools/self-dev.py rust` 看完整错误。")
        return 1
    print(f"自开发检查：{len(results)}/{len(results)} 全绿")
    print("真引擎回归仍需本机跑：python tests/integration/run_engine.py --tests p5")
    return 0


def cmd_rust(_args) -> int:
    cargo = _cargo()
    if cargo is None:
        print("PATH 里找不到 cargo；用 CARGO 指定 cargo.exe 后重跑")
        return 127
    code = _run([cargo, "test", "--workspace", "--offline"], cwd=ROOT / "control-plane")
    if code == 0:
        print("\nRust workspace 全绿。")
        return 0
    print("\nRust 失败。下一步：")
    print("  1. 读上面第一条 `panicked at` 的 file:line；")
    print("  2. 如果是断言失败，先确认失败的是契约（specs）还是实现；")
    print("  3. 改完重跑 `python tools/self-dev.py rust`，别只看单条测试。")
    return code


def _git(*args: str) -> subprocess.CompletedProcess:
    return subprocess.run(
        ["git", *args], cwd=str(ROOT), text=True, encoding="utf-8",
        errors="replace", stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
    )


def cmd_status(_args) -> int:
    print(f"仓库：{ROOT}")
    for label, args in (
        ("HEAD", ("log", "-1", "--oneline")),
        ("分支", ("rev-parse", "--abbrev-ref", "HEAD")),
        ("工作树", ("status", "--short")),
        ("远端", ("remote", "-v")),
    ):
        out = _git(*args).stdout.strip()
        print(f"{label}：{out or '（空）'}")
    return 0


def cmd_bundle(_args) -> int:
    DIST.mkdir(parents=True, exist_ok=True)
    stamp = datetime.now().strftime("%Y%m%d-%H%M%S")
    path = DIST / f"backup-{stamp}.bundle"
    dirty = _git("status", "--porcelain").stdout.strip()
    if dirty:
        print("警告：工作树有未提交改动；bundle 只包含已提交的 HEAD，不包含这些改动。")
    code = _run(["git", "bundle", "create", str(path), "--all"])
    if code != 0:
        print("bundle 失败；先确认这是一个 git 仓库且 HEAD 有提交。")
        return code
    size = path.stat().st_size
    print(f"\n本地备份：{path}（{size} 字节）")
    print("这是离线备份，不需要网络；要推到 GitHub 用 `python tools/self-dev.py github --push`。")
    return 0


def cmd_github(args) -> int:
    remote = _git("remote", "-v").stdout.strip()
    print(f"当前远端：\n{remote or '（空）'}")
    if not remote:
        print("\n还没有配置 GitHub 远端。先在 GitHub 建空仓库，然后：")
        print("  git remote add origin https://github.com/<你>/<仓库>.git")
        print("  git push -u origin main")
        print("凭据由 git credential / SSH key 管理，本脚本不读取、不保存 token。")
        return 2
    if not args.push:
        print("\n只检查，没有推送。确认后加 --push 才会执行 `git push -u origin HEAD`。")
        return 0
    branch = _git("rev-parse", "--abbrev-ref", "HEAD").stdout.strip()
    if branch in ("", "HEAD"):
        print("当前是 detached HEAD；先切到 main 再推送。")
        return 2
    dirty = _git("status", "--porcelain").stdout.strip()
    if dirty:
        print("警告：工作树有未提交改动；--push 只推已提交的 HEAD。")
    return _run(["git", "push", "-u", "origin", "HEAD"])


def main() -> int:
    ap = argparse.ArgumentParser(description="Godot agent 自开发检查与本地备份")
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("check", help="跑不依赖真引擎的全部机械检查").set_defaults(fn=cmd_check)
    sub.add_parser("rust", help="只跑控制面 Rust workspace 测试").set_defaults(fn=cmd_rust)
    sub.add_parser("status", help="看 HEAD / 分支 / 工作树 / 远端").set_defaults(fn=cmd_status)
    sub.add_parser("bundle", help="生成 dist/backup-*.bundle 离线备份").set_defaults(fn=cmd_bundle)
    p_gh = sub.add_parser("github", help="检查 GitHub 远端；--push 才推送")
    p_gh.add_argument("--push", action="store_true", help="显式推送当前分支到 origin")
    p_gh.set_defaults(fn=cmd_github)
    args = ap.parse_args()
    return int(args.fn(args))


if __name__ == "__main__":
    raise SystemExit(main())
