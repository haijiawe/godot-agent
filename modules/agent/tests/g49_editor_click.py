"""G49 editor.view 2D click selection."""

from __future__ import annotations

import argparse
import os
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


root = Path(tempfile.mkdtemp(prefix="g49-click-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g49-project", project)
    with V2Engine(
        exe=args.exe,
        project=project,
        token="g49",
        headless=not args.headful and not (sys.platform.startswith("linux") and os.environ.get("DISPLAY")),
    ) as engine:
        names = {tool["name"] for tool in engine.call("tools/list", {})["result"]["tools"]}
        check("tool count is at least 59", len(names) >= 59, len(names))

        opened = engine.tool("scene.open", {"path": "res://g49_scene.tscn"})["data"]
        check("scene opens", opened.get("path") == "res://g49_scene.tscn", str(opened))
        switched = engine.tool("editor.view", {"action": "main_screen", "name": "2D"})["data"]
        check("2D main screen active", switched.get("current") == "2D", str(switched))

        selected = engine.tool("editor.selection", {"paths": ["/root/Main/Polygon"]})["data"]
        check("polygon selected", selected.get("count") == 1, str(selected))
        focused = engine.tool("editor.view", {"action": "focus"})["data"]
        check("focus keeps 2D", focused.get("space") == "2d", str(focused))
        engine.tool("editor.selection", {"clear": True})

        state = engine.tool("editor.view", {"action": "state"})["data"]
        origin = state.get("canvas_origin", [0, 0])
        size = state.get("viewport_size", [0, 0])
        check(
            "canvas geometry is reported",
            len(origin) == 2 and len(size) == 2 and size[0] > 0 and size[1] > 0,
            str(state),
        )
        target_x = origin[0] / size[0] if size[0] else 0.5
        target_y = origin[1] / size[1] if size[1] else 0.5

        dry = engine.tool(
            "editor.view", {"action": "click", "space": "2d", "x": target_x, "y": target_y}, dry_run=True
        )["data"]
        check("click dry-run plans", dry.get("would_click") is True, str(dry))
        dry_normalized = dry.get("normalized", [])
        check(
            "click dry-run point is normalized",
            len(dry_normalized) == 2
            and abs(dry_normalized[0] - target_x) < 1e-9
            and abs(dry_normalized[1] - target_y) < 1e-9,
            str(dry),
        )

        clicked = engine.tool("editor.view", {"action": "click", "space": "2d", "x": target_x, "y": target_y})["data"]
        paths = clicked.get("selected", [])
        check("click accepted", clicked.get("clicked") is True, str(clicked))
        world = clicked.get("world_point", [0, 0])
        check("click maps to the scene origin", abs(world[0]) <= 1 and abs(world[1]) <= 1, str(clicked))
        check("click selects the polygon", "/root/Main/Polygon" in paths, str(clicked))
        check(
            "click reports selection count",
            clicked.get("selection_count") == len(paths) and len(paths) >= 1,
            str(clicked),
        )

        empty = engine.tool("editor.view", {"action": "click", "space": "2d", "x": 0.9, "y": 0.9})["data"]
        check("click on empty canvas clears selection", empty.get("selection_count") == 0, str(empty))

        bad_range = engine.call(
            "tools/call",
            {"name": "editor.view", "arguments": {"action": "click", "space": "2d", "x": 1.5}},
        )
        range_code = bad_range.get("result", {}).get("structuredContent", {}).get("code")
        check("out-of-range click is rejected", range_code == "invalid_params", str(bad_range))

        bad = engine.call(
            "tools/call",
            {"name": "editor.view", "arguments": {"action": "click", "space": "world"}},
        )
        structured = bad.get("result", {}).get("structuredContent", {})
        check("unknown click space is rejected", structured.get("code") == "unsupported", str(structured))
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G49_RESULT passed={passed} failed={failed}")
sys.exit(1 if failed else 0)
