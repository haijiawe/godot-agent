"""G57: rotate a selected Node3D around one editor gizmo axis with undo."""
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
    "dry_run_would_rotate",
    "dry_run_no_change",
    "rotate_x_accepted",
    "rotate_x_reports_angle",
    "rotate_x_matches_basis",
    "rotate_x_keeps_tool_mode",
    "rotate_x_bumps_scene_version",
    "undo_restores_rotation",
    "rotate_y_90",
    "rotate_y_90_basis",
    "undo_after_y",
    "rotate_z_minus_45",
    "rotate_z_minus_45_basis",
    "undo_after_z",
    "unknown_axis_rejected",
    "zero_angle_rejected",
    "too_large_angle_rejected",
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


def basis(engine: V2Engine) -> list[list[float]]:
    data = engine.tool("scene.query", {
        "root": "/root/Main/Box",
        "depth": 0,
        "include_properties": True,
    })["data"]
    nodes = data.get("nodes") or []
    props = (nodes[0].get("properties") or {}) if nodes else {}
    text = str(props.get("transform", ""))
    out = []
    for axis in ("X", "Y", "Z"):
        match = re.search(rf"{axis}: \(([^,]+), ([^,]+), ([^)]+)\)", text)
        out.append([float(match.group(i)) for i in (1, 2, 3)] if match else [0.0, 0.0, 0.0])
    return out


def scene_version(engine: V2Engine) -> int:
    return int(engine.tool("scene.query", {"root": "/root/Main", "depth": 1})["data"]["scene_version"])


def rotation_matrix(axis: int, degrees: float) -> list[list[float]]:
    radians = math.radians(degrees)
    c = math.cos(radians)
    s = math.sin(radians)
    if axis == 0:
        return [[1.0, 0.0, 0.0], [0.0, c, s], [0.0, -s, c]]
    if axis == 1:
        return [[c, 0.0, -s], [0.0, 1.0, 0.0], [s, 0.0, c]]
    return [[c, s, 0.0], [-s, c, 0.0], [0.0, 0.0, 1.0]]


def matches_rotation(actual: list[list[float]], axis: int, degrees: float) -> bool:
    expected = rotation_matrix(axis, degrees)
    return all(abs(actual[row][col] - expected[row][col]) <= 0.02
               for row in range(3) for col in range(3))


def is_identity(actual: list[list[float]]) -> bool:
    expected = [[1.0, 0.0, 0.0], [0.0, 1.0, 0.0], [0.0, 0.0, 1.0]]
    return all(abs(actual[row][col] - expected[row][col]) <= 0.02
               for row in range(3) for col in range(3))


root = Path(tempfile.mkdtemp(prefix="g57-rotate3d-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g50-project", project)
    with V2Engine(exe=args.exe, project=project, token="g57", headless=not args.headful) as engine:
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
        mode_before = str(view.get("tool_mode_3d") or "")

        before_basis = basis(engine)
        before_version = scene_version(engine)
        rotate_args = {"action": "rotate", "axis": "x", "rotation_degrees": 30}
        dry = engine.tool("editor.view", rotate_args, dry_run=True)["data"]
        check("dry run reports would_rotate", dry.get("would_rotate") is True, str(dry))
        check("dry run leaves basis and version",
              basis(engine) == before_basis and scene_version(engine) == before_version,
              f"basis={basis(engine)} version={scene_version(engine)}")

        rotated = engine.tool("editor.view", rotate_args)["data"]
        check("rotate accepted", rotated.get("rotated") is True, str(rotated))
        check("rotate reports a 30 degree X angle",
              abs(float(rotated.get("angle_delta", 0.0)) - 30.0) <= 0.01 and
              abs(float(rotated.get("rotation_after", [0, 0, 0])[0]) - 30.0) <= 0.01,
              str(rotated))
        check("rotate matches the 30 degree X basis",
              matches_rotation(basis(engine), 0, 30.0),
              f"basis={basis(engine)} data={rotated}")
        after_view = engine.tool("editor.view", {"action": "state"})["data"]
        check("rotate keeps the previous tool mode",
              after_view.get("tool_mode_3d") == mode_before,
              f"before={mode_before} after={after_view.get('tool_mode_3d')}")
        check("rotate bumps scene version", scene_version(engine) > before_version,
              f"{before_version} -> {scene_version(engine)}")

        undone = engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": False})["data"]
        check("undo restores the identity rotation", is_identity(basis(engine)),
              f"undo={undone} basis={basis(engine)}")

        rotated_y = engine.tool("editor.view", {"action": "rotate", "axis": "y", "rotation_degrees": 90})["data"]
        check("rotate moves Box 90 degrees around Y",
              rotated_y.get("rotated") is True and
              abs(float(rotated_y.get("angle_delta", 0.0)) - 90.0) <= 0.01,
              str(rotated_y))
        check("rotate matches the 90 degree Y basis",
              matches_rotation(basis(engine), 1, 90.0),
              f"basis={basis(engine)} data={rotated_y}")
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": False})
        check("undo restores after the Y rotation", is_identity(basis(engine)), f"basis={basis(engine)}")

        rotated_z = engine.tool("editor.view", {"action": "rotate", "axis": "z", "rotation_degrees": -45})["data"]
        check("rotate moves Box -45 degrees around Z",
              rotated_z.get("rotated") is True and
              abs(float(rotated_z.get("angle_delta", 0.0)) + 45.0) <= 0.01,
              str(rotated_z))
        check("rotate matches the -45 degree Z basis",
              matches_rotation(basis(engine), 2, -45.0),
              f"basis={basis(engine)} data={rotated_z}")
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": False})
        check("undo restores after the Z rotation", is_identity(basis(engine)), f"basis={basis(engine)}")

        rejected_axis = structured_error(engine, "editor.view", {"action": "rotate", "axis": "w"})
        check("unknown axis is rejected",
              rejected_axis.get("code") == "invalid_params" and
              (rejected_axis.get("data") or {}).get("param") == "axis", str(rejected_axis))

        rejected_zero = structured_error(engine, "editor.view", {
            "action": "rotate", "axis": "x", "rotation_degrees": 0.0,
        })
        check("zero rotation is rejected",
              rejected_zero.get("code") == "invalid_params" and
              (rejected_zero.get("data") or {}).get("param") == "rotation_degrees", str(rejected_zero))

        rejected_large = structured_error(engine, "editor.view", {
            "action": "rotate", "axis": "x", "rotation_degrees": 180.5,
        })
        check("rotation beyond 180 degrees is rejected",
              rejected_large.get("code") == "invalid_params" and
              (rejected_large.get("data") or {}).get("param") == "rotation_degrees", str(rejected_large))
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G57_RESULT passed={passed} failed={failed} total={len(CASES)}")
sys.exit(1 if failed else 0)
