#!/usr/bin/env python3
"""Repository checks that do not need a Godot binary.

Runs the tool-contract drift gate and byte-compiles every Python entry point.
The real-engine suites (tests/g1_smoke.py, tests/g2_smoke.py, tests/g0_smoke.py)
are separate because they need bin/godot.windows.editor.x86_64.console.exe.
"""

from __future__ import annotations

import py_compile
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def main() -> int:
    print("[1/2] tool contracts")
    result = subprocess.run(
        [sys.executable, str(ROOT / "tools" / "gen-tool-specs.py"), "--check"],
        cwd=ROOT,
    )
    if result.returncode != 0:
        return result.returncode

    print("[2/2] python syntax")
    files = sorted((ROOT / "tools").glob("*.py")) + sorted((ROOT / "tests").glob("*.py"))
    for path in files:
        try:
            py_compile.compile(str(path), doraise=True)
        except py_compile.PyCompileError as exc:
            print(f"python syntax: FAIL {path.relative_to(ROOT)}: {exc}", file=sys.stderr)
            return 1
    print(f"python syntax: OK ({len(files)} files)")
    print("checks: OK")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
