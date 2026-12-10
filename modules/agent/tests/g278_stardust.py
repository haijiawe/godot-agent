#!/usr/bin/env python3
"""G278 — run the Chinese stardust showcase through the real editor probe.

The fixture's editor plugin calls `playtest.run` on the real game process,
checks the Chinese HUD / five coin collections / win state and writes three
screenshots. This driver only launches the editor and asserts the probe result;
it does not inspect the game's console output as an acceptance signal.
"""

from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g278-stardust-collector"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.exe")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true", help="keep the temp project")
    parser.add_argument("--timeout", type=float, default=120.0)
    args = parser.parse_args()

    if not args.exe.exists():
        print(f"G278_ERROR=editor not found: {args.exe}", file=sys.stderr)
        return 2
    if not FIXTURE.exists():
        print(f"G278_ERROR=fixture not found: {FIXTURE}", file=sys.stderr)
        return 2

    temp_root = Path(tempfile.mkdtemp(prefix="g278-stardust-"))
    project = temp_root / "project"
    shutil.copytree(
        FIXTURE,
        project,
        ignore=shutil.ignore_patterns(".godot", "*.log"),
    )
    cmd = [
        str(args.exe),
        "--editor",
        "--path",
        str(project),
        "--agent-allow-danger",
    ]
    print("G278_CMD=", " ".join(cmd), flush=True)
    child_env = os.environ.copy()
    child_env["G278_PROBE"] = "1"
    proc = subprocess.Popen(
        cmd,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        encoding="utf-8",
        errors="replace",
        env=child_env,
    )
    try:
        output, _ = proc.communicate(timeout=args.timeout)
    except subprocess.TimeoutExpired:
        proc.kill()
        output, _ = proc.communicate()
        print(output[-4000:], file=sys.stderr)
        print("G278_RESULT=FAIL timeout", file=sys.stderr)
        return 2

    tail = "\n".join(output.splitlines()[-60:])
    print(tail)
    passed = (
        "G278_RESULT=PASS" in output
        and "G278_CHECKS=12" in output
        and "G278_CHECK=one_hud PASS" in output
        and "G278_CHECK=win_hud PASS" in output
        and "G278_CHECK=won PASS" in output
    )
    print("G278_DRIVER=", "PASS" if passed and proc.returncode == 0 else "FAIL")
    if args.keep:
        print("G278_PROJECT=", project)
    else:
        shutil.rmtree(temp_root, ignore_errors=True)
    return 0 if passed and proc.returncode == 0 else 2


if __name__ == "__main__":
    raise SystemExit(main())
