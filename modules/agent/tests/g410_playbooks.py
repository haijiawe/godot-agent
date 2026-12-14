#!/usr/bin/env python3
"""G410 playbook acceptance driver.

Copies the fixture (eight compiled playbooks plus seven project files: two that
participate in the index and five that must be refused or flagged) and runs a
headless editor probe against it.

What it proves is narrow on purpose: the shipped set reaches the model from the
binary, a project file replaces a builtin body instead of stacking on it, four
kinds of broken file are refused with a message naming the file, and
`playbook.check` catches a tool name that the build does not register while only
warning about a role name the active preset does not define.
"""

from __future__ import annotations

import argparse
import shutil
import subprocess
import tempfile
from pathlib import Path

FIXTURE = Path(__file__).resolve().parent / "fixtures" / "g410-playbooks"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")


def _run(exe: Path, project: Path, log_path: Path, timeout: float) -> str:
    cmd = [
        str(exe),
        "--editor",
        "--headless",
        "--path",
        str(project),
        "--agent-full",
    ]
    with log_path.open("w", encoding="utf-8", errors="replace") as log_file:
        try:
            completed = subprocess.run(
                cmd, cwd=project, stdout=log_file, stderr=subprocess.STDOUT, timeout=timeout
            )
        except subprocess.TimeoutExpired as exc:
            partial = log_path.read_text(encoding="utf-8", errors="replace")
            raise RuntimeError(f"probe timed out after {timeout:.0f}s\n{partial[-20000:]}") from exc
    output = log_path.read_text(encoding="utf-8", errors="replace")
    if completed.returncode != 0:
        raise RuntimeError(f"probe exited {completed.returncode}\n{output[-20000:]}")
    if "G410_RESULT=PASS" not in output or "G410_FAILURES=0" not in output:
        raise RuntimeError(f"probe did not pass\n{output[-20000:]}")
    # The startup scan prints its own line; asserting it here proves the index is
    # built during host init, before the first model request.
    marker = [line for line in output.splitlines() if line.startswith("AGENT_PLAYBOOKS_LOADED")]
    if not marker:
        raise RuntimeError(f"host never printed AGENT_PLAYBOOKS_LOADED\n{output[-8000:]}")
    loaded = marker[0]
    count = int(loaded.split("playbooks=")[1].split()[0])
    problems = int(loaded.split("problems=")[1].split()[0])
    if count < 8:
        raise RuntimeError(f"startup scan found {count} playbooks, expected at least 8 builtin")
    if problems != 3:
        raise RuntimeError(f"startup scan reported {problems} problems, expected the 3 broken fixtures")
    # The index folded into `playbook.load`'s description is how the model learns
    # the procedures exist without spending a call on list.
    lengths = [line for line in output.splitlines() if line.startswith("AGENT_PLAYBOOK_INDEX_LEN=")]
    if not lengths:
        raise RuntimeError(f"host never printed AGENT_PLAYBOOK_INDEX_LEN\n{output[-8000:]}")
    index_len = int(lengths[-1].split("=")[1])
    if index_len < 200:
        raise RuntimeError(f"playbook.load description is only {index_len} chars; the index did not land")
    return output


def run(exe: Path, keep: bool, timeout: float) -> int:
    tmp = Path(tempfile.mkdtemp(prefix="g410-playbooks-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid", "*.import"))
    try:
        output = _run(exe, project, tmp / "g410.log", timeout)
        print(f"G410_CHECKS={output.count('G410_PASS=')}")
        print(f"G410_LOG={tmp / 'g410.log'}")
        if keep:
            print(f"G410_PROJECT={project}")
        else:
            shutil.rmtree(tmp, ignore_errors=True)
    except Exception:
        print(f"G410_TMP={tmp}")
        raise
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="G410 playbook probe")
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=300.0)
    args = parser.parse_args()
    return run(args.exe, args.keep, args.timeout)


if __name__ == "__main__":
    raise SystemExit(main())