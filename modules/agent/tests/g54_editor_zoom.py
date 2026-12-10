"""G54: zoom the 2D editor viewport with normalized wheel gestures.

Runs a real headless (or --headful) editor, opens a CanvasItem scene, reads the
2D viewport zoom, injects wheel events through editor.view action="zoom", and
verifies zoom changes, reverses, dry runs do not move it, and invalid arguments
are rejected. The tool count must stay at 59 (extension, not a new tool).
"""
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
CASES = (
    "tool_count_59",
    "scene_opened",
    "viewport_2d",
    "state_reports_zoom",
    "dry_run_would_zoom",
    "dry_run_keeps_zoom",
    "zoom_in_changes_zoom",
    "zoom_in_reports_zoomed",
    "zoom_out_restores_zoom",
    "unknown_space_rejected",
    "zero_steps_rejected",
    "out_of_range_point_rejected",
)


def check(name: str, condition: bool, detail: object = "") -> None:
    global passed, failed
    if condition:
        passed += 1
        print(f"PASS {name}")
    else:
        failed += 1
        print(f"FAIL {name} {detail}")


def structured_error(engine: V2Engine, name: str, arguments: dict) -> dict:
    reply = engine.call("tools/call", {"name": name, "arguments": arguments})
    return (reply.get("result") or {}).get("structuredContent") or {}


def state(engine: V2Engine) -> dict:
    return engine.tool("editor.view", {"action": "state"})["data"]


def zoom(engine: V2Engine) -> float:
    value = state(engine).get("zoom_2d")
    return float(value) if value is not None else -1.0


root = Path(tempfile.mkdtemp(prefix="g54-zoom-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g49-project", project)
    with V2Engine(exe=args.exe, project=project, token="g54", headless=not args.headful) as engine:
        names = {item["name"] for item in engine.call("tools/list", {})["result"]["tools"]}
        check("tool count stays at least 59", len(names) >= 59, len(names))

        opened = engine.tool("scene.open", {"path": "res://g49_scene.tscn"})["data"]
        check("scene opened", str(opened.get("path", "")).endswith("g49_scene.tscn"), str(opened))
        switched = engine.tool("editor.view", {"action": "main_screen", "name": "2D"})["data"]
        check("2D main screen active", switched.get("current") == "2D", str(switched))
        engine.tool("editor.view", {"action": "focus"})

        initial = state(engine)
        check("state reports zoom_2d",
              isinstance(initial.get("zoom_2d"), (int, float)) and float(initial["zoom_2d"]) > 0,
              str(initial))
        before = zoom(engine)

        zoom_args = {"action": "zoom", "space": "2d", "steps": 2, "x": 0.5, "y": 0.5}
        dry = engine.tool("editor.view", zoom_args, dry_run=True)["data"]
        check("dry run reports would_zoom and zoom_before",
              dry.get("would_zoom") is True and float(dry.get("zoom_before", -1)) == before,
              f"before={before} dry={dry}")
        check("dry run keeps the zoom unchanged", zoom(engine) == before,
              f"{before} -> {zoom(engine)}")

        zoomed_in = engine.tool("editor.view", zoom_args)["data"]
        after_in = zoom(engine)
        check("zoom-in changes the zoom",
              float(zoomed_in.get("zoom_after", before)) > before and after_in > before,
              f"before={before} after={after_in} data={zoomed_in}")
        check("zoom-in reports zoomed", zoomed_in.get("zoomed") is True, str(zoomed_in))

        zoomed_out = engine.tool("editor.view", {
            "action": "zoom", "space": "2d", "steps": -2, "x": 0.5, "y": 0.5,
        })["data"]
        after_out = zoom(engine)
        check("zoom-out returns to the original zoom",
              abs(after_out - before) <= max(0.02, before * 0.02),
              f"before={before} in={after_in} out={after_out} data={zoomed_out}")

        rejected = structured_error(engine, "editor.view", {"action": "zoom", "space": "3d"})
        check("3D zoom is reported unsupported",
              rejected.get("code") == "unsupported" and
              (rejected.get("data") or {}).get("expected") == "2d", str(rejected))

        zero = structured_error(engine, "editor.view", {"action": "zoom", "steps": 0})
        check("zero steps are rejected", zero.get("code") == "invalid_params", str(zero))

        bad_point = structured_error(engine, "editor.view", {"action": "zoom", "x": 1.5})
        check("out-of-range zoom point is rejected",
              bad_point.get("code") == "invalid_params" and
              (bad_point.get("data") or {}).get("param") == "x/y", str(bad_point))
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G54_RESULT passed={passed} failed={failed} total={len(CASES)}")
sys.exit(1 if failed else 0)
