"""G52: drag selected 2D editor nodes through normalized viewport gestures.

Runs a real headless (or --headful) editor, opens a CanvasItem scene, injects a
press/motion/release sequence into the 2D viewport surface, and verifies the
node actually moved, the move became an editor undo action, undo restored the
position, and dry runs never mutate the scene.
"""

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
CASES = (
    "tool_count_59",
    "scene_opened",
    "viewport_2d",
    "canvas_geometry",
    "click_selects_polygon",
    "dry_run_would_drag",
    "dry_run_no_change",
    "drag_accepted",
    "drag_selects_polygon",
    "drag_moves_polygon",
    "drag_bumps_scene_version",
    "undo_restores_position",
    "three_d_drag_accepted",
)


def check(name: str, condition: bool, detail: object = "") -> None:
    global passed, failed
    if condition:
        passed += 1
        print(f"PASS {name}")
    else:
        failed += 1
        print(f"FAIL {name} {detail}")


def geometry(engine: V2Engine) -> dict:
    return engine.tool("editor.view", {"action": "state"})["data"]


def position(engine: V2Engine) -> list:
    data = engine.tool(
        "scene.query",
        {
            "root": "/root/Main/Polygon",
            "depth": 0,
            "include_properties": True,
        },
    )["data"]
    nodes = data.get("nodes") or []
    props = (nodes[0].get("properties") or {}) if nodes else {}
    value = props.get("position", [0.0, 0.0])
    return [float(value[0]), float(value[1])]


def scene_version(engine: V2Engine) -> int:
    return int(engine.tool("scene.query", {"root": "/root/Main", "depth": 1})["data"]["scene_version"])


def normalized_for_world(engine: V2Engine, world: list) -> tuple:
    state = geometry(engine)
    origin = state.get("canvas_origin") or [0.0, 0.0]
    size = state.get("viewport_size") or [1.0, 1.0]
    return (
        (float(origin[0]) + float(world[0])) / float(size[0]),
        (float(origin[1]) + float(world[1])) / float(size[1]),
    )


root = Path(tempfile.mkdtemp(prefix="g52-drag-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g49-project", project)
    with V2Engine(
        exe=args.exe,
        project=project,
        token="g52",
        headless=not args.headful and not (sys.platform.startswith("linux") and os.environ.get("DISPLAY")),
    ) as engine:
        names = {item["name"] for item in engine.call("tools/list", {})["result"]["tools"]}
        check("tool count stays at least 59", len(names) >= 59, len(names))

        opened = engine.tool("scene.open", {"path": "res://g49_scene.tscn"})["data"]
        check("scene opened", str(opened.get("path", "")).endswith("g49_scene.tscn"), str(opened))
        switched = engine.tool("editor.view", {"action": "main_screen", "name": "2D"})["data"]
        check("2D main screen active", switched.get("current") == "2D", str(switched))
        engine.tool("editor.selection", {"paths": ["/root/Main/Polygon"]})
        engine.tool("editor.view", {"action": "focus"})
        engine.tool("editor.selection", {"clear": True})

        state = geometry(engine)
        check(
            "2D viewport geometry is reported",
            len(state.get("viewport_size") or []) == 2 and len(state.get("canvas_origin") or []) == 2,
            str(state),
        )

        click_x, click_y = normalized_for_world(engine, [0, 0])
        clicked = engine.tool(
            "editor.view",
            {
                "action": "click",
                "space": "2d",
                "x": click_x,
                "y": click_y,
            },
        )["data"]
        check("click selects Polygon", "/root/Main/Polygon" in (clicked.get("selected") or []), str(clicked))

        before = position(engine)
        before_version = scene_version(engine)
        drag_state = geometry(engine)
        drag_x, drag_y = normalized_for_world(engine, [0, 0])
        drag_args = {
            "action": "drag",
            "space": "2d",
            "x": drag_x,
            "y": drag_y,
            "x2": drag_x + 120.0 / float(drag_state["viewport_size"][0]),
            "y2": drag_y,
        }
        dry = engine.tool("editor.view", drag_args, dry_run=True)["data"]
        check("dry run reports would_drag", dry.get("would_drag") is True, str(dry))
        check(
            "dry run leaves position and version",
            position(engine) == before and scene_version(engine) == before_version,
            f"pos={position(engine)} version={scene_version(engine)}",
        )

        dragged = engine.tool("editor.view", drag_args)["data"]
        check("drag reports dragged", dragged.get("dragged") is True, str(dragged))
        check("drag keeps Polygon selected", "/root/Main/Polygon" in (dragged.get("selected") or []), str(dragged))
        after = position(engine)
        check(
            "drag moves Polygon 120px horizontally",
            abs(after[0] - before[0] - 120.0) <= 4.0 and abs(after[1] - before[1]) <= 1.0,
            f"before={before} after={after} data={dragged}",
        )
        check(
            "drag bumps scene version",
            scene_version(engine) > before_version,
            f"{before_version} -> {scene_version(engine)}",
        )

        undone = engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": False})["data"]
        restored = position(engine)
        check(
            "undo restores the dragged position",
            abs(restored[0] - before[0]) <= 1.0 and abs(restored[1] - before[1]) <= 1.0,
            f"undo={undone} restored={restored}",
        )

        three_d = engine.tool(
            "editor.view",
            {
                "action": "drag",
                "space": "3d",
                "viewport_index": 0,
                "x": 0.25,
                "y": 0.25,
                "x2": 0.75,
                "y2": 0.75,
            },
        )["data"]
        check(
            "3D drag is accepted",
            three_d.get("dragged") is True
            and three_d.get("space") == "3d"
            and "/root/Main/Polygon" in (three_d.get("selected_before") or []),
            str(three_d),
        )
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G52_RESULT passed={passed} failed={failed} total={len(CASES)}")
sys.exit(1 if failed else 0)
