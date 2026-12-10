"""G50 editor.view 3D click selection."""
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


root = Path(tempfile.mkdtemp(prefix="g50-click3d-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g50-project", project)
    with V2Engine(exe=args.exe, project=project, token="g50", headless=not args.headful) as engine:
        names = {tool["name"] for tool in engine.call("tools/list", {})["result"]["tools"]}
        check("tool count is at least 59", len(names) >= 59, len(names))

        opened = engine.tool("scene.open", {"path": "res://g50_scene.tscn"})["data"]
        check("scene opens", opened.get("path") == "res://g50_scene.tscn", str(opened))
        switched = engine.tool("editor.view", {"action": "main_screen", "name": "3D"})["data"]
        check("3D main screen active", switched.get("current") == "3D", str(switched))

        selected = engine.tool("editor.selection", {"paths": ["/root/Main/Box"]})["data"]
        check("box selected", selected.get("count") == 1, str(selected))
        focused = engine.tool("editor.view", {"action": "focus"})["data"]
        check("focus keeps 3D", focused.get("space") == "3d", str(focused))
        engine.tool("editor.selection", {"clear": True})

        dry = engine.tool("editor.view", {"action": "click", "space": "3d", "x": 0.5, "y": 0.5}, dry_run=True)["data"]
        check("3D click dry-run plans", dry.get("would_click") is True, str(dry))
        check("3D click dry-run is 3D", dry.get("space") == "3d", str(dry))

        clicked = engine.tool("editor.view", {"action": "click", "space": "3d", "x": 0.5, "y": 0.5})["data"]
        paths = clicked.get("selected", [])
        check("3D click accepted", clicked.get("clicked") is True, str(clicked))
        check("3D click selects the box", "/root/Main/Box" in paths, str(clicked))
        check("3D click reports selection count", clicked.get("selection_count") == len(paths) and len(paths) >= 1, str(clicked))

        bad_range = engine.call(
            "tools/call",
            {"name": "editor.view", "arguments": {"action": "click", "space": "3d", "x": -0.1}},
        )
        range_code = bad_range.get("result", {}).get("structuredContent", {}).get("code")
        check("out-of-range 3D click is rejected", range_code == "invalid_params", str(bad_range))
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G50_RESULT passed={passed} failed={failed}")
sys.exit(1 if failed else 0)
