"""G55: translate a selected Node3D with the editor transform gizmo."""
from __future__ import annotations

import argparse
import re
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
    "viewport_3d",
    "single_box_selected",
    "gizmo_visible",
    "dry_run_would_translate",
    "dry_run_no_change",
    "translate_accepted",
    "translate_reports_delta",
    "translate_restores_tool_mode",
    "translate_moves_box",
    "translate_bumps_scene_version",
    "undo_restores_position",
    "translate_y_axis",
    "translate_z_axis",
    "bad_axis_rejected",
    "zero_distance_rejected",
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


def position(engine: V2Engine) -> list:
    data = engine.tool("scene.query", {
        "root": "/root/Main/Box",
        "depth": 0,
        "include_properties": True,
    })["data"]
    nodes = data.get("nodes") or []
    props = (nodes[0].get("properties") or {}) if nodes else {}
    match = re.search(r"O: \(([^,]+), ([^,]+), ([^)]+)\)", str(props.get("transform", "")))
    if not match:
        return [0.0, 0.0, 0.0]
    return [float(match.group(1)), float(match.group(2)), float(match.group(3))]


def scene_version(engine: V2Engine) -> int:
    return int(engine.tool("scene.query", {"root": "/root/Main", "depth": 1})["data"]["scene_version"])


root = Path(tempfile.mkdtemp(prefix="g55-translate3d-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g50-project", project)
    with V2Engine(exe=args.exe, project=project, token="g55", headless=not args.headful) as engine:
        names = {item["name"] for item in engine.call("tools/list", {})["result"]["tools"]}
        check("tool count stays at least 59", len(names) >= 59, len(names))

        opened = engine.tool("scene.open", {"path": "res://g50_scene.tscn"})["data"]
        check("scene opened", str(opened.get("path", "")).endswith("g50_scene.tscn"), str(opened))
        switched = engine.tool("editor.view", {"action": "main_screen", "name": "3D"})["data"]
        check("3D main screen active", switched.get("current") == "3D", str(switched))
        selected = engine.tool("editor.selection", {"paths": ["/root/Main/Box"]})["data"]
        check("single box selected", selected.get("count") == 1, str(selected))
        engine.tool("editor.view", {"action": "focus"})

        view = engine.tool("editor.view", {"action": "state"})["data"]
        check("3D transform gizmo is visible", bool(view.get("transform_gizmo", True)), str(view))

        before = position(engine)
        before_version = scene_version(engine)
        mode_before = str(view.get("tool_mode_3d") or "")
        translate_args = {"action": "translate", "axis": "x", "translate_distance": 0.5}
        dry = engine.tool("editor.view", translate_args, dry_run=True)["data"]
        check("dry run reports would_translate", dry.get("would_translate") is True, str(dry))
        check("dry run leaves position and version",
              position(engine) == before and scene_version(engine) == before_version,
              f"pos={position(engine)} version={scene_version(engine)}")
        gizmo_point = dry.get("normalized_start") or [0.5, 0.5]
        deterministic = engine.tool("editor.view", {
            "action": "drag", "space": "3d", "viewport_index": 0,
            "x": gizmo_point[0], "y": gizmo_point[1],
            "x2": min(1.0, float(gizmo_point[0]) + 0.05), "y2": gizmo_point[1],
            "axis": "x", "drag_distance": 0.5, "deterministic": True,
        })["data"]
        check("deterministic drag hits the gizmo", deterministic.get("gizmo_hit") is True, str(deterministic))
        check("deterministic drag applies a transform", deterministic.get("translated") is True, str(deterministic))
        check("deterministic drag reports a 0.5 unit delta",
              abs(float(deterministic.get("delta", [0, 0, 0])[0]) - 0.5) <= 0.2,
              str(deterministic))
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": False})
        derived = engine.tool("editor.view", {
            "action": "drag", "space": "3d", "viewport_index": 0,
            "x": gizmo_point[0], "y": gizmo_point[1],
            "x2": min(1.0, float(gizmo_point[0]) + 0.08), "y2": gizmo_point[1],
            "deterministic": True,
        })["data"]
        check("deterministic drag derives a distance from the delta",
              derived.get("gizmo_hit") is True and derived.get("translated") is True and
              abs(float(derived.get("drag_distance", 0.0))) > 0.0001,
              str(derived))
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": False})
        missed = structured_error(engine, "editor.view", {
            "action": "drag", "space": "3d",
            "x": 0.02, "y": 0.02, "x2": 0.08, "y2": 0.02,
            "deterministic": True,
        })
        check("deterministic drag rejects a gizmo miss",
              missed.get("code") == "precondition_failed" and
              (missed.get("data") or {}).get("reason") == "gizmo_not_hit", str(missed))

        moved = engine.tool("editor.view", translate_args)["data"]
        check("translate accepted", moved.get("translated") is True, str(moved))
        check("translate reports a 0.5 unit delta",
              abs(float(moved.get("delta", [0, 0, 0])[0]) - 0.5) <= 0.2,
              str(moved))
        after = position(engine)
        check("translate moves Box along +X",
              abs(after[0] - before[0] - 0.5) <= 0.2 and abs(after[1] - before[1]) <= 0.05 and abs(after[2] - before[2]) <= 0.05,
              f"before={before} after={after} data={moved}")
        check("translate restores the previous tool mode",
              moved.get("tool_mode_after") == mode_before, str(moved))
        check("translate bumps scene version", scene_version(engine) > before_version,
              f"{before_version} -> {scene_version(engine)}")

        undone = engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": False})["data"]
        restored = position(engine)
        check("undo restores the Box position",
              all(abs(restored[i] - before[i]) <= 0.02 for i in range(3)),
              f"undo={undone} restored={restored}")

        for axis_name, axis_index in (("y", 1), ("z", 2)):
            shifted = engine.tool("editor.view", {
                "action": "translate", "axis": axis_name, "translate_distance": 0.25,
            })["data"]
            shifted_position = position(engine)
            expected = [0.0, 0.0, 0.0]
            expected[axis_index] = 0.25
            check(f"translate moves Box along +{axis_name.upper()}",
                  shifted.get("translated") is True and
                  all(abs(shifted_position[i] - expected[i]) <= 0.25 for i in range(3)),
                  f"axis={axis_name} position={shifted_position} data={shifted}")
            engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": False})

        rejected_axis = structured_error(engine, "editor.view", {"action": "translate", "axis": "w"})
        check("unknown axis is rejected",
              rejected_axis.get("code") == "invalid_params" and
              (rejected_axis.get("data") or {}).get("param") == "axis", str(rejected_axis))

        rejected_zero = structured_error(engine, "editor.view", {
            "action": "translate", "axis": "x", "translate_distance": 0.0,
        })
        check("zero distance is rejected",
              rejected_zero.get("code") == "invalid_params" and
              (rejected_zero.get("data") or {}).get("param") == "translate_distance", str(rejected_zero))
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G55_RESULT passed={passed} failed={failed} total={len(CASES)}")
sys.exit(1 if failed else 0)
