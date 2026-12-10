#!/usr/bin/env python3
"""G154 acceptance driver: built-in `godot-team` role pack."""

from __future__ import annotations

import argparse
import json
import shutil
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g154-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")

ROLE_TOOLS = {
    "viewer": (
        ["scene.query", "workspace.read", "resource.query"],
        ["scene.mutate", "workspace.apply_patch"],
    ),
    "orchestrator": (
        ["agent.spawn", "task.plan"],
        ["workspace.apply_patch", "scene.mutate"],
    ),
    "scene": (
        ["scene.mutate", "animation.mutate", "navigation.bake"],
        ["workspace.apply_patch", "script.run"],
    ),
    "script": (
        ["workspace.apply_patch", "script.run", "project.input"],
        ["scene.mutate", "runtime.command"],
    ),
    "resource": (
        ["resource.mutate", "image.mutate", "material.mutate"],
        ["scene.mutate", "workspace.apply_patch"],
    ),
    "ui": (
        ["editor.ui_edit", "theme.mutate", "scene.create"],
        ["workspace.apply_patch", "runtime.command"],
    ),
    "qa": (
        ["test.run", "logs.query", "runtime.run"],
        ["workspace.apply_patch", "scene.mutate"],
    ),
    "admin": (
        ["workspace.apply_patch", "agent.spawn", "scene.mutate", "runtime.command"],
        [],
    ),
}

MERGE_POLICY = {
    "version": 1,
    "preset": "godot-team",
    "default_role": "viewer",
    "roles": {
        "docs": {
            "description": "文档：只读检索文档与符号。",
            "allow": ["workspace.read", "workspace.search", "workspace.symbols"],
        },
        "scene": {
            "description": "仅查询场景（本地覆盖预设）。",
            "allow": ["scene.query"],
            "deny": ["scene.mutate"],
        },
    },
}

COMMON = [
    "host_present",
    "policy_loaded",
    "policy_valid",
    "policy_preset",
    "policy_role_count",
    "policy_default_viewer",
    "policy_path",
    "policy_role_descriptions",
    "session_present",
    "chat_present",
    "union_set_ok",
    "union_roles_size",
    "union_has_test_run",
    "llm_state_team_roles",
    "workbench_reset_viewer",
    "workbench_role_select_present",
    "workbench_role_count",
    "workbench_default_viewer",
    "workbench_role_status_present",
]


def required_for(mode: str) -> list[str]:
    names = list(COMMON)
    roles = list(ROLE_TOOLS)
    if mode == "merge":
        roles.append("docs")
        names.extend(["union_has_script_patch", "union_hides_scene_mutate"])
    else:
        names.extend(["union_has_scene_mutate", "union_hides_patch"])
    for role in roles:
        names.append(f"policy_has_{role}")
        names.append(f"workbench_has_{role}")
        present, absent = ROLE_TOOLS.get(role, (["workspace.read", "workspace.symbols"], ["workspace.apply_patch"]))
        if mode == "merge" and role == "scene":
            present, absent = ["scene.query"], ["scene.mutate", "animation.mutate", "workspace.apply_patch"]
        names.append(f"{role}_nonempty")
        names.extend(f"{role}_has_{name}" for name in present)
        names.extend(f"{role}_hides_{name}" for name in absent)
    return names


def run(exe: Path, mode: str, keep: bool, timeout: float) -> None:
    tmp = Path(tempfile.mkdtemp(prefix=f"g154-{mode}-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid"))
    if mode == "merge":
        (project / ".agent" / "team_policy.json").write_text(
            json.dumps(MERGE_POLICY, ensure_ascii=False, indent=2) + "\n",
            encoding="utf-8",
        )
    try:
        cmd = [
            str(exe),
            "--editor",
            "--headless",
            "--path",
            str(project),
            "--agent-allow-danger",
            f"--g154-mode={mode}",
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
        log_path = tmp / "g154.log"
        log_path.write_text(output, encoding="utf-8")
        if completed.returncode != 0:
            raise RuntimeError(f"[{mode}] editor exited {completed.returncode}\n{output[-8000:]}")
        if "G154_RESULT=PASS" not in output or "G154_FAILURES=0" not in output:
            raise RuntimeError(f"[{mode}] G154 probe did not pass\n{output[-12000:]}")
        required = required_for(mode)
        missing = [name for name in required if f"G154_PASS={name}" not in output]
        if missing:
            raise RuntimeError(f"[{mode}] missing G154_PASS entries: {missing}\n{output[-12000:]}")
        print(f"G154_{mode.upper()}_LOG={log_path}")
        print(f"G154_{mode.upper()}_CHECKS={len(required)}")
        if keep:
            print(f"G154_{mode.upper()}_PROJECT={project}")
        else:
            shutil.rmtree(tmp, ignore_errors=True)
    except Exception:
        print(f"G154_{mode.upper()}_TMP={tmp}")
        raise


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=180.0)
    args = parser.parse_args()
    run(args.exe, "pack", args.keep, args.timeout)
    run(args.exe, "merge", args.keep, args.timeout)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
