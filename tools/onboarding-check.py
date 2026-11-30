"""onboarding-check.py — 按 README 从零跑一遍 demo-project 的三条新手任务。

这个文件刻意只是薄包装：起引擎/收尸/找 exe 的逻辑在
`tests/integration/run_engine.py`，断言在
`tests/integration/test_onboarding.py`。不在这里复制第二份，否则两边迟早分叉。

用法：
    python tools/onboarding-check.py
    python tools/onboarding-check.py --exe <console.exe> --port 4341
    python tools/onboarding-check.py --keep-log

退出码：0 全过 / 1 有断言失败 / 2 环境没准备好（引擎找不到/端口占用）。
"""

from __future__ import annotations

import argparse
import subprocess
import sys
import time
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent

for _stream in (sys.stdout, sys.stderr):
    try:
        _stream.reconfigure(encoding="utf-8")
    except (AttributeError, OSError):
        pass


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description="demo-project 上手流程检查")
    ap.add_argument("--exe", default=None, help="引擎可执行文件（默认 GODOT_EXE/GODOT_CONSOLE_EXE）")
    ap.add_argument("--port", type=int, default=4341)
    ap.add_argument("--keep-log", action="store_true", help="保留引擎完整日志并打印路径")
    ap.add_argument("--quiet", action="store_true", help="把子进程输出收进管道，只回显尾部")
    args = ap.parse_args(argv)

    cmd = [
        sys.executable,
        str(REPO / "tests" / "integration" / "run_engine.py"),
        "--tests", "onboarding",
        "--project", str(REPO / "examples" / "demo-project"),
        "--port", str(args.port),
    ]
    if args.exe:
        cmd += ["--exe", args.exe]
    if args.keep_log:
        cmd.append("--keep-log")

    print("onboarding-check：按 examples/demo-project/README 回放三条任务")
    print("  " + " ".join(f'"{c}"' if " " in c else c for c in cmd))
    t0 = time.monotonic()
    if args.quiet:
        done = subprocess.run(cmd, capture_output=True, text=True,
                              encoding="utf-8", errors="replace")
        out = (done.stdout or "") + (done.stderr or "")
        tail = "\n".join(out.splitlines()[-40:])
        print(tail)
        rc = done.returncode
    else:
        rc = subprocess.call(cmd)
    print(f"\nonboarding-check：{'PASS' if rc == 0 else 'FAIL'}，耗时 {time.monotonic() - t0:.1f}s")
    return rc


if __name__ == "__main__":
    raise SystemExit(main())
