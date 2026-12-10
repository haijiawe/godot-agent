"""G58: translate and scale a selected Node3D on an editor gizmo plane."""
from __future__ import annotations

import argparse
import math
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
    "dry_run_xy_translate",
    "dry_run_xy_no_change",
    "translate_xy",
    "translate_xy_bumps_version",
    "undo_after_xy_translate",
    "translate_xz",
    "undo_after_xz_translate",
    "translate_yz",
    "undo_after_yz_translate",
    "dry_run_xy_scale",
    "dry_run_xy_scale_no_change",
    "scale_xy",
    "scale_xy_bumps_version",
    "undo_after_xy_scale",
    "scale_xz",
    "undo_after_xz_scale",
    "scale_yz",
    "undo_after_yz_scale",
    "invalid_plane_axis",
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


def transform(engine: V2Engine) -> tuple[list[list[float]], list[float]]:
    data = engine.tool("scene.query", {
        "root": "/root/Main/Box",
        "depth": 0,
        "include_properties": True,
    })["data"]
    nodes = data.get("nodes") or []
    props = (nodes[0].get("properties") or {}) if nodes else {}
    text = str(props.get("transform", ""))
    basis = []
    for axis in ("X", "Y", "Z"):
        match = re.search(rf"{axis}: \(([^,]+), ([^,]+), ([^)]+)\)", text)
        basis.append([float(match.group(i)) for i in (1, 2, 3)] if match else [0.0, 0.0, 0.0])
    origin_match = re.search(r"O: \(([^,]+), ([^,]+), ([^)]+)\)", text)
    origin = [float(origin_match.group(i)) for i in (1, 2, 3)] if origin_match else [0.0, 0.0, 0.0]
    return basis, origin


def is_identity(basis: list[list[float]], origin: list[float]) -> bool:
    expected = [[1.0, 0.0, 0.0], [0.0, 1.0, 0.0], [0.0, 0.0, 1.0]]
    return (all(abs(basis[row][col] - expected[row][col]) <= 0.02
                for row in range(3) for col in range(3)) and
            all(abs(value) <= 0.02 for value in origin))


def scene_version(engine: V2Engine) -> int:
    return int(engine.tool("scene.query", {"root": "/root/Main", "depth": 1})["data"]["scene_version"])


def plane_delta(axis: str, distance: float) -> list[float]:
    component = distance / math.sqrt(2.0)
    return [component if letter in axis else 0.0 for letter in "xyz"]


def plane_scale(axis: str, factor: float) -> list[float]:
    return [factor if letter in axis else 1.0 for letter in "xyz"]


def near(actual: list[float], expected: list[float], tolerance: float = 0.01) -> bool:
    return all(abs(actual[i] - expected[i]) <= tolerance for i in range(len(expected)))


root = Path(tempfile.mkdtemp(prefix="g58-plane3d-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g50-project", project)
    with V2Engine(exe=args.exe, project=project, token="g58", headless=not args.headful) as engine:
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

        before_basis, before_origin = transform(engine)
        version = scene_version(engine)
        translate_args = {"action": "translate", "axis": "xy", "translate_distance": 1.0}
        dry = engine.tool("editor.view", translate_args, dry_run=True)["data"]
        check("dry run reports plane would_translate", dry.get("would_translate") is True and dry.get("plane") is True, str(dry))
        check("dry run leaves transform and version",
              transform(engine) == (before_basis, before_origin) and scene_version(engine) == version,
              f"transform={transform(engine)} version={scene_version(engine)}")

        moved = engine.tool("editor.view", translate_args)["data"]
        basis_after, origin_after = transform(engine)
        check("translate moves Box on the XY plane",
              moved.get("direct") is True and
              near(moved.get("delta", [0, 0, 0]), plane_delta("xy", 1.0)) and
              near(origin_after, plane_delta("xy", 1.0)),
              f"data={moved} origin={origin_after}")
        check("plane translate bumps scene version", scene_version(engine) > version,
              f"{version} -> {scene_version(engine)}")
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": False})
        check("undo restores after XY translate",
              is_identity(*transform(engine)), f"transform={transform(engine)}")

        for axis_name in ("xz", "yz"):
            result = engine.tool("editor.view", {
                "action": "translate", "axis": axis_name, "translate_distance": 1.0,
            })["data"]
            _, origin = transform(engine)
            check(f"translate moves Box on the {axis_name.upper()} plane",
                  result.get("translated") is True and
                  near(result.get("delta", [0, 0, 0]), plane_delta(axis_name, 1.0)) and
                  near(origin, plane_delta(axis_name, 1.0)),
                  f"axis={axis_name} data={result} origin={origin}")
            engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": False})
            check(f"undo restores after {axis_name.upper()} translate",
                  is_identity(*transform(engine)), f"axis={axis_name} transform={transform(engine)}")

        before_basis, before_origin = transform(engine)
        version = scene_version(engine)
        scale_args = {"action": "scale", "axis": "xy", "scale_factor": 1.5}
        scale_dry = engine.tool("editor.view", scale_args, dry_run=True)["data"]
        check("dry run reports plane would_scale", scale_dry.get("would_scale") is True and scale_dry.get("plane") is True, str(scale_dry))
        check("dry run leaves plane scale and version",
              transform(engine) == (before_basis, before_origin) and scene_version(engine) == version,
              f"transform={transform(engine)} version={scene_version(engine)}")

        scaled = engine.tool("editor.view", scale_args)["data"]
        basis_after, _ = transform(engine)
        check("scale multiplies the XY axes",
              scaled.get("direct") is True and
              near(scaled.get("scale_after", [1, 1, 1]), plane_scale("xy", 1.5)) and
              near([basis_after[i][i] for i in range(3)], plane_scale("xy", 1.5)),
              f"data={scaled} basis={basis_after}")
        check("plane scale bumps scene version", scene_version(engine) > version,
              f"{version} -> {scene_version(engine)}")
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": False})
        check("undo restores after XY scale", is_identity(*transform(engine)),
              f"transform={transform(engine)}")

        for axis_name in ("xz", "yz"):
            result = engine.tool("editor.view", {
                "action": "scale", "axis": axis_name, "scale_factor": 1.5,
            })["data"]
            basis, _ = transform(engine)
            check(f"scale multiplies the {axis_name.upper()} axes",
                  result.get("scaled") is True and
                  near(result.get("scale_after", [1, 1, 1]), plane_scale(axis_name, 1.5)) and
                  near([basis[i][i] for i in range(3)], plane_scale(axis_name, 1.5)),
                  f"axis={axis_name} data={result} basis={basis}")
            engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": False})
            check(f"undo restores after {axis_name.upper()} scale",
                  is_identity(*transform(engine)), f"axis={axis_name} transform={transform(engine)}")

        rejected = structured_error(engine, "editor.view", {
            "action": "translate", "axis": "xx", "translate_distance": 1.0,
        })
        check("invalid plane axis is rejected",
              rejected.get("code") == "invalid_params" and
              (rejected.get("data") or {}).get("param") == "axis", str(rejected))
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G58_RESULT passed={passed} failed={failed} total={len(CASES)}")
sys.exit(1 if failed else 0)
