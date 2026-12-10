"""G56: scale a selected Node3D along one axis with the editor transform gizmo."""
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
    "dry_run_would_scale",
    "dry_run_no_change",
    "scale_x_accepted",
    "scale_x_reports_factor",
    "scale_x_changes_basis",
    "scale_restores_tool_mode",
    "scale_bumps_scene_version",
    "undo_restores_scale",
    "scale_y_axis",
    "scale_y_changes_basis",
    "scale_z_axis",
    "scale_z_changes_basis",
    "bad_axis_rejected",
    "unit_factor_rejected",
    "zero_factor_rejected",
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


def basis_length(engine: V2Engine, axis: int) -> float:
    return math.sqrt(sum(component * component for component in basis(engine)[axis]))


def scene_version(engine: V2Engine) -> int:
    return int(engine.tool("scene.query", {"root": "/root/Main", "depth": 1})["data"]["scene_version"])


root = Path(tempfile.mkdtemp(prefix="g56-scale3d-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g50-project", project)
    with V2Engine(exe=args.exe, project=project, token="g56", headless=not args.headful) as engine:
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

        before_basis = basis(engine)
        before_version = scene_version(engine)
        mode_before = str(view.get("tool_mode_3d") or "")
        scale_args = {"action": "scale", "axis": "x", "scale_factor": 1.5}
        dry = engine.tool("editor.view", scale_args, dry_run=True)["data"]
        check("dry run reports would_scale", dry.get("would_scale") is True, str(dry))
        check("dry run leaves basis and version",
              basis(engine) == before_basis and scene_version(engine) == before_version,
              f"basis={basis(engine)} version={scene_version(engine)}")

        scaled = engine.tool("editor.view", scale_args)["data"]
        check("scale accepted", scaled.get("scaled") is True, str(scaled))
        check("scale reports a 1.5 X factor",
              abs(float(scaled.get("scale_after", [0, 0, 0])[0]) - 1.5) <= 0.02,
              str(scaled))
        check("scale changes the Box X basis length",
              abs(basis_length(engine, 0) - 1.5) <= 0.02 and
              abs(basis_length(engine, 1) - 1.0) <= 0.02 and
              abs(basis_length(engine, 2) - 1.0) <= 0.02,
              f"basis={basis(engine)} data={scaled}")
        check("scale restores the previous tool mode",
              scaled.get("tool_mode_after") == mode_before, str(scaled))
        check("scale bumps scene version", scene_version(engine) > before_version,
              f"{before_version} -> {scene_version(engine)}")

        undone = engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": False})["data"]
        check("undo restores the Box scale",
              all(abs(basis_length(engine, i) - 1.0) <= 0.02 for i in range(3)),
              f"undo={undone} basis={basis(engine)}")

        for axis_name, axis_index, factor in (("y", 1, 2.0), ("z", 2, 0.5)):
            shifted = engine.tool("editor.view", {
                "action": "scale", "axis": axis_name, "scale_factor": factor,
            })["data"]
            lengths = [basis_length(engine, i) for i in range(3)]
            expected = [1.0, 1.0, 1.0]
            expected[axis_index] = factor
            check(f"scale moves Box along {axis_name.upper()}",
                  shifted.get("scaled") is True and
                  all(abs(lengths[i] - expected[i]) <= 0.02 for i in range(3)),
                  f"axis={axis_name} lengths={lengths} data={shifted}")
            check(f"scale changes the Box {axis_name.upper()} basis length",
                  abs(lengths[axis_index] - factor) <= 0.02,
                  f"axis={axis_name} lengths={lengths}")
            engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": False})

        rejected_axis = structured_error(engine, "editor.view", {"action": "scale", "axis": "w"})
        check("unknown axis is rejected",
              rejected_axis.get("code") == "invalid_params" and
              (rejected_axis.get("data") or {}).get("param") == "axis", str(rejected_axis))

        rejected_unit = structured_error(engine, "editor.view", {
            "action": "scale", "axis": "x", "scale_factor": 1.0,
        })
        check("unit scale factor is rejected",
              rejected_unit.get("code") == "invalid_params" and
              (rejected_unit.get("data") or {}).get("param") == "scale_factor", str(rejected_unit))

        rejected_zero = structured_error(engine, "editor.view", {
            "action": "scale", "axis": "x", "scale_factor": 0.0,
        })
        check("zero scale factor is rejected",
              rejected_zero.get("code") == "invalid_params" and
              (rejected_zero.get("data") or {}).get("param") == "scale_factor", str(rejected_zero))
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G56_RESULT passed={passed} failed={failed} total={len(CASES)}")
sys.exit(1 if failed else 0)
