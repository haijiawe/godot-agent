#!/usr/bin/env python3
"""G1 acceptance driver for the v2 agent kernel.

Runs a real (headless) Godot editor with the G1 probe plugin and checks the
session, capability, confirmation, cancellation, timeout and audit contracts.
Standard library only.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g1-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")

PASS_RE = re.compile(r"^G1_PASS=(.+)$")
FAIL_RE = re.compile(r"^G1_FAIL=(.+?)(?:\s+(\{.*\}))?$")
FAILURES_RE = re.compile(r"^G1_FAILURES=(\d+)(?:\s+(.*))?$")
PID_RE = re.compile(r"^G1_RUN_PID=(\d+)$")

REQUIRED_CHECKS = {
    "default_session_exists",
    "headless_session_mode",
    "read_only_tool_count",
    "write_tool_count",
    "danger_tool_count",
    "read_only_hides_patch",
    "write_hides_runtime",
    "read_only_patch_not_visible",
    "requires_git_hidden_in_write",
    "requires_git_call_ok",
    "reentrant_write_busy",
    "write_lock_released",
    "confirmation_required_without_token",
    "confirmation_token_issued",
    "confirmation_args_mismatch",
    "confirmation_applies",
    "token_single_use",
    "token_bound_to_session",
    "unknown_arg_invalid_params",
    "bad_type_invalid_params",
    "soft_timeout_code",
    "soft_timeout_keeps_result",
    "audit_found",
    "audit_fields",
    "cancelled_call_code",
    "runtime_ready_before_cancel",
    "runtime_stopped_by_session_cancel",
}


class CheckFailure(RuntimeError):
    pass


def require(condition: bool, message: str) -> None:
    if not condition:
        raise CheckFailure(message)


def copy_project() -> tuple[Path, Path]:
    tmp = Path(tempfile.mkdtemp(prefix="g1-smoke-"))
    project = tmp / "project"
    shutil.copytree(
        FIXTURE,
        project,
        ignore=shutil.ignore_patterns(
            ".godot",
            "g1_target.txt",
            "g1_bind.txt",
            "g1_big.txt",
            "game.gd.uid",
        ),
    )
    return tmp, project


def pid_alive(pid: int) -> bool:
    if pid <= 0:
        return False
    try:
        out = subprocess.run(
            ["tasklist", "/FI", f"PID eq {pid}", "/NH"],
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=10,
        ).stdout
    except Exception:
        return False
    return str(pid) in out


def run_editor(exe: Path, project: Path, timeout: int) -> tuple[int, str]:
    cmd = [
        str(exe),
        "--headless",
        "--editor",
        "--path",
        str(project),
        "--agent-allow-danger",
        "--agent-contract-probe",
    ]
    started = time.monotonic()
    try:
        proc = subprocess.run(
            cmd,
            cwd=str(project),
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout,
        )
    except subprocess.TimeoutExpired as exc:
        raise CheckFailure(f"editor timed out after {timeout}s") from exc
    text = (proc.stdout or "") + "\n" + (proc.stderr or "")
    print(f"  editor exit={proc.returncode} elapsed={time.monotonic() - started:.1f}s")
    if proc.returncode != 0:
        print("  --- editor tail ---")
        print("\n".join(text.splitlines()[-40:]))
        print("  -------------------")
    return proc.returncode, text


def parse(text: str) -> tuple[list[str], list[str], int | None, list[int]]:
    passed: list[str] = []
    failed: list[str] = []
    failures_count: int | None = None
    pids: list[int] = []
    for raw in text.splitlines():
        line = raw.strip()
        match = PASS_RE.match(line)
        if match:
            passed.append(match.group(1).strip())
            continue
        match = FAIL_RE.match(line)
        if match:
            failed.append(match.group(1).strip())
            continue
        match = FAILURES_RE.match(line)
        if match:
            failures_count = int(match.group(1))
            continue
        match = PID_RE.match(line)
        if match:
            pids.append(int(match.group(1)))
    return passed, failed, failures_count, pids


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", default=os.environ.get("GODOT_EXE", str(DEFAULT_EXE)))
    parser.add_argument("--timeout", type=int, default=180)
    parser.add_argument("--keep", action="store_true", help="keep the temporary project for inspection")
    parser.add_argument("--log", default="", help="write the full editor output to this file")
    args = parser.parse_args()

    exe = Path(args.exe)
    if not exe.is_file():
        print(f"ERROR: engine binary not found: {exe}", file=sys.stderr)
        return 2

    print(f"engine: {exe}")
    tmp, project = copy_project()
    try:
        code, text = run_editor(exe, project, args.timeout)
        if args.log:
            Path(args.log).write_text(text, encoding="utf-8", errors="replace")
        passed, failed, failures_count, pids = parse(text)
        print(f"  checks: {len(passed)} passed, {len(failed)} failed, declared_failures={failures_count}")
        if failed:
            print("  failed: " + ", ".join(failed))
        require(code == 0, f"editor exited {code}")
        require(failures_count is not None, "G1_FAILURES marker missing")
        require(failures_count == 0, f"probe reported {failures_count} failures")
        require(len(failed) == 0, "probe printed G1_FAIL lines")
        require(len(passed) >= 70, f"only {len(passed)} contract checks passed")
        missing = REQUIRED_CHECKS - set(passed)
        require(not missing, "required checks missing: " + ", ".join(sorted(missing)))
        for pid in pids:
            require(not pid_alive(pid), f"runtime child pid {pid} survived editor exit")
        print(f"G1 PASS: {len(passed)} checks, no surviving runtime child")
        print(json.dumps({"checks": len(passed), "runtime_pids": pids}, ensure_ascii=False))
        return 0
    except CheckFailure as exc:
        print(f"\nG1 FAIL: {exc}", file=sys.stderr)
        return 1
    finally:
        if args.keep:
            print(f"kept: {project}")
        else:
            shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
