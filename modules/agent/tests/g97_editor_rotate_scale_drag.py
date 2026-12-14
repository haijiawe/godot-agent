"""G97: deterministic rotate/scale gizmo drags in the 3D editor viewport."""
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
    "tool_surface_is_shaped",
    "scene_opened",
    "viewport_3d",
    "single_box_selected",
    "gizmo_visible",
    "rotate_probe_has_hit_point",
    "rotate_drag_hits_ring",
    "rotate_drag_reports_30_degrees",
    "rotate_drag_changes_basis",
    "rotate_undo_restores_basis",
    "rotate_drag_derives_without_angle",
    "rotate_derived_drag_undo",
    "scale_probe_has_hit_point",
    "scale_drag_hits_handle",
    "scale_drag_reports_1_5",
    "scale_drag_changes_basis",
    "scale_undo_restores_basis",
    "scale_drag_derives_without_factor",
    "scale_derived_drag_undo",
    "rotate_miss_rejected",
    "unknown_gizmo_rejected",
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


def rotation_angle_degrees(engine: V2Engine) -> float:
    b = basis(engine)
    return math.degrees(math.atan2(b[2][1], b[2][2]))


def drag_args(start: list, gizmo: str, **extra: object) -> dict:
    out = {
        "action": "drag", "space": "3d", "viewport_index": 0,
        "x": float(start[0]), "y": float(start[1]),
        "x2": min(1.0, float(start[0]) + 0.05), "y2": float(start[1]),
        "gizmo": gizmo, "deterministic": True,
    }
    out.update(extra)
    return out


