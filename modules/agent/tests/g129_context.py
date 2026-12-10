#!/usr/bin/env python3
"""G129 acceptance: Workbench context panel shows editor context.

Runs the real editor with the G126 fixture. The probe opens `main.tscn`,
selects its `Target` child, opens `main.gd`, and seeds the recent-scenes
metadata. It then asserts `llm_context().ambient` exposes selection, open
script, open scripts and recent scenes, and that the visible ContextPanel
renders them.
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
    "configured",
    "scene_open",
    "target_present",
    "edited_scene",
    "selected_count",
    "selected_target",
    "selected_type",
    "open_script",
    "open_scripts",
    "recent_scenes",
    "context_controls",
    "context_panel_visible",
    "context_panel_text",
)


def _run(exe: Path, timeout: float, keep: bool) -> None:
    tmp = Path(tempfile.mkdtemp(prefix="g129-context-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid"))
    log_path = tmp / "g129-context.log"
    try:
        cmd = [
            str(exe),
            "--editor",
            "--headless",
            "--path",
            str(project),
            "--agent-allow-danger",
            "--g126-endpoint=http://127.0.0.1:1/v1/chat/completions",
            "--g126-mode=context",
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
            raise RuntimeError(f"context: editor exited {completed.returncode}\n{output[-6000:]}")
        for marker in ("G129_RESULT=PASS", "G129_FAILURES=0", "G126_RESULT=PASS"):
            if marker not in output:
                raise RuntimeError(f"context: missing {marker}\n{output[-6000:]}")
        for name in MARKERS:
            if f"G129_PASS={name}" not in output and f"G126_PASS={name}" not in output:
                raise RuntimeError(f"context: missing marker {name}\n{output[-6000:]}")
        if "G129_FAIL=" in output or "G126_FAIL=" in output:
            raise RuntimeError(f"context: failures in probe\n{output[-6000:]}")
        print(f"G129_CONTEXT_LOG={log_path}")
    finally:
        if not keep:
            shutil.rmtree(tmp, ignore_errors=True)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=150.0)
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G129_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    try:
        _run(args.exe, args.timeout, args.keep)
    except Exception as exc:  # noqa: BLE001 - driver reports the failure
        print(f"G129_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    print("G129_CONTEXT=PASS")
    print("G129_RESULT=PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
