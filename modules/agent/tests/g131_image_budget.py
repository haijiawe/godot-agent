#!/usr/bin/env python3
"""G131 acceptance: Workbench exposes the per-step image budget.

The probe configures a dummy endpoint, opens the settings dialog, changes
`LLMMaxImages` through 2 -> 0 -> 4, saves each time, and checks the live
`llm_describe().max_images_per_step`, the EditorSettings value, and the
reopened control.
"""

from __future__ import annotations

import argparse
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import g126_plan_repair as base

MARKERS = (
    "mode",
    "endpoint",
    "configured",
    "initial_budget",
    "initial_turn_budget",
    "settings_controls",
    "images_control",
    "images_initial",
    "turn_images_control",
    "turn_images_initial",
    "turn_images_saved",
    "turn_images_persisted",
    "turn_images_reopened",
    "fallback_control",
    "fallback_initial",
    "fallback_saved",
    "fallback_persisted",
    "fallback_reopened",
    "rate_control",
    "rate_initial",
    "rate_saved",
    "rate_persisted",
    "rate_reopened",
    "session_budget_control",
    "session_budget_initial",
    "session_budget_saved",
    "session_budget_persisted",
    "session_budget_reopened",
    "saved_2",
    "persisted_2",
    "reopened_2",
    "saved_0",
    "persisted_0",
    "reopened_0",
    "saved_4",
    "persisted_4",
    "reopened_4",
)


def _run(exe: Path, timeout: float, keep: bool) -> None:
    tmp = Path(tempfile.mkdtemp(prefix="g131-image-budget-"))
    project = tmp / "project"
    shutil.copytree(base.FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid"))
    log_path = tmp / "g131-image-budget.log"
    try:
        cmd = [
            str(exe),
            "--editor",
            "--headless",
            "--path",
            str(project),
            "--agent-allow-danger",
            "--g126-endpoint=http://127.0.0.1:1/v1/chat/completions",
            "--g126-mode=image_budget",
        ]
        completed = subprocess.run(
            cmd,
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
            raise RuntimeError(f"image budget: editor exited {completed.returncode}\n{output[-6000:]}")
        for marker in ("G131_RESULT=PASS", "G131_FAILURES=0", "G126_RESULT=PASS"):
            if marker not in output:
                raise RuntimeError(f"image budget: missing {marker}\n{output[-6000:]}")
        for name in MARKERS:
            if f"G131_PASS={name}" not in output and f"G126_PASS={name}" not in output:
                raise RuntimeError(f"image budget: missing marker {name}\n{output[-6000:]}")
        if "G131_FAIL=" in output or "G126_FAIL=" in output:
            raise RuntimeError(f"image budget: failures in probe\n{output[-6000:]}")
        print(f"G131_IMAGE_BUDGET_LOG={log_path}")
    finally:
        if not keep:
            shutil.rmtree(tmp, ignore_errors=True)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=base.DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=120.0)
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G131_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    try:
        _run(args.exe, args.timeout, args.keep)
    except Exception as exc:  # noqa: BLE001 - driver reports the failure
        print(f"G131_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    print("G131_IMAGE_BUDGET=PASS")
    print("G131_RESULT=PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
