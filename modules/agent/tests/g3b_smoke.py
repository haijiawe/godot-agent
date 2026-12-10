#!/usr/bin/env python3
"""G3b acceptance driver: resource handles, property mutation, save and reopen.

Copies the G3b fixture to a temporary project, starts a real headless Godot
editor with --agent-write, and checks the probe's assertions. Standard library
only.
"""

from __future__ import annotations

import argparse
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g3b-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")

PASS_RE = re.compile(r"^G3B_PASS=(.+)$", re.MULTILINE)
FAIL_RE = re.compile(r"^G3B_FAIL=(.+?)(?:\s+(\{.*\}))?$", re.MULTILINE)
RESULT_RE = re.compile(r"^G3B_RESULT=(PASS|FAIL)$", re.MULTILINE)
FAILURES_RE = re.compile(r"^G3B_FAILURES=(\d+)$", re.MULTILINE)

REQUIRED_CHECKS = {
    "singleton_present",
    "resource_query_visible",
    "resource_mutate_visible",
    "resource_save_visible",
    "resource_release_visible",
    "resource_import_visible",
    "resource_import_status_visible",
    "resource_query_visible_read_only",
    "resource_mutate_hidden_read_only",
    "resource_save_hidden_read_only",
    "resource_import_hidden_read_only",
    "resource_import_status_visible_read_only",
    "danger_capped_at_write",
    "resource_mutate_visible_danger",
    "resource_import_visible_danger",
    "edited_scene_open",
    "edited_scene_root_name",
    "mesh_present",
    "base_hash_available",
    "import_source_hash_available",
    "import_dry_ok",
    "import_dry_not_applied",
    "import_dry_no_task",
    "import_start_ok",
    "import_task_id",
    "import_starts_queued",
    "import_task_done",
    "import_task_done_count",
    "import_sidecar_exists",
    "import_does_not_change_source_hash",
    "bulk_import_gate_required",
    "bulk_import_gate_metadata",
    "bulk_import_gate_no_task",
    "bulk_import_confirmed_starts",
    "bulk_import_confirmed_done",
    "import_queue_accepts_eight",
    "import_queue_rejects_ninth",
    "import_queue_busy_then_drains",
    "bad_import_source_hash_available",
    "bad_import_start_ok",
    "bad_import_task_id",
    "bad_import_task_failed",
    "bad_import_has_reason",
    "bad_import_does_not_change_source_hash",
    "bad_import_sidecar_invalid",
    "bad_import_sync_fails",
    "bad_import_sync_failed_count",
    "bad_import_sync_does_not_change_source_hash",
    "flaky_import_starts_valid",
    "flaky_import_fails",
    "flaky_import_preserves_sidecar",
    "flaky_import_preserves_source",
    "unknown_import_task_not_found",
    "base_query_ok",
    "base_handle_positive",
    "base_type",
    "base_albedo_color",
    "base_roughness",
    "same_path_same_handle",
    "same_path_cached",
    "create_material_ok",
    "create_material_handle",
    "create_material_type",
    "created_albedo_readback",
    "created_roughness_readback",
    "dry_create_ok",
    "dry_create_not_applied",
    "dry_create_no_handle",
    "unknown_handle_rejected",
    "non_resource_type_rejected",
    "unknown_resource_property_rejected",
    "unknown_object_handle_rejected",
    "bad_attach_left_mesh_unchanged",
    "attach_material_ok",
    "material_override_applied",
    "material_override_is_created",
    "dry_save_ok",
    "dry_save_not_applied",
    "dry_save_no_file",
    "save_requires_confirmation",
    "save_material_ok",
    "save_material_applied",
    "save_material_file_exists",
    "save_keeps_handle",
    "saved_path_reuses_handle",
    "saved_color_readback",
    "save_existing_requires_overwrite",
    "scene_save_ok",
    "scene_reopen_root",
    "reopen_material_override_present",
    "reopen_material_path",
    "reopen_material_color",
    "reopened_query_handle",
    "hundred_property_writes_ok",
    "hundred_property_writes_no_handle_leak",
    "hundred_property_writes_revision",
    "release_handle_ok",
    "released_handle_stale",
    "path_query_after_release_ok",
    "released_handle_not_reused",
    "missing_resource_not_found",
    "missing_query_does_not_change_base_hash",
}


def copy_project() -> tuple[Path, Path]:
    tmp = Path(tempfile.mkdtemp(prefix="g3b-smoke-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot"))
    return tmp, project


def run_editor(exe: Path, project: Path, timeout: int) -> tuple[int, str]:
    # Godot's headless editor occasionally exits with -1 before the probe
    # prints anything (same startup flake recorded for G0). Retry only that
    # exact no-output shape; a real probe failure always prints G3B_*.
    for attempt in range(2):
        code, text = _run_editor_once(exe, project, timeout)
        if code == 4294967295 and "G3B_" not in text and attempt == 0:
            print("  editor startup failed with -1 before probe output; retrying once")
            time.sleep(1.0)
            continue
        return code, text
    return code, text


def _run_editor_once(exe: Path, project: Path, timeout: int) -> tuple[int, str]:
    cmd = [
        str(exe),
        "--headless",
        "--editor",
        "--path",
        str(project),
        "--agent-write",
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
        partial = ""
        if exc.stdout:
            partial += exc.stdout if isinstance(exc.stdout, str) else exc.stdout.decode("utf-8", "replace")
        if exc.stderr:
            partial += "\n" + (exc.stderr if isinstance(exc.stderr, str) else exc.stderr.decode("utf-8", "replace"))
        print("----- partial editor output -----")
        print(partial)
        print("----- end partial editor output -----")
        raise RuntimeError(f"editor timed out after {timeout}s") from exc
    text = (proc.stdout or "") + "\n" + (proc.stderr or "")
    print(f"  editor exit={proc.returncode} elapsed={time.monotonic() - started:.1f}s")
    return proc.returncode, text


def main() -> int:
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--timeout", type=int, default=180)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--verbose", action="store_true")
    args = parser.parse_args()

    if not args.exe.exists():
        print(f"FAIL: editor binary not found: {args.exe}")
        return 2

    tmp, project = copy_project()
    try:
        print("G3b resource lifecycle acceptance")
        print(f"  project={project}")
        code, output = run_editor(args.exe, project, args.timeout)
        passes = {name.strip() for name in PASS_RE.findall(output)}
        fails = [(m.group(1).strip(), (m.group(2) or "").strip()) for m in FAIL_RE.finditer(output)]
        result = RESULT_RE.search(output)
        failures = FAILURES_RE.search(output)

        if args.verbose or fails or code != 0:
            print(output)

        missing = sorted(REQUIRED_CHECKS - passes)
        unexpected = sorted(passes - REQUIRED_CHECKS)
        ok = (
            code == 0
            and result is not None
            and result.group(1) == "PASS"
            and failures is not None
            and int(failures.group(1)) == 0
            and not fails
            and not missing
            and not unexpected
        )
        print(f"  passes={len(passes)} fails={len(fails)} result={result.group(1) if result else 'missing'}")
        if missing:
            print("  MISSING: " + ", ".join(missing))
        if unexpected:
            print("  UNEXPECTED: " + ", ".join(unexpected))
        for name, detail in fails:
            print(f"  FAIL {name} {detail or ''}".rstrip())
        print("PASS: G3b resource lifecycle acceptance" if ok else "FAIL: G3b resource lifecycle acceptance")
        return 0 if ok else 1
    finally:
        if args.keep:
            print(f"  kept project: {project}")
        else:
            shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