root = Path(tempfile.mkdtemp(prefix="g97-rotate-scale-drag-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g50-project", project)
    with V2Engine(exe=args.exe, project=project, token="g97", headless=not args.headful) as engine:
        names = {item["name"] for item in engine.call("tools/list", {})["result"]["tools"]}
        check("tool surface is shaped", len(names) > 0 and all("." in name for name in names), len(names))

        opened = engine.tool("scene.open", {"path": "res://g50_scene.tscn"})["data"]
        check("scene opened", str(opened.get("path", "")).endswith("g50_scene.tscn"), str(opened))
        switched = engine.tool("editor.view", {"action": "main_screen", "name": "3D"})["data"]
        check("3D main screen active", switched.get("current") == "3D", str(switched))
        selected = engine.tool("editor.selection", {"paths": ["/root/Main/Box"]})["data"]
        check("single box selected", selected.get("count") == 1, str(selected))
        engine.tool("editor.view", {"action": "focus"})

        view = engine.tool("editor.view", {"action": "state"})["data"]
        check("3D transform gizmo is visible", bool(view.get("transform_gizmo", True)), str(view))

        rotate_probe = engine.tool("editor.view", {
            "action": "rotate", "axis": "x", "rotation_degrees": 30.0,
        }, dry_run=True)["data"]
        rotate_start = rotate_probe.get("normalized_start")
        check("rotate probe exposes a ring hit point", isinstance(rotate_start, list) and len(rotate_start) == 2, str(rotate_probe))

        before_rotation = rotation_angle_degrees(engine)
        rotated = engine.tool("editor.view", drag_args(
            rotate_start or [0.5, 0.5], "rotate", axis="x", rotation_degrees=30.0,
        ))["data"]
        check("rotate drag hits the ring", rotated.get("gizmo_hit") is True and rotated.get("hit_axis") == "x", str(rotated))
        check("rotate drag reports 30 degrees", rotated.get("rotated") is True and
              abs(float(rotated.get("angle_delta", 0.0)) - 30.0) <= 3.0, str(rotated))
        check("rotate drag changes the Box basis",
              abs(rotation_angle_degrees(engine) - before_rotation) > 5.0,
              f"before={before_rotation} after={rotation_angle_degrees(engine)} data={rotated}")
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": False})
        check("rotate undo restores the Box basis",
              abs(rotation_angle_degrees(engine) - before_rotation) <= 0.5,
              f"restored={rotation_angle_degrees(engine)}")

        before_derived_rotation = rotation_angle_degrees(engine)
        derived_rotated = engine.tool("editor.view", drag_args(
            rotate_start or [0.5, 0.5], "rotate", axis="x",
            x2=min(1.0, float((rotate_start or [0.5, 0.5])[0]) + 0.03),
            y2=min(1.0, float((rotate_start or [0.5, 0.5])[1]) + 0.03),
        ))["data"]
        check("rotate drag derives an angle when rotation_degrees is omitted",
              derived_rotated.get("rotated") is True and
              abs(float(derived_rotated.get("angle_delta", 0.0))) > 1.0 and
              abs(abs(float(derived_rotated.get("angle_delta", 0.0))) - 15.0) > 0.5,
              str(derived_rotated))
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": False})
        check("derived rotate drag undo restores the Box basis",
              abs(rotation_angle_degrees(engine) - before_derived_rotation) <= 0.5,
              f"restored={rotation_angle_degrees(engine)}")

        scale_probe = engine.tool("editor.view", {
            "action": "scale", "axis": "x", "scale_factor": 1.5,
        }, dry_run=True)["data"]
        scale_start = scale_probe.get("normalized_start")
        check("scale probe exposes a handle hit point", isinstance(scale_start, list) and len(scale_start) == 2, str(scale_probe))

        before_length = basis_length(engine, 0)
        scaled = engine.tool("editor.view", drag_args(
            scale_start or [0.5, 0.5], "scale", axis="x", scale_factor=1.5,
        ))["data"]
        check("scale drag hits the handle", scaled.get("gizmo_hit") is True and scaled.get("hit_axis") == "x", str(scaled))
        check("scale drag reports a 1.5 factor",
              scaled.get("scaled") is True and abs(float(scaled.get("scale_after", [0, 0, 0])[0]) - 1.5) <= 0.03,
              str(scaled))
        check("scale drag changes the Box X basis",
              abs(basis_length(engine, 0) - 1.5) <= 0.03 and
              abs(basis_length(engine, 1) - 1.0) <= 0.03 and
              abs(basis_length(engine, 2) - 1.0) <= 0.03,
              f"basis={basis(engine)} data={scaled}")
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": False})
        check("scale undo restores the Box basis",
              abs(basis_length(engine, 0) - before_length) <= 0.03,
              f"restored={basis_length(engine, 0)}")

        before_derived_length = basis_length(engine, 0)
        derived_scaled = engine.tool("editor.view", drag_args(
            scale_start or [0.5, 0.5], "scale", axis="x",
            x2=min(1.0, float((scale_start or [0.5, 0.5])[0]) + 0.08),
        ))["data"]
        check("scale drag derives a factor when scale_factor is omitted",
              derived_scaled.get("scaled") is True and
              abs(float(derived_scaled.get("scale_after", [0, 0, 0])[0]) - 1.0) > 0.02 and
              abs(float(derived_scaled.get("scale_factor", 1.0)) - 1.25) > 0.01,
              str(derived_scaled))
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": False})
        check("derived scale drag undo restores the Box basis",
              abs(basis_length(engine, 0) - before_derived_length) <= 0.03,
              f"restored={basis_length(engine, 0)}")

        missed = structured_error(engine, "editor.view", {
            "action": "drag", "space": "3d", "viewport_index": 0,
            "x": 0.02, "y": 0.02, "x2": 0.08, "y2": 0.02,
            "gizmo": "rotate", "deterministic": True,
        })
        check("rotate miss is rejected",
              missed.get("code") == "precondition_failed" and
              (missed.get("data") or {}).get("reason") == "gizmo_not_hit", str(missed))

        bad_gizmo = structured_error(engine, "editor.view", {
            "action": "drag", "space": "3d",
            "x": 0.5, "y": 0.5, "x2": 0.6, "y2": 0.5,
            "gizmo": "warp", "deterministic": True,
        })
        check("unknown gizmo is rejected", bad_gizmo.get("code") == "invalid_params", str(bad_gizmo))
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G97_RESULT passed={passed} failed={failed} total={len(CASES)}")
sys.exit(1 if failed else 0)
