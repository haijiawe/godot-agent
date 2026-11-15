"""run_all.py — 端到端测试总入口（tests/README.md 里承诺的那条命令）。

顺序刻意是"先便宜的、后贵的"：
  1. 客户端自测（不需要引擎，秒级）—— 它失败就没必要起引擎了。
  2. 真引擎 M1（需要引擎二进制；run_engine.py 会先清残留进程、查端口、查文件锁）。

注意：**构建期间不要跑第 2 步**。引擎进程活着会锁住 bin\\*.exe，scons 链接会
`拒绝访问`，并被 SCons 掩盖成 AttributeError。构建前先跑：
    python run_engine.py --cleanup

用法：
    python run_all.py                 # 能跑就全跑，缺引擎则只跑能跑的
    python run_all.py --strict        # 任何一步没跑成都算失败（CI / 交付前用）
    python run_all.py --self-test-only
"""

from __future__ import annotations

import argparse
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent


def run_step(title: str, cmd: list[str]) -> int:
    print("=" * 70)
    print(f"### {title}")
    print("=" * 70)
    rc = subprocess.call(cmd)
    print(f"--- {title} 退出码 {rc} ---\n")
    return rc


def main() -> int:
    p = argparse.ArgumentParser(description="端到端测试总入口")
    p.add_argument("--strict", action="store_true", help="任何一步没通过都算失败")
    p.add_argument("--self-test-only", action="store_true", help="只跑不需要引擎的客户端自测")
    p.add_argument("--exe", help="传给 run_engine.py 的引擎路径")
    p.add_argument("--port", type=int, default=4141)
    args = p.parse_args()

    results: list[tuple[str, int | None]] = []

    rc = run_step("客户端自测（不需要引擎）", [sys.executable, str(HERE / "test_m1.py"), "--self-test"])
    results.append(("client self-test", rc))
    if rc != 0:
        print("客户端自测就失败了，后面的引擎测试没有意义。")
        return 1

    if args.self_test_only:
        return 0

    engine_cmd = [sys.executable, str(HERE / "run_engine.py"), "--port", str(args.port)]
    if args.exe:
        engine_cmd += ["--exe", args.exe]
    rc = run_step("真引擎 M1（握手 + tools.list + scene.tree.get）", engine_cmd)
    results.append(("engine M1", rc))

    print("=" * 70)
    print("### 汇总")
    print("=" * 70)
    failed = 0
    for name, code in results:
        mark = "PASS" if code == 0 else f"FAIL(exit {code})"
        if code != 0:
            failed += 1
        print(f"  {name:24s} {mark}")

    if failed == 0:
        print("\n全绿。")
        return 0

    if args.strict:
        print(f"\n{len(results)} 步里有 {failed} 步失败（--strict）。")
        return 1

    print(f"\n{len(results)} 步里有 {failed} 步失败。")
    print("提示：引擎侧尚未实现 io/dispatch 时，「engine M1」必然失败；")
    print("      此时只要「client self-test」是 PASS，就说明测试设施本身是对的。")
    return 1


if __name__ == "__main__":
    sys.exit(main())