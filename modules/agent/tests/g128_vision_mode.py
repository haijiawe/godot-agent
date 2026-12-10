#!/usr/bin/env python3
"""G128 acceptance: Workbench vision-mode switch is real and persisted.

Runs the real editor with the G126 fixture. The probe configures a dummy
endpoint (no request is made), opens the Workbench settings dialog, switches
`LLMVision` through always/never/auto, saves each time, and asserts both the
live `llm_describe().vision_mode` and the EditorSettings value. It then reopens
the dialog and checks the option reads back.
"""

from __future__ import annotations

import argparse
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import g126_plan_repair as base

DEFAULT_EXE = base.DEFAULT_EXE
FIXTURE = base.FIXTURE

MARKERS = (
    "mode",
    "endpoint",
    "initial_configured",
    "initial_vision_mode",
    "settings_dialog_present",
    "settings_button_present",
    "vision_control_present",
    "vision_initial_auto",
    "saved_always",
    "persisted_always",
    "reopened_always",
    "saved_never",
    "persisted_never",
    "reopened_never",
    "saved_auto",
    "persisted_auto",
    "reopened_auto",
)


def _run(exe: Path, timeout: float, keep: bool) -> None:
    tmp = Path(tempfile.mkdtemp(prefix="g128-vision-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid"))
    log_path = tmp / "g128-vision.log"
    try:
        cmd = [
            str(exe),
            "--editor",
            "--headless",
            "--path",
            str(project),
            "--agent-allow-danger",
            "--g126-endpoint=http://127.0.0.1:1/v1/chat/completions",
            "--g126-mode=settings",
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
            raise RuntimeError(f"settings: editor exited {completed.returncode}\n{output[-6000:]}")
        for marker in ("G128_RESULT=PASS", "G128_FAILURES=0", "G126_RESULT=PASS"):
            if marker not in output:
                raise RuntimeError(f"settings: missing {marker}\n{output[-6000:]}")
        for name in MARKERS:
            if f"G128_PASS={name}" not in output and f"G126_PASS={name}" not in output:
                raise RuntimeError(f"settings: missing marker {name}\n{output[-6000:]}")
        if "G128_FAIL=" in output or "G126_FAIL=" in output:
            raise RuntimeError(f"settings: failures in probe\n{output[-6000:]}")
        print(f"G128_VISION_LOG={log_path}")
    finally:
        if not keep:
            shutil.rmtree(tmp, ignore_errors=True)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=120.0)
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G128_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    try:
        _run(args.exe, args.timeout, args.keep)
    except Exception as exc:  # noqa: BLE001 - driver reports the failure
        print(f"G128_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    print("G128_VISION=PASS")
    print("G128_RESULT=PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
