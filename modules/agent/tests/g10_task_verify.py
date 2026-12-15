#!/usr/bin/env python3
"""G10 acceptance: evidence-backed task verification and the done transition.

Copies the fixture, runs a headless editor with the G10 probe plugin, and checks
the probe's stdout. The probe drives the real dispatcher and Workbench controls;
no task state is faked. Standard library only.
"""

from __future__ import annotations

import argparse
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g10-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")

REQUIRED = [
    "host_present",
    "tabs_present",
    "task_controls",
    "plan_applied",
    "plan_id",
    "plan_state",
    "plan_acceptance_count",
    "plan_acceptance_open",
    "early_rejected",
    "early_code",
    "early_no_mutation",
    "read_ok",
    "read_verifying",
    "read_acceptance_open",
    "read_call_id",
    "ui_verifying",
    "missing_results_code",
    "empty_results_code",
    "bad_index_code",
    "bad_index_param",
    "no_evidence_code",
    "fake_evidence_code",
    "duplicate_index_code",
    "errors_no_mutation",
    "dry_run_applied_false",
    "dry_run_would_state",
    "dry_run_passed_count",
    "dry_run_no_mutation",
    "first_applied",
    "first_state",
    "first_count",
    "first_item_passed",
    "first_evidence_call",
    "first_verified_at",
    "ui_first",
    "second_applied",
    "second_done",
    "second_count",
    "second_status",
    "ui_done",
    "ui_log",
    "done_rejected",
    "failed_plan_ok",
    "failed_read_ok",
    "failed_call_id",
    "failed_acceptance_open",
    "failed_acceptance_count",
    "failed_then_pass_done",
    "bare_plan_ok",
    "bare_read_ok",
    "bare_verifying",
    "bare_done",
]


def run(exe: Path, keep: bool, timeout: float) -> None:
    tmp = Path(tempfile.mkdtemp(prefix="g10-task-verify-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid"))
    log_path = tmp / "g10.log"
    try:
        completed = subprocess.run(
            [
                str(exe),
                "--editor",
                "--headless",
                "--path",
                str(project),
                "--agent-allow-danger",
                "--language",
                "en",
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
        if completed.returncode != 0:
            raise RuntimeError(f"editor exited {completed.returncode}\n{output[-6000:]}")
        if "G10_RESULT=PASS" not in output:
            raise RuntimeError(f"G10 probe did not pass\n{output[-8000:]}")
        if "G10_FAILURES=0" not in output:
            raise RuntimeError(f"G10 probe reported failures\n{output[-8000:]}")
        for name in REQUIRED:
            if f"G10_PASS={name}" not in output:
                raise RuntimeError(f"missing G10_PASS={name}\n{output[-8000:]}")
        print(f"G10_LOG={log_path}")
    finally:
        if not keep:
            shutil.rmtree(tmp, ignore_errors=True)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=180.0)
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G10_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    try:
        run(args.exe, args.keep, args.timeout)
    except Exception as exc:  # noqa: BLE001 - driver reports the failure
        print(f"G10_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    print("G10_RESULT=PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
