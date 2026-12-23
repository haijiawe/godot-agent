"""G51 editor.view 2D/3D box selection."""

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


def check(name: str, condition: bool, detail: str = "") -> None:
    global passed, failed
    if condition:
        passed += 1
        print(f"PASS {name}")
    else:
        failed += 1
        print(f"FAIL {name} {detail}")


root = Path(tempfile.mkdtemp(prefix="g51-box-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g49-project", project)
    shutil.copy(REPO / "tests" / "fixtures" / "g50-project" / "g50_scene.tscn", project)
    with V2Engine(exe=args.exe, project=project, token="g51", headless=not args.headful) as engine:
        names = {tool["name"] for tool in engine.call("tools/list", {})["result"]["tools"]}
        check("tool count is at least 59", len(names) >= 59, len(names))

        opened = engine.tool("scene.open", {"path": "res://g49_scene.tscn"})["data"]
        check("2D scene opens", opened.get("path") == "res://g49_scene.tscn", str(opened))
        switched = engine.tool("editor.view", {"action": "main_screen", "name": "2D"})["data"]
        check("2D main screen active", switched.get("current") == "2D", str(switched))
        # A headless window is tiny; zoom out so a full-viewport selection box
        # actually contains the whole polygon.
        engine.tool("editor.view", {"action": "zoom", "space": "2d", "steps": -8})
        engine.tool("editor.selection", {"clear": True})

        dry = engine.tool(
            "editor.view",
            {"action": "select_box", "space": "2d", "x": 0.0, "y": 0.0, "x2": 1.0, "y2": 1.0},
            dry_run=True,
        )["data"]
        check("2D box dry-run plans", dry.get("would_select") is True, str(dry))
        check(
            "2D box reports world corners",
            len(dry.get("world_from", [])) == 2 and len(dry.get("world_to", [])) == 2,
            str(dry),
        )

        boxed = engine.tool(
            "editor.view",
            {"action": "select_box", "space": "2d", "x": 0.0, "y": 0.0, "x2": 1.0, "y2": 1.0},
        )["data"]
        paths = boxed.get("selected", [])
        check("2D box accepted", boxed.get("box_selected") is True, str(boxed))
        check("2D box selects the polygon", "/root/Main/Polygon" in paths, str(boxed))
        check(
            "2D box reports selection count", boxed.get("selection_count") == len(paths) and len(paths) >= 1, str(boxed)
        )

        bad_order = engine.call(
            "tools/call",
            {"name": "editor.view", "arguments": {"action": "select_box", "space": "2d", "x": 0.8, "x2": 0.2}},
        )
        order_code = bad_order.get("result", {}).get("structuredContent", {}).get("code")
        check("reversed 2D box is rejected", order_code == "invalid_params", str(bad_order))

        opened3d = engine.tool("scene.open", {"path": "res://g50_scene.tscn"})["data"]
        check("3D scene opens", opened3d.get("path") == "res://g50_scene.tscn", str(opened3d))
        switched3d = engine.tool("editor.view", {"action": "main_screen", "name": "3D"})["data"]
        check("3D main screen active", switched3d.get("current") == "3D", str(switched3d))

        dry3d = engine.tool(
            "editor.view",
            {"action": "select_box", "space": "3d", "x": 0.1, "y": 0.1, "x2": 0.9, "y2": 0.9},
            dry_run=True,
        )["data"]
        check("3D box dry-run plans", dry3d.get("would_select") is True, str(dry3d))
        check("3D box reports viewport", dry3d.get("viewport_index") == 0, str(dry3d))

        boxed3d = engine.tool(
            "editor.view",
            {"action": "select_box", "space": "3d", "x": 0.1, "y": 0.1, "x2": 0.9, "y2": 0.9},
        )["data"]
        paths3d = boxed3d.get("selected", [])
        check("3D box accepted", boxed3d.get("box_selected") is True, str(boxed3d))
        check("3D box selects the box", "/root/Main/Box" in paths3d, str(boxed3d))

        bad_space = engine.call(
            "tools/call",
            {"name": "editor.view", "arguments": {"action": "select_box", "space": "world"}},
        )
        space_code = bad_space.get("result", {}).get("structuredContent", {}).get("code")
        check("unknown box space is rejected", space_code == "unsupported", str(bad_space))
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G51_RESULT passed={passed} failed={failed}")
sys.exit(1 if failed else 0)
