"""G38 editor.view main screen, tool mode, snap, camera and focus."""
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


root = Path(tempfile.mkdtemp(prefix="g38-editor-view-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g20-project", project)
    with V2Engine(exe=args.exe, project=project, token="g38") as engine:
        names = {tool["name"] for tool in engine.call("tools/list", {})["result"]["tools"]}
        check("tool count is at least 59", len(names) >= 59, len(names))
        check("editor.view is listed", "editor.view" in names, sorted(names))

        state = engine.tool("editor.view", {"action": "state"})["data"]
        check("state has main screen", isinstance(state.get("main_screen"), str) and bool(state["main_screen"]), str(state))
        check("state lists screens", any(item.get("key") == "3d" for item in state.get("screens", [])), str(state))
        check("state lists 2D", any(item.get("key") == "2d" for item in state.get("screens", [])), str(state))

        dry = engine.tool("editor.view", {"action": "main_screen", "name": "2D"}, dry_run=True)["data"]
        check("main_screen dry-run selects", dry.get("current") == "2D", str(dry))
        check("main_screen dry-run reports change", dry.get("changed") is True, str(dry))
        check("main_screen dry-run does not switch", engine.tool("editor.view", {"action": "state"})["data"].get("main_screen") != "2D", str(state))

        switched = engine.tool("editor.view", {"action": "main_screen", "name": "2D"})["data"]
        check("main_screen switches to 2D", switched.get("changed") is True and switched.get("current") == "2D", str(switched))
        state2d = engine.tool("editor.view", {"action": "state"})["data"]
        check("state reports 2D space", state2d.get("space") == "2d", str(state2d))

        mode2d = engine.tool("editor.view", {"action": "tool_mode", "name": "move"})["data"]
        check("2D tool mode applies", mode2d.get("applied") is True and mode2d.get("current") == "move", str(mode2d))
        check("2D tool mode reads back", engine.tool("editor.view", {"action": "state"})["data"].get("tool_mode_2d") == "move", str(state2d))

        back = engine.tool("editor.view", {"action": "main_screen", "name": "3D"})["data"]
        check("main_screen switches back to 3D", back.get("current") == "3D", str(back))
        state3d = engine.tool("editor.view", {"action": "state"})["data"]
        check("state reports 3D space", state3d.get("space") == "3d", str(state3d))
        check("state has 3D camera", isinstance(state3d.get("camera"), dict) and "distance" in state3d["camera"], str(state3d))

        mode3d = engine.tool("editor.view", {"action": "tool_mode", "name": "move"})["data"]
        check("3D tool mode applies", mode3d.get("applied") is True and mode3d.get("current") == "move", str(mode3d))
        check("3D tool mode reads back", engine.tool("editor.view", {"action": "state"})["data"].get("tool_mode_3d") == "move", str(state3d))

        snap = engine.tool(
            "editor.view",
            {"action": "snap", "enabled": True, "translate": 0.25, "rotate": 15.0, "scale": 0.1},
        )["data"]
        after = snap.get("after", {})
        check("snap enabled", after.get("enabled") is True, str(snap))
        check("snap translate", abs(float(after.get("translate", 0)) - 0.25) < 1e-5, str(snap))
        check("snap rotate", abs(float(after.get("rotate", 0)) - 15.0) < 1e-5, str(snap))

        before_camera = engine.tool("editor.view", {"action": "state"})["data"].get("camera", {})
        moved = engine.tool(
            "editor.view",
            {
                "action": "camera",
                "position": [1.0, 2.0, 3.0],
                "distance": 8.0,
                "y_rotation": 45.0,
            },
        )["data"]
        camera = moved.get("after", {})
        check("camera applies", moved.get("applied") is True, str(moved))
        check("camera position reads back", [round(float(v), 3) for v in camera.get("position", [])] == [1.0, 2.0, 3.0], str(moved))
        check("camera distance reads back", abs(float(camera.get("distance", 0)) - 8.0) < 1e-4, str(moved))
        check("camera rotation reads back", abs(float(camera.get("y_rotation", 0)) - 45.0) < 1e-4, str(moved))
        check("camera reports before", isinstance(moved.get("before"), dict), str(moved))

        bad = engine.call(
            "tools/call",
            {"name": "editor.view", "arguments": {"action": "camera", "viewport_index": 9}},
        )
        check("bad viewport index is rejected", bool(bad.get("result", {}).get("isError")), str(bad))
        bad_action = engine.call("tools/call", {"name": "editor.view", "arguments": {"action": "nope"}})
        check("bad action is rejected", bool(bad_action.get("result", {}).get("isError")), str(bad_action))

        focused = engine.tool("editor.view", {"action": "focus"})["data"]
        check("focus returns 3D camera", focused.get("space") == "3d" and isinstance(focused.get("camera"), dict), str(focused))
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G38_RESULT passed={passed} failed={failed}")
sys.exit(1 if failed else 0)
