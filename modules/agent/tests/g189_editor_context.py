"""G189 editor context tools.

Exercises the four editor-context tools against a real headless editor:
scene tabs, current script state, resource import state, and run state.
"""
from __future__ import annotations

import argparse
import shutil
import sys
import tempfile
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
args = parser.parse_args()

passed = 0
failed = 0


def check(name: str, condition: bool, detail: str = "") -> None:
    global passed, failed
    if condition:
        passed += 1
        print(f"PASS {name}")
    else:
        failed += 1
        print(f"FAIL {name} {detail}")


def raw_tool(engine: V2Engine, name: str, arguments: dict, *, dry_run: bool = False, confirm: bool = False) -> dict:
    params = {"name": name, "arguments": arguments, "dry_run": dry_run}
    if confirm:
        params["confirm"] = True
    reply = engine.call("tools/call", params)
    if "error" in reply:
        return {"code": "rpc_error", "error": str(reply["error"]), "data": {}}
    return reply["result"]["structuredContent"]


root = Path(tempfile.mkdtemp(prefix="g189-editor-context-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g189-project", project)
    with V2Engine(exe=args.exe, project=project, token="g189") as engine:
        time.sleep(5)
        tools = engine.call("tools/list", {})["result"]["tools"]
        names = {tool["name"] for tool in tools}
        for name in ("editor.scene_tabs", "editor.script_state", "resource.import_queue", "editor.run_state"):
            check(f"tools list has {name}", name in names, sorted(names))

        state = raw_tool(engine, "editor.scene_tabs", {"action": "list"})
        check("scene tabs list ok", state.get("code") == "ok", state)
        check("scene tabs starts blank", state.get("data", {}).get("current") == "", state)

        dry = raw_tool(engine, "editor.scene_tabs", {"action": "activate", "path": "res://test_scene.tscn"}, dry_run=True)
        check("activate dry-run", dry.get("code") == "ok" and dry["data"].get("status") == "dry_run", dry)
        opened = raw_tool(engine, "editor.scene_tabs", {"action": "activate", "path": "res://test_scene.tscn"})
        check("activate applies", opened.get("code") == "ok" and opened["data"].get("applied") is True, opened)
        time.sleep(1)
        after = raw_tool(engine, "editor.scene_tabs", {"action": "list"})
        check("current scene after activate", after["data"].get("current") == "res://test_scene.tscn", after)
        check("scene is not dirty", after["data"].get("scenes") and after["data"]["scenes"][0].get("dirty") is False, after)

        script_open = raw_tool(engine, "editor.open", {"path": "res://test_node.gd", "line": 3, "column": 1})
        check("script open", script_open.get("code") == "ok", script_open)
        time.sleep(1)
        script = raw_tool(engine, "editor.script_state", {})
        check("script state ok", script.get("code") == "ok", script)
        check("script current path", script["data"].get("current") == "res://test_node.gd", script)
        check("script caret line", script["data"].get("caret_line") == 3, script)
        check("script open list", script["data"].get("open_scripts") == ["res://test_node.gd"], script)

        save_gate = raw_tool(engine, "editor.scene_tabs", {"action": "save", "target": "current"})
        check("save gate", save_gate.get("code") == "confirmation_required", save_gate)
        check("save gate has token", bool(save_gate.get("data", {}).get("confirm_token")), save_gate)
        saved = raw_tool(engine, "editor.scene_tabs", {"action": "save", "target": "current"}, confirm=True)
        check("save applies", saved.get("code") == "ok" and saved["data"].get("applied") is True, saved)

        imports = raw_tool(engine, "resource.import_queue", {"action": "state"})
        check("import state ok", imports.get("code") == "ok", imports)
        check("import state fields", {"scanning", "importing", "progress", "tracked_files"} <= set(imports.get("data", {})), imports)
        check("import tracked files", imports["data"].get("tracked_files", 0) >= 2, imports)

        reimport_gate = raw_tool(engine, "resource.import_queue", {"action": "reimport", "paths": ["res://test_node.gd"]})
        check("reimport gate", reimport_gate.get("code") == "confirmation_required", reimport_gate)
        reimported = raw_tool(engine, "resource.import_queue", {"action": "reimport", "paths": ["res://test_node.gd"]}, confirm=True)
        check("reimport applies", reimported.get("code") == "ok" and reimported["data"].get("applied") is True, reimported)

        run_state = raw_tool(engine, "editor.run_state", {"action": "state"})
        check("run state initially stopped", run_state.get("code") == "ok" and run_state["data"].get("playing") is False, run_state)
        play_gate = raw_tool(engine, "editor.run_state", {"action": "play", "target": "current"})
        check("play gate", play_gate.get("code") == "confirmation_required", play_gate)
        played = raw_tool(engine, "editor.run_state", {"action": "play", "target": "current"}, confirm=True)
        check("play applies", played.get("code") == "ok" and played["data"].get("applied") is True, played)
        time.sleep(2)
        playing = raw_tool(engine, "editor.run_state", {"action": "state"})
        check("run state playing", playing["data"].get("playing") is True, playing)
        check("run scene path", playing["data"].get("scene") == "res://test_scene.tscn", playing)
        stopped = raw_tool(engine, "editor.run_state", {"action": "stop"}, confirm=True)
        check("stop applies", stopped.get("code") == "ok", stopped)
        time.sleep(1)
        stopped_state = raw_tool(engine, "editor.run_state", {"action": "state"})
        check("run state stopped", stopped_state["data"].get("playing") is False, stopped_state)

        close_gate = raw_tool(engine, "editor.scene_tabs", {"action": "close"})
        check("close gate", close_gate.get("code") == "confirmation_required", close_gate)
        closed = raw_tool(engine, "editor.scene_tabs", {"action": "close"}, confirm=True)
        check("close applies", closed.get("code") == "ok" and closed["data"].get("applied") is True, closed)
        time.sleep(1)
        closed_state = raw_tool(engine, "editor.scene_tabs", {"action": "list"})
        check("scene closed", closed_state["data"].get("current") == "", closed_state)
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G189_RESULT={'PASS' if failed == 0 else 'FAIL'} passed={passed} failed={failed}")
raise SystemExit(0 if failed == 0 else 1)
