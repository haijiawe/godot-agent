#!/usr/bin/env python3
"""G301: project.acceptance_scaffold turns the acceptance contract into wiring.

Pins the loop a weak model could not complete on its own:
contract -> check (command_missing) -> scaffold text -> write + autoload ->
check (clean) -> refusal without overwrite -> dry-run does not touch the disk.
"""

from __future__ import annotations

import argparse
import json
import shutil
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

PASSED = 0
FAILED = 0


def check(name: str, condition: bool, detail: object = "") -> None:
    global PASSED, FAILED
    if condition:
        PASSED += 1
        print(f"PASS {name}")
    else:
        FAILED += 1
        print(f"FAIL {name} {detail}")


def call(engine: V2Engine, name: str, args: dict, *, dry_run: bool = False, confirm: bool = False) -> dict:
    params = {"name": name, "arguments": args, "dry_run": dry_run}
    if confirm:
        params["confirm"] = True
    reply = engine.call("tools/call", params)
    if "error" in reply:
        return {"ok": False, "code": "rpc_error", "message": str(reply["error"]), "data": {}}
    return reply["result"]["structuredContent"]


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    args = parser.parse_args()

    root = Path(tempfile.mkdtemp(prefix="g301-scaffold-"))
    project = root / "project"
    project.mkdir(parents=True)
    (project / "project.godot").write_text(
        '; Engine configuration file.\nconfig_version=5\n\n[application]\n\n'
        'config/name="G301"\nrun/main_scene="res://main.tscn"\n',
        encoding="utf-8",
    )
    contract_dir = project / ".agent"
    contract_dir.mkdir(parents=True)
    (contract_dir / "acceptance.json").write_text(
        json.dumps({
            "files": ["main.tscn"],
            "main_scene": "res://main.tscn",
            "commands": ["breakout_state", "ball-speed"],
        }),
        encoding="utf-8",
    )
    (project / "main.tscn").write_text("[gd_scene format=3]\n\n[node name=\"Main\" type=\"Node2D\"]\n", encoding="utf-8")

    scaffold = project / "agent_acceptance.gd"

    try:
        with V2Engine(exe=args.exe, project=project, token="g301", headless=True) as engine:
            before = call(engine, "project.acceptance", {"action": "check"})
            codes = [str(item.get("code")) for item in before["data"].get("violations", [])]
            check("check_before_flags_commands", "command_missing" in codes, codes)
            check("check_before_lists_required", before["data"].get("commands_required") == ["breakout_state", "ball-speed"])

            text_only = call(engine, "project.acceptance_scaffold", {"write": False})
            text = str(text_only["data"].get("text", ""))
            check("text_has_both_commands", 'register_command("breakout_state"' in text
                  and 'register_command("ball-speed"' in text, text[:200])
            check("text_extends_node", text.startswith("# Generated") and "extends Node" in text)
            check("text_sanitizes_method", "_state_ball_speed" in text)
            check("text_only_writes_nothing", not scaffold.exists())
            check("text_only_reports_written_false", text_only["data"].get("written") is False)

            dry = call(engine, "project.acceptance_scaffold", {"autoload": True}, dry_run=True)
            check("dry_run_would_write", dry["data"].get("would_write") is True)
            check("dry_run_keeps_disk_clean", not scaffold.exists())

            written = call(engine, "project.acceptance_scaffold", {"autoload": True})
            check("write_ok", written["ok"] is True, written)
            check("write_reports_saved", written["data"].get("written") is True)
            check("autoload_saved", written["data"].get("autoload_saved") is True, written["data"])
            check("file_created", scaffold.exists())
            body = scaffold.read_text(encoding="utf-8")
            check("file_has_ready_guard", 'Engine.has_singleton("AgentHost")' in body)
            check("file_has_two_handlers", body.count("func _state_") == 2, body)

            settings_text = (project / "project.godot").read_text(encoding="utf-8")
            check("autoload_persisted", "[autoload]" in settings_text
                  and 'AgentAcceptance="*res://agent_acceptance.gd"' in settings_text,
                  settings_text[-200:])

            after = call(engine, "project.acceptance", {"action": "check"})
            codes_after = [str(item.get("code")) for item in after["data"].get("violations", [])]
            check("check_after_clean_of_commands", "command_missing" not in codes_after, codes_after)
            check("check_after_ok", after["data"].get("ok") is True, after["data"].get("violations"))

            refused = call(engine, "project.acceptance_scaffold", {})
            check("refuse_without_overwrite", refused["ok"] is False
                  and refused["code"] == "precondition_failed", refused)

            replaced = call(engine, "project.acceptance_scaffold", {"overwrite": True})
            check("overwrite_allowed", replaced["ok"] is True and replaced["data"].get("written") is True)

            bad_path = call(engine, "project.acceptance_scaffold", {"path": "agent_acceptance.txt", "overwrite": True})
            check("reject_non_gd_path", bad_path["ok"] is False and bad_path["code"] == "invalid_params", bad_path)

        # A project without a contract must not silently succeed.
        bare = root / "bare"
        bare.mkdir()
        (bare / "project.godot").write_text("config_version=5\n", encoding="utf-8")
        with V2Engine(exe=args.exe, project=bare, token="g301bare", headless=True) as engine:
            none = call(engine, "project.acceptance_scaffold", {})
            check("no_contract_is_not_found", none["ok"] is False and none["code"] == "not_found", none)
    finally:
        shutil.rmtree(root, ignore_errors=True)

    print(f"G301_CHECKS={PASSED + FAILED}")
    print(f"G301_PASSED={PASSED}")
    print(f"G301_FAILED={FAILED}")
    return 0 if FAILED == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
