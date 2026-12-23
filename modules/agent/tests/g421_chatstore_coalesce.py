#!/usr/bin/env python3
"""G421 — ChatStore coalescing (E1).

The store rewrites the whole project chat database through a temp file and a
backup rename on every save. Before E1 one turn appended eight messages, and
each append rewrote the full database, so a 500-message conversation could be
written dozens of times per turn. `save()` now only marks the store dirty and
writes at most once per 250 ms window; `tick()` performs the deferred write.

The fixture plugin builds one 500-message chat (~200 KB of compact JSON), calls
`chat_store_messages` fifty times in a tight loop and reads the process-wide
write counters:
  * total full-store writes must be <= 3 (was 50);
  * bytes written must be <= 1/5 of the naive 50 x payload volume;
  * the final burst content is on disk as compact JSON;
  * the `.bak` left behind is itself valid JSON.

Usage:
  python tests/g421_chatstore_coalesce.py
"""

from __future__ import annotations

import argparse
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g421-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")


def _run(exe: Path, timeout: float, keep: bool) -> int:
    tmp = Path(tempfile.mkdtemp(prefix="g421-coalesce-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid"))
    log_path = tmp / "g421.log"
    try:
        completed = subprocess.run(
            [
                str(exe),
                "--editor",
                "--headless",
                "--path",
                str(project),
                "--agent-allow-danger",
            ],
            cwd=project,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout,
        )
        output = (completed.stdout or "") + "\n" + (completed.stderr or "")
        log_path.write_text(output, encoding="utf-8")
        if "G421_RESULT=PASS" not in output:
            raise RuntimeError(f"probe did not pass\n{output[-4000:]}")
        if "G421_FAILURES=0" not in output:
            raise RuntimeError(f"probe reported failures\n{output[-4000:]}")
        for line in output.splitlines():
            if line.startswith("G421_"):
                print(line, flush=True)
        return 0
    finally:
        if keep:
            print(f"G421_KEEP={tmp}")
        else:
            shutil.rmtree(tmp, ignore_errors=True)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=180.0)
    args = parser.parse_args()
    try:
        return _run(args.exe, args.timeout, args.keep)
    except Exception as exc:  # noqa: BLE001
        print(f"G421_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
