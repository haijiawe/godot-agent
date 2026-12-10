"""G61: editor.view lock/unlock/group/ungroup on 2D and 3D selections."""
from __future__ import annotations

import argparse
import shutil
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
parser.add_argument("--headful", action="store_true", help="run with a real window")
args = parser.parse_args()

passed = 0
failed = 0


def check(name: str, condition: bool, detail: object = "") -> None:
    global passed, failed
    if condition:
        passed += 1
        print(f"PASS {name}")
    else:
        failed += 1
        print(f"FAIL {name} {detail}")


def state_by_path(data: dict) -> dict[str, dict]:
    return {str(item.get("path")): item for item in (data.get("selection") or [])}


def view(engine: V2Engine, action: str, **extra: object) -> dict:
    return engine.tool("editor.view", {"action": action, **extra})["data"]


def selection_state(engine: V2Engine) -> dict[str, dict]:
    return state_by_path(view(engine, "state"))


def tool_error(engine: V2Engine, name: str, arguments: dict) -> dict:
    reply = engine.call("tools/call", {"name": name, "arguments": arguments, "dry_run": False})
    return reply["result"]["structuredContent"]


root = Path(tempfile.mkdtemp(prefix="g61-lock-group-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g61-project", project)
    with V2Engine(exe=args.exe, project=project, token="g61", headless=not args.headful) as engine:
        names = {tool["name"] for tool in engine.call("tools/list", {})["result"]["tools"]}
        check("tool count is at least 59", len(names) >= 59, len(names))

        opened3d = engine.tool("scene.open", {"path": "res://g61_3d.tscn"})["data"]
        check("3D scene opens", opened3d.get("path") == "res://g61_3d.tscn", str(opened3d))
        check("default main screen is 3D", view(engine, "state").get("space") == "3d")

        engine.tool("editor.selection", {"paths": ["/root/Main/A", "/root/Main/B"]})
        check("3D selection has two nodes", engine.tool("editor.selection", {})["data"].get("count") == 2)

        locked3d = view(engine, "lock")
        locked_states = state_by_path({"selection": locked3d.get("selected_after") or []})
        check("3D lock reports two nodes", locked3d.get("count") == 2, str(locked3d))
        check("3D lock changes state", locked3d.get("changed") is True, str(locked3d))
        check("3D lock applies", locked3d.get("applied") is True, str(locked3d))
        check("3D lock marks A locked", locked_states.get("/root/Main/A", {}).get("locked") is True, str(locked3d))
        check("3D lock marks B locked", locked_states.get("/root/Main/B", {}).get("locked") is True, str(locked3d))
        check("3D state shows A locked", selection_state(engine).get("/root/Main/A", {}).get("locked") is True)

        locked_again = view(engine, "lock")
        check("3D lock is idempotent", locked_again.get("already") is True and locked_again.get("applied") is False, str(locked_again))
        check("3D lock idempotent does not change", locked_again.get("changed") is False, str(locked_again))

        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": False})
        after_undo = selection_state(engine)
        check("3D undo unlocks A", after_undo.get("/root/Main/A", {}).get("locked") is False, str(after_undo))
        check("3D undo unlocks B", after_undo.get("/root/Main/B", {}).get("locked") is False, str(after_undo))

        view(engine, "lock")
        unlocked3d = view(engine, "unlock")
        unlocked_states = state_by_path({"selection": unlocked3d.get("selected_after") or []})
        check("3D unlock changes state", unlocked3d.get("changed") is True, str(unlocked3d))
        check("3D unlock clears A", unlocked_states.get("/root/Main/A", {}).get("locked") is False, str(unlocked3d))
        check("3D unlock clears B", unlocked_states.get("/root/Main/B", {}).get("locked") is False, str(unlocked3d))

        grouped3d = view(engine, "group")
        grouped_states = state_by_path({"selection": grouped3d.get("selected_after") or []})
        check("3D group marks A grouped", grouped_states.get("/root/Main/A", {}).get("grouped") is True, str(grouped3d))
        check("3D group marks B grouped", grouped_states.get("/root/Main/B", {}).get("grouped") is True, str(grouped3d))

        grouped_again = view(engine, "group")
        check("3D group is idempotent", grouped_again.get("already") is True and grouped_again.get("applied") is False, str(grouped_again))

        ungrouped3d = view(engine, "ungroup")
        ungrouped_states = state_by_path({"selection": ungrouped3d.get("selected_after") or []})
        check("3D ungroup clears A", ungrouped_states.get("/root/Main/A", {}).get("grouped") is False, str(ungrouped3d))
        check("3D ungroup clears B", ungrouped_states.get("/root/Main/B", {}).get("grouped") is False, str(ungrouped3d))

        view(engine, "group")
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": False})
        after_group_undo = selection_state(engine)
        check("3D undo ungroups A", after_group_undo.get("/root/Main/A", {}).get("grouped") is False, str(after_group_undo))
        check("3D undo ungroups B", after_group_undo.get("/root/Main/B", {}).get("grouped") is False, str(after_group_undo))

        view(engine, "main_screen", name="2D")
        opened2d = engine.tool("scene.open", {"path": "res://g61_2d.tscn"})["data"]
        check("2D scene opens", opened2d.get("path") == "res://g61_2d.tscn", str(opened2d))
        check("2D main screen active", view(engine, "state").get("space") == "2d")
        pivot2d = view(engine, "tool_mode", name="edit_pivot")
        check("2D edit_pivot mode applies", pivot2d.get("current") == "edit_pivot", str(pivot2d))
        list2d = view(engine, "tool_mode", name="list_select")
        check("2D list_select mode applies", list2d.get("current") == "list_select", str(list2d))
        select2d = view(engine, "tool_mode", name="select")
        check("2D select mode restores", select2d.get("current") == "select", str(select2d))
        engine.tool("editor.selection", {"paths": ["/root/Main/A", "/root/Main/B"]})

        locked2d = view(engine, "lock")
        locked2d_states = state_by_path({"selection": locked2d.get("selected_after") or []})
        check("2D lock marks A locked", locked2d_states.get("/root/Main/A", {}).get("locked") is True, str(locked2d))
        check("2D lock marks B locked", locked2d_states.get("/root/Main/B", {}).get("locked") is True, str(locked2d))

        unlocked2d = view(engine, "unlock")
        unlocked2d_states = state_by_path({"selection": unlocked2d.get("selected_after") or []})
        check("2D unlock clears A", unlocked2d_states.get("/root/Main/A", {}).get("locked") is False, str(unlocked2d))
        check("2D unlock clears B", unlocked2d_states.get("/root/Main/B", {}).get("locked") is False, str(unlocked2d))

        grouped2d = view(engine, "group")
        grouped2d_states = state_by_path({"selection": grouped2d.get("selected_after") or []})
        check("2D group marks A grouped", grouped2d_states.get("/root/Main/A", {}).get("grouped") is True, str(grouped2d))
        check("2D group marks B grouped", grouped2d_states.get("/root/Main/B", {}).get("grouped") is True, str(grouped2d))

        ungrouped2d = view(engine, "ungroup")
        ungrouped2d_states = state_by_path({"selection": ungrouped2d.get("selected_after") or []})
        check("2D ungroup clears A", ungrouped2d_states.get("/root/Main/A", {}).get("grouped") is False, str(ungrouped2d))
        check("2D ungroup clears B", ungrouped2d_states.get("/root/Main/B", {}).get("grouped") is False, str(ungrouped2d))

        engine.tool("editor.selection", {"paths": ["/root/Main/A"]})
        dry_lock = engine.tool("editor.view", {"action": "lock"}, dry_run=True)["data"]
        check("lock dry-run plans", dry_lock.get("would_apply") is True and dry_lock.get("dry_run") is True, str(dry_lock))
        check("lock dry-run keeps unlocked", selection_state(engine).get("/root/Main/A", {}).get("locked") is False)
        live_lock = view(engine, "lock")
        check("lock after dry-run applies", live_lock.get("changed") is True, str(live_lock))
        view(engine, "unlock")

        engine.tool("editor.selection", {"clear": True})
        empty_lock = tool_error(engine, "editor.view", {"action": "lock"})
        check("lock without selection fails", empty_lock.get("ok") is False and empty_lock.get("code") == "precondition_failed", str(empty_lock))
        check("lock without selection reports reason", (empty_lock.get("data") or {}).get("reason") == "no_selection", str(empty_lock))

        meta3d = selection_state(engine)
        check("empty selection state is empty", meta3d == {}, str(meta3d))
finally:
    shutil.rmtree(root, ignore_errors=True)

mode = "headful" if args.headful else "headless"
print(f"\nG61 {mode}: {passed} passed, {failed} failed")
if failed:
    raise SystemExit(1)
