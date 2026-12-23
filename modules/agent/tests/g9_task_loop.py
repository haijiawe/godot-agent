#!/usr/bin/env python3
"""G9 acceptance: Tasks tab and argument-aware task step matching.

Copies the fixture, runs a headless editor with the G9 probe plugin, and checks
the probe's stdout. The probe drives the real dispatcher and Workbench controls;
no state is faked. Standard library only.
"""

from __future__ import annotations

import argparse
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g9-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")

REQUIRED = [
    "host_present",
    "tabs_present",
    "legacy_tabs_removed",
    "task_controls",
    "task_empty_status",
    "task_empty_hint",
    "task_plan_applied",
    "task_plan_state",
    "task_plan_steps",
    "task_plan_id",
    "task_ui_planning",
    "task_ui_title",
    "task_ui_match",
    "task_ui_acceptance",
    "read_b_ok",
    "match_s2_done",
    "match_s1_pending",
    "match_s3_pending",
    "match_executing",
    "match_args_digest",
    "task_ui_after_step",
    "read_a_ok",
    "match_s3_done",
    "match_s1_still_pending",
    "read_project_ok",
    "match_s1_done",
    "match_verifying",
    "match_acceptance_open",
    "match_result_digest",
    "task_ui_verifying",
    "task_ui_state_text",
    "task_plan2_applied",
    "read_unmatched_ok",
    "unmatched_p1_pending",
    "unmatched_p2_pending",
    "unmatched_state",
    "read_declared_ok",
    "declared_p2_done",
    "declared_p1_pending",
    "invalid_match_rejected",
    "invalid_match_code",
    "invalid_match_param",
    "invalid_match_no_replace",
]


def run(exe: Path, keep: bool, timeout: float) -> None:
    tmp = Path(tempfile.mkdtemp(prefix="g9-task-loop-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid"))
    log_path = tmp / "g9.log"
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
        if "G9_RESULT=PASS" not in output:
            raise RuntimeError(f"G9 probe did not pass\n{output[-8000:]}")
        if "G9_FAILURES=0" not in output:
            raise RuntimeError(f"G9 probe reported failures\n{output[-8000:]}")
        for name in REQUIRED:
            if f"G9_PASS={name}" not in output:
                raise RuntimeError(f"missing G9_PASS={name}\n{output[-8000:]}")
        print(f"G9_LOG={log_path}")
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
        print(f"G9_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    try:
        run(args.exe, args.keep, args.timeout)
    except Exception as exc:  # noqa: BLE001 - driver reports the failure
        print(f"G9_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    print("G9_RESULT=PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
