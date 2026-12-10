#!/usr/bin/env python3
"""G168 acceptance driver: project.setting, shader.* and per-role tool scopes."""

from __future__ import annotations

import argparse
import shutil
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g168-tool-gaps"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")

REQUIRED = [
    "host_present",
    "policy_valid",
    "policy_role_count",
    "art_shared_count",
    "art_shared_list",
    "art_bundle_count",
    "art_tool_count",
    "art_exclusive_count",
    "orchestrator_exclusive_agent",
    "orchestrator_exclusive_count",
    "session_present",
    "chat_present",
    "godot_roles_ok",
    "art_roles_ok",
    "art_has_shader.query",
    "vfx_has_shader.validate",
    "tech-art_has_shader.mutate",
    "ui_has_project.setting",
    "godot_has_scene.mutate",
    "godot_has_scene.create",
    "godot_has_scene.save",
    "godot_has_scene.open",
    "animation_has_scene.mutate",
    "animation_has_resource.mutate",
    "animation_has_resource.save",
    "animation_has_skeleton.mutate",
    "role_scope_subset",
    "role_scope_smaller_than_all",
    "project_setting_dry_ok",
    "project_setting_dry_would_set",
    "project_setting_write_ok",
    "project_setting_saved",
    "project_setting_after",
    "project_query_settings_ok",
    "project_query_settings_readback",
    "project_setting_rejects_autoload",
    "project_godot_persisted",
    "shader_validate_valid_ok",
    "shader_validate_valid_flag",
    "shader_validate_type",
    "shader_validate_invalid_rejected",
    "shader_validate_invalid_code",
    "shader_validate_error_line",
    "shader_validate_include_ok",
    "shader_create_dry_ok",
    "shader_create_dry_would_write",
    "shader_create_write_ok",
    "shader_create_saved",
    "shader_create_readback",
    "shader_file_exists",
    "shader_create_no_overwrite",
    "shader_create_no_overwrite_code",
    "shader_query_ok",
    "shader_query_type",
    "shader_query_uniforms",
    "shader_query_code",
    "shader_save_write_ok",
    "shader_save_uniform_added",
    "shader_mutate_invalid_rejected",
    "shader_mutate_invalid_code",
    "shader_include_write_ok",
    "shader_include_query_ok",
    "shader_include_flag",
]


def run(exe: Path, keep: bool, timeout: float) -> None:
    tmp = Path(tempfile.mkdtemp(prefix="g168-tool-gaps-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid", "*.import"))
    try:
        cmd = [
            str(exe), "--editor", "--headless", "--path", str(project),
            "--agent-allow-danger",
        ]
        log_path = tmp / "g168.log"
        with log_path.open("w", encoding="utf-8", errors="replace") as log_file:
            completed = subprocess.run(
                cmd, cwd=project, stdout=log_file, stderr=subprocess.STDOUT,
                timeout=timeout,
            )
        output = log_path.read_text(encoding="utf-8", errors="replace")
        if completed.returncode != 0:
            raise RuntimeError(f"editor exited {completed.returncode}\n{output[-30000:]}")
        if "G168_RESULT=PASS" not in output or "G168_FAILURES=0" not in output:
            raise RuntimeError(f"G168 probe did not pass\n{output[-30000:]}")
        missing = [name for name in REQUIRED if f"G168_PASS={name}" not in output]
        if missing:
            raise RuntimeError(f"missing G168_PASS entries: {missing}\n{output[-30000:]}")
        print(f"G168_CHECKS={len(REQUIRED)}")
        print(f"G168_LOG={log_path}")
        if keep:
            print(f"G168_PROJECT={project}")
        else:
            shutil.rmtree(tmp, ignore_errors=True)
    except Exception:
        print(f"G168_TMP={tmp}")
        raise


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=300.0)
    args = parser.parse_args()
    run(args.exe, args.keep, args.timeout)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
