#!/usr/bin/env python3
"""G2 patch-boundary acceptance driver for the v2 agent workspace.

Runs a real (headless) Godot editor with the G2 probe plugin and checks
patch boundaries, workspace.search, and workspace.diagnostics.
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
FIXTURE = ROOT / "tests" / "fixtures" / "g2-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")

PASS_RE = re.compile(r"^G2_PASS=(.+)$")
FAIL_RE = re.compile(r"^G2_FAIL=(.+?)(?:\s+(\{.*\}))?$")
FAILURES_RE = re.compile(r"^G2_FAILURES=(\d+)$")
RESULT_RE = re.compile(r"^G2_RESULT=(PASS|FAIL)$")

REQUIRED_CHECKS = {
    "default_session_exists",
    "write_tier",
    "update_applies",
    "update_idempotent",
    "base_hash_mismatch_conflict",
    "base_hash_match_applies",
    "delete_applies",
    "delete_idempotent",
    "multi_conflict_atomic",
    "multi_applies",
    "create_existing_conflict",
    "rename_rejected",
    "batch_failure_atomic",
    "dry_create_no_backup",
    "w6_replace_failed",
    "w6_rolled_back",
    "search_visible",
    "search_text_finds",
    "search_case_insensitive",
    "search_case_sensitive",
    "search_context_lines",
    "search_include_filter",
    "search_exclude_filter",
    "search_regex",
    "search_symbol",
    "search_pagination",
    "search_invalid_regex",
    "search_catastrophic_rejected",
    "search_default_excludes",
    "diag_clean_zero",
    "diag_clean_no_reason",
    "diag_error_detected",
    "diag_error_location",
    "diag_warning_detected",
    "diag_missing_not_found",
    "diag_user_path_denied",
    "diag_traversal_denied",
    "diag_invalid_utf8",
    "diag_no_active_scene",
}


class CheckFailure(RuntimeError):
    pass


def require(condition: bool, message: str) -> None:
    if not condition:
        raise CheckFailure(message)


def copy_project() -> tuple[Path, Path]:
    tmp = Path(tempfile.mkdtemp(prefix="g2-smoke-"))
    project = tmp / "project"
    shutil.copytree(
        FIXTURE,
        project,
        ignore=shutil.ignore_patterns(".godot", "*.uid", "g2_dry.txt", "g2_bad?.txt"),
    )
    return tmp, project


def run_editor(exe: Path, project: Path, timeout: int) -> tuple[int, str]:
    cmd = [
        str(exe),
        "--headless",
        "--editor",
        "--path",
        str(project),
        "--agent-write",
        "--agent-g2-probe",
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
        print("\n".join(text.splitlines()[-50:]))
        print("  -------------------")
    return proc.returncode, text


def parse(text: str) -> tuple[list[str], list[str], int | None, str | None]:
    passed: list[str] = []
    failed: list[str] = []
    failures_count: int | None = None
    result: str | None = None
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
        match = RESULT_RE.match(line)
        if match:
            result = match.group(1)
    return passed, failed, failures_count, result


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
        passed, failed, failures_count, result = parse(text)
        print(f"  checks: {len(passed)} passed, {len(failed)} failed, declared_failures={failures_count}, result={result}")
        if failed:
            print("  failed: " + ", ".join(failed))
        require(code == 0, f"editor exited {code}")
        require(result == "PASS", f"probe result was {result!r}")
        require(failures_count == 0, f"probe reported {failures_count} failures")
        require(len(failed) == 0, "probe printed G2_FAIL lines")
        require(len(passed) >= 67, f"only {len(passed)} patch/search/diagnostics checks passed")
        missing = REQUIRED_CHECKS - set(passed)
        require(not missing, "required checks missing: " + ", ".join(sorted(missing)))
        print(f"G2 PASS: {len(passed)} checks")
        print(json.dumps({"checks": len(passed)}, ensure_ascii=False))
        return 0
    except CheckFailure as exc:
        print(f"\nG2 FAIL: {exc}", file=sys.stderr)
        return 1
    finally:
        if args.keep:
            print(f"kept: {project}")
        else:
            shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
