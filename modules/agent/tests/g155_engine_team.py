#!/usr/bin/env python3
"""G155 acceptance driver: engine R&D role pack + configured engine.build."""

from __future__ import annotations

import argparse
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g155-engine"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")

REQUIRED = [
    "host_present",
    "policy_loaded",
    "policy_valid",
    "policy_preset",
    "policy_role_count",
    "policy_default_viewer",
    "policy_role_descriptions",
    "session_present",
    "chat_present",
    "viewer_has_engine_classdb",
    "viewer_hides_engine_build",
    "orchestrator_has_engine_build",
    "orchestrator_hides_workspace_apply_patch",
    "engine-core_has_engine_build",
    "engine-core_has_workspace_apply_patch",
    "engine-core_has_editor_undo",
    "build_has_engine_build",
    "build_has_test_run",
    "build_hides_workspace_apply_patch",
    "patch-docs_has_workspace_apply_patch",
    "patch-docs_hides_engine_build",
    "admin_has_engine_build",
    "union_has_engine_build",
    "union_has_apply_patch",
    "union_hides_scene_mutate",
    "workbench_role_select_present",
    "workbench_role_count",
    "workbench_phase_present",
    "workbench_sidebar_present",
    "workbench_composer_present",
    "config_build_ok",
    "config_test_ok",
    "build_dry_run_would_start",
    "build_dry_run_no_job",
    "build_start_job_id",
    "build_status_ok",
    "build_exit_zero",
    "build_log_marker",
    "build_log_not_truncated",
    "test_status_ok",
    "test_exit_zero",
    "test_log_marker",
    "cancel_job_running_before_cancel",
    "cancel_reports_cancelled",
    "cancel_status_cancelled",
]


def run(exe: Path, keep: bool, timeout: float) -> None:
    tmp = Path(tempfile.mkdtemp(prefix="g155-engine-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid", "*.import"))
    python = Path(sys.executable).as_posix()
    for rel in (".agent/engine.json", "addons/g155_probe/plugin.gd"):
        path = project / rel
        path.write_text(path.read_text(encoding="utf-8").replace("__AGENT_PYTHON__", python), encoding="utf-8")
    try:
        cmd = [
            str(exe),
            "--editor",
            "--headless",
            "--path",
            str(project),
            "--agent-allow-danger",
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
        log_path = tmp / "g155.log"
        log_path.write_text(output, encoding="utf-8")
        if completed.returncode != 0:
            raise RuntimeError(f"editor exited {completed.returncode}\n{output[-12000:]}")
        if "G155_RESULT=PASS" not in output or "G155_FAILURES=0" not in output:
            raise RuntimeError(f"G155 probe did not pass\n{output[-16000:]}")
        missing = [name for name in REQUIRED if f"G155_PASS={name}" not in output]
        if missing:
            raise RuntimeError(f"missing G155_PASS entries: {missing}\n{output[-16000:]}")
        print(f"G155_LOG={log_path}")
        print(f"G155_CHECKS={len(REQUIRED)}")
        if keep:
            print(f"G155_PROJECT={project}")
        else:
            shutil.rmtree(tmp, ignore_errors=True)
    except Exception:
        print(f"G155_TMP={tmp}")
        raise


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=240.0)
    args = parser.parse_args()
    run(args.exe, args.keep, args.timeout)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
