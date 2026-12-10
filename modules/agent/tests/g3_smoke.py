#!/usr/bin/env python3
"""G3a acceptance driver: scene.mutate batch semantics, real Undo/Redo,
scene.open / scene.save, and node handle leases.

Copies the G3 fixture to a temporary project, starts a real headless Godot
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
FIXTURE = ROOT / "tests" / "fixtures" / "g3-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")

PASS_RE = re.compile(r"^G3_PASS=(.+)$", re.MULTILINE)
FAIL_RE = re.compile(r"^G3_FAIL=(.+?)(?:\s+(\{.*\}))?$", re.MULTILINE)
RESULT_RE = re.compile(r"^G3_RESULT=(PASS|FAIL)$", re.MULTILINE)
FAILURES_RE = re.compile(r"^G3_FAILURES=(\d+)$", re.MULTILINE)

REQUIRED_CHECKS = {
    "singleton_present",
    "default_session_write",
    "editor_write_tool_count",
    "scene_mutate_visible",
    "scene_query_preserved",
    "scene_io_visible",
    "scene_create_visible",
    "node_handles_issued",
    "node_handle_reused",
    "scene_version_present",
    "base_version_zero_rejected",
    "base_version_negative_rejected",
    "base_version_current_accepted",
    "base_version_set_applied",
    "base_version_stale_rejected",
    "base_version_conflict_no_write",
    "base_version_undo_restores",
    "scene_version_tracks_undo",
    "base_version_undo_conflict",
    "connect_dry_run_ok",
    "connect_invalid_signal_rejected",
    "connect_invalid_method_rejected",
    "connect_signature_type_rejected",
    "connect_signature_arity_rejected",
    "connect_signature_required_extra_rejected",
    "connect_signature_object_rejected",
    "connect_signature_default_extra_ok",
    "connect_signature_default_extra_value",
    "connect_signature_default_extra_undone",
    "connect_signature_object_ok",
    "signal_connect_ok",
    "signal_connect_delivers",
    "signal_connect_duplicate_rejected",
    "signal_connect_undone",
    "signal_connect_undo_stops_delivery",
    "signal_connect_redo_restores",
    "signal_connect_redo_delivers",
    "signal_connect_runtime_ok",
    "group_create_ok",
    "group_create_query",
    "group_create_undone",
    "group_create_redo_restores",
    "group_add_ok",
    "group_add_undone",
    "group_add_redo_restores",
    "group_add_duplicate_noop",
    "group_remove_ok",
    "group_remove_undo_restores",
    "group_remove_missing_noop",
    "group_deleted_same_batch_rejected",
    "group_delete_conflict_no_write",
    "instance_create_ok",
    "instance_property_applied",
    "instance_scene_path_preserved",
    "instance_children_present",
    "instance_query_scene_path",
    "instance_groups_query",
    "instance_create_undone",
    "instance_create_redo_restores",
    "instance_groups_redo_restores",
    "instance_type_and_scene_rejected",
    "instance_type_and_scene_no_write",
    "instance_missing_scene_rejected",
    "instance_missing_scene_no_write",
    "handle_set_ok",
    "handle_set_applied",
    "handle_set_undone",
    "node_and_handle_rejected",
    "unknown_node_handle_rejected",
    "node_handle_scoped_to_session",
    "editor_read_tool_count",
    "scene_mutate_hidden_in_read_only",
    "scene_open_read_only",
    "editor_danger_tool_count",
    "danger_session_capped_at_write",
    "scene_mutate_visible_in_danger",
    "scene_save_visible_in_danger",
    "edited_scene_open",
    "edited_scene_root_name",
    "marker_present",
    "dry_run_ok",
    "dry_run_not_applied",
    "dry_run_no_data_undo_seq",
    "dry_run_no_envelope_undo_seq",
    "dry_run_left_scene_unchanged",
    "bad_type_rejected",
    "atomic_failure_rejected",
    "atomic_failure_no_partial",
    "scene_path_mismatch_rejected",
    "batch_create_ok",
    "batch_create_undo_seq",
    "batch_create_count",
    "batch_undo_removes_all",
    "batch_redo_restores_all",
    "bulk_delete_dry_run_ok",
    "bulk_delete_requires_confirmation",
    "bulk_delete_unconfirmed_no_write",
    "bulk_delete_unconfirmed_no_version",
    "bulk_delete_confirmed_ok",
    "bulk_delete_undo_restores",
    "bulk_delete_token_single_use",
    "multi_delete_requires_confirmation",
    "multi_delete_unconfirmed_no_write",
    "multi_delete_confirmed_ok",
    "multi_delete_undo_restores",
    "single_delete_no_confirmation",
    "single_delete_undo_restores",
    "handles_survive_undo_redo",
    "unknown_property_rejected",
    "invalid_property_left_scene_unchanged",
    "set_properties_ok",
    "set_visible_applied",
    "set_position_applied",
    "set_visible_undone",
    "set_position_undone",
    "dry_set_ok",
    "dry_set_left_scene_unchanged",
    "create_parent_ok",
    "create_child_ok",
    "child_present",
    "subtree_handles_issued",
    "delete_parent_ok",
    "delete_removed_subtree",
    "delete_parent_applied",
    "delete_child_applied",
    "deleted_parent_handle_stale",
    "deleted_child_handle_stale",
    "delete_parent_undone",
    "delete_child_undone",
    "reparent_ok",
    "reparent_applied",
    "reparent_parent_name",
    "reparent_undone",
    "handle_survives_reparent",
    "handle_set_after_reparent_applied",
    "batch0_parent_before_save",
    "batch0_owner_before_save",
    "duplicate_create_ok",
    "duplicate_name_renamed",
    "duplicate_name_warning",
    "missing_node_rejected",
    "open_dry_run_current",
    "open_rejects_non_scene",
    "packed_scene_handles_rejected",
    "open_missing_not_found",
    "open_reload_blocks_dirty",
    "save_dry_run_current",
    "save_dry_run_no_write",
    "save_requires_confirmation",
    "save_rejects_outside_res",
    "save_as_new_path",
    "save_as_reports_paths",
    "save_as_file_exists",
    "save_as_writes_scene_content",
    "save_as_updates_edited_path",
    "save_existing_requires_overwrite",
    "save_guard_preserves_file",
    "open_already_current",
    "open_original_submitted",
    "open_original_reaches_edited",
    "open_original_root",
    "open_original_is_disk_state",
    "open_original_without_connection",
    "signal_connection_persisted",
    "runtime_connection_not_persisted",
    "group_create_persisted",
    "group_add_persisted",
    "instance_persisted",
    "instance_groups_persisted",
    "open_saved_groups_restored",
    "open_saved_instance_restored",
    "open_saved_instance_groups",
    "original_scene_handle_issued",
    "readonly_fixture_set",
    "save_read_only_rejected",
    "save_read_only_preserves_file",
    "open_saved_again_submitted",
    "open_saved_has_batch0",
    "open_saved_tree_has_batch0",
    "scene_switch_invalidates_handle",
    "scene_version_isolated_initial_increase",
    "scene_version_isolation_open_other",
    "scene_version_isolated_other_scene_increase",
    "scene_version_isolation_reopen_a",
    "scene_version_isolated_across_scenes",
    "handle_limit_scene_open",
    "handle_limit_subtrees_a_b",
    "handle_limit_too_large",
}


def write_handle_limit_scene(project: Path) -> None:
    lines = ["[gd_scene format=3]", "", '[node name="HandleLimitRoot" type="Node"]']
    for group in ("A", "B", "C"):
        lines.extend(["", f'[node name="{group}" type="Node" parent="."]'])
        for index in range(1400):
            lines.extend(["", f'[node name="{group}_{index}" type="Node" parent="{group}"]'])
    (project / "g3_handle_limit.tscn").write_text("\n".join(lines) + "\n", encoding="utf-8")


def copy_project() -> tuple[Path, Path]:
    tmp = Path(tempfile.mkdtemp(prefix="g3-smoke-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot"))
    write_handle_limit_scene(project)
    return tmp, project


def run_editor(exe: Path, project: Path, timeout: int) -> tuple[int, str]:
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
        print("G3 scene mutation/open/save acceptance")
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
        print("PASS: G3a scene.mutate/open/save acceptance" if ok else "FAIL: G3a scene.mutate/open/save acceptance")
        return 0 if ok else 1
    finally:
        if args.keep:
            print(f"  kept project: {project}")
        else:
            shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
