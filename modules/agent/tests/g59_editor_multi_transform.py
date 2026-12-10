"""G59: translate, scale and rotate multiple selected Node3D nodes."""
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
    "three_nodes_present",
    "multi_selection",
    "gizmo_visible",
    "dry_run_multi_translate",
    "dry_run_multi_translate_no_change",
    "translate_multi_x",
    "translate_multi_x_version",
    "undo_after_multi_translate_x",
    "translate_multi_xz",
    "undo_after_multi_translate_xz",
    "dry_run_multi_scale",
    "dry_run_multi_scale_no_change",
    "scale_multi_y",
    "undo_after_multi_scale_y",
    "scale_multi_xz",
    "undo_after_multi_scale_xz",
    "rotate_multi_z",
    "rotate_multi_z_pivot",
    "undo_after_multi_rotate_z",
    "rotate_plane_xy",
    "undo_after_plane_rotate_xy",
    "single_translate_still_works",
    "single_scale_still_works",
    "invalid_rotate_axis",
)

SCENE = """[gd_scene load_steps=2 format=3]

[sub_resource type="BoxMesh" id="BoxMesh_1"]

[node name="Main" type="Node3D"]

[node name="A" type="MeshInstance3D" parent="."]
transform = Transform3D(1, 0, 0, 0, 1, 0, 0, 0, 1, -2, 0, 0)
mesh = SubResource("BoxMesh_1")

[node name="B" type="MeshInstance3D" parent="."]
transform = Transform3D(1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0)
mesh = SubResource("BoxMesh_1")

[node name="C" type="MeshInstance3D" parent="."]
transform = Transform3D(1, 0, 0, 0, 1, 0, 0, 0, 1, 2, 0, 0)
mesh = SubResource("BoxMesh_1")
"""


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


def node_transform(engine: V2Engine, path: str) -> tuple[list[list[float]], list[float]]:
    data = engine.tool("scene.query", {
        "root": path,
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


def node_scale(engine: V2Engine, path: str) -> list[float]:
    basis, _ = node_transform(engine, path)
    return [math.sqrt(sum(basis[row][col] ** 2 for row in range(3))) for col in range(3)]


def near(actual: list[float], expected: list[float], tolerance: float = 0.02) -> bool:
    return all(abs(actual[i] - expected[i]) <= tolerance for i in range(len(expected)))


def plane_delta(axis: str, distance: float) -> list[float]:
    component = distance / math.sqrt(2.0)
    return [component if letter in axis else 0.0 for letter in "xyz"]


def rotate_z(point: list[float], pivot: list[float], degrees: float) -> list[float]:
    radians = math.radians(degrees)
    dx = point[0] - pivot[0]
    dy = point[1] - pivot[1]
    return [
        pivot[0] + dx * math.cos(radians) - dy * math.sin(radians),
        pivot[1] + dx * math.sin(radians) + dy * math.cos(radians),
        point[2],
    ]


def scene_version(engine: V2Engine) -> int:
    return int(engine.tool("scene.query", {"root": "/root/Main", "depth": 1})["data"]["scene_version"])


root = Path(tempfile.mkdtemp(prefix="g59-multi3d-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g50-project", project)
    (project / "g50_scene.tscn").write_text(SCENE, encoding="utf-8")
    with V2Engine(exe=args.exe, project=project, token="g59", headless=not args.headful) as engine:
        names = {item["name"] for item in engine.call("tools/list", {})["result"]["tools"]}
        check("tool count stays at least 59", len(names) >= 59, len(names))

        opened = engine.tool("scene.open", {"path": "res://g50_scene.tscn"})["data"]
        check("scene opened", str(opened.get("path", "")).endswith("g50_scene.tscn"), str(opened))
        engine.tool("editor.view", {"action": "main_screen", "name": "3D"})
        present = engine.tool("scene.query", {"root": "/root/Main", "depth": 1})["data"]
        check("three nodes present", len(present.get("nodes") or []) == 4, str(present))

        selected = engine.tool("editor.selection", {
            "paths": ["/root/Main/A", "/root/Main/B", "/root/Main/C"],
        })["data"]
        check("multi selection has three nodes", selected.get("count") == 3, str(selected))
        engine.tool("editor.view", {"action": "focus"})
        view = engine.tool("editor.view", {"action": "state"})["data"]
        check("3D transform gizmo is visible", bool(view.get("transform_gizmo", True)), str(view))

        before = {name: node_transform(engine, f"/root/Main/{name}") for name in ("A", "B", "C")}
        version = scene_version(engine)
        translate_args = {"action": "translate", "axis": "x", "translate_distance": 2.0}
        dry = engine.tool("editor.view", translate_args, dry_run=True)["data"]
        check("dry run reports multi would_translate",
              dry.get("would_translate") is True and dry.get("multi") is True and dry.get("count") == 3,
              str(dry))
        check("dry run leaves multi transform and version",
              all(node_transform(engine, f"/root/Main/{name}") == before[name] for name in ("A", "B", "C")) and
              scene_version(engine) == version,
              f"version={scene_version(engine)}")

        moved = engine.tool("editor.view", translate_args)["data"]
        after = {name: node_transform(engine, f"/root/Main/{name}") for name in ("A", "B", "C")}
        check("translate moves all three nodes on X",
              moved.get("multi") is True and moved.get("translated") is True and len(moved.get("nodes") or []) == 3 and
              all(near(after[name][1], [before[name][1][0] + 2.0, before[name][1][1], before[name][1][2]])
                  for name in ("A", "B", "C")),
              f"data={moved} after={after}")
        check("multi translate bumps scene version", scene_version(engine) > version,
              f"{version} -> {scene_version(engine)}")
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": False})
        check("undo restores after multi translate X",
              all(node_transform(engine, f"/root/Main/{name}") == before[name] for name in ("A", "B", "C")),
              f"after={[node_transform(engine, f'/root/Main/{name}') for name in ('A', 'B', 'C')]}")

        before = {name: node_transform(engine, f"/root/Main/{name}") for name in ("A", "B", "C")}
        moved = engine.tool("editor.view", {
            "action": "translate", "axis": "xz", "translate_distance": 1.0,
        })["data"]
        after = {name: node_transform(engine, f"/root/Main/{name}") for name in ("A", "B", "C")}
        delta = plane_delta("xz", 1.0)
        check("translate moves all three nodes on the XZ plane",
              moved.get("multi") is True and moved.get("plane") is True and
              all(near(after[name][1], [before[name][1][i] + delta[i] for i in range(3)])
                  for name in ("A", "B", "C")),
              f"data={moved} after={after}")
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": False})
        check("undo restores after multi translate XZ",
              all(node_transform(engine, f"/root/Main/{name}") == before[name] for name in ("A", "B", "C")),
              f"after={[node_transform(engine, f'/root/Main/{name}') for name in ('A', 'B', 'C')]}")

        before_scale = {name: node_scale(engine, f"/root/Main/{name}") for name in ("A", "B", "C")}
        version = scene_version(engine)
        scale_args = {"action": "scale", "axis": "y", "scale_factor": 2.0}
        dry = engine.tool("editor.view", scale_args, dry_run=True)["data"]
        check("dry run reports multi would_scale",
              dry.get("would_scale") is True and dry.get("multi") is True and dry.get("count") == 3,
              str(dry))
        check("dry run leaves multi scale and version",
              all(node_scale(engine, f"/root/Main/{name}") == before_scale[name] for name in ("A", "B", "C")) and
              scene_version(engine) == version,
              f"version={scene_version(engine)}")

        scaled = engine.tool("editor.view", scale_args)["data"]
        after_scale = {name: node_scale(engine, f"/root/Main/{name}") for name in ("A", "B", "C")}
        check("scale doubles the Y axis of all three nodes",
              scaled.get("multi") is True and scaled.get("scaled") is True and len(scaled.get("nodes") or []) == 3 and
              all(near(after_scale[name], [1.0, 2.0, 1.0]) for name in ("A", "B", "C")),
              f"data={scaled} scales={after_scale}")
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": False})
        check("undo restores after multi scale Y",
              all(node_scale(engine, f"/root/Main/{name}") == before_scale[name] for name in ("A", "B", "C")),
              f"scales={[node_scale(engine, f'/root/Main/{name}') for name in ('A', 'B', 'C')]}")

        before_scale = {name: node_scale(engine, f"/root/Main/{name}") for name in ("A", "B", "C")}
        scaled = engine.tool("editor.view", {
            "action": "scale", "axis": "xz", "scale_factor": 1.5,
        })["data"]
        after_scale = {name: node_scale(engine, f"/root/Main/{name}") for name in ("A", "B", "C")}
        check("scale multiplies the XZ axes of all three nodes",
              scaled.get("plane") is True and
              all(near(after_scale[name], [1.5, 1.0, 1.5]) for name in ("A", "B", "C")),
              f"data={scaled} scales={after_scale}")
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": False})
        check("undo restores after multi scale XZ",
              all(node_scale(engine, f"/root/Main/{name}") == before_scale[name] for name in ("A", "B", "C")),
              f"scales={[node_scale(engine, f'/root/Main/{name}') for name in ('A', 'B', 'C')]}")

        before = {name: node_transform(engine, f"/root/Main/{name}") for name in ("A", "B", "C")}
        rotated = engine.tool("editor.view", {
            "action": "rotate", "axis": "z", "rotation_degrees": 90.0,
        })["data"]
        after = {name: node_transform(engine, f"/root/Main/{name}") for name in ("A", "B", "C")}
        entries = {entry.get("path", "").rsplit("/", 1)[-1]: entry for entry in (rotated.get("nodes") or [])}
        check("rotate turns all three nodes by 90 degrees",
              rotated.get("multi") is True and rotated.get("rotated") is True and len(entries) == 3 and
              all(abs(float(entries[name].get("angle_delta", 0.0)) - 90.0) <= 0.1 for name in ("A", "B", "C")),
              f"data={rotated}")
        pivot = rotated.get("pivot") or [0.0, 0.0, 0.0]
        check("rotate moves all origins around the gizmo pivot",
              all(near(after[name][1], rotate_z(before[name][1], pivot, 90.0)) for name in ("A", "B", "C")),
              f"pivot={pivot} before={before} after={after}")
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": False})
        check("undo restores after multi rotate Z",
              all(node_transform(engine, f"/root/Main/{name}") == before[name] for name in ("A", "B", "C")),
              f"after={[node_transform(engine, f'/root/Main/{name}') for name in ('A', 'B', 'C')]}")

        before = {name: node_transform(engine, f"/root/Main/{name}") for name in ("A", "B", "C")}
        rotated = engine.tool("editor.view", {
            "action": "rotate", "axis": "xy", "rotation_degrees": 30.0,
        })["data"]
        after = {name: node_transform(engine, f"/root/Main/{name}") for name in ("A", "B", "C")}
        entries = {entry.get("path", "").rsplit("/", 1)[-1]: entry for entry in (rotated.get("nodes") or [])}
        pivot = rotated.get("pivot") or [0.0, 0.0, 0.0]
        check("rotate on the XY plane turns all nodes around Z",
              rotated.get("plane") is True and rotated.get("multi") is True and len(entries) == 3 and
              all(abs(float(entries[name].get("angle_delta", 0.0)) - 30.0) <= 0.1 for name in ("A", "B", "C")) and
              all(near(after[name][1], rotate_z(before[name][1], pivot, 30.0)) for name in ("A", "B", "C")),
              f"data={rotated} after={after}")
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": False})
        check("undo restores after plane rotate XY",
              all(node_transform(engine, f"/root/Main/{name}") == before[name] for name in ("A", "B", "C")),
              f"after={[node_transform(engine, f'/root/Main/{name}') for name in ('A', 'B', 'C')]}")

        engine.tool("editor.selection", {"paths": ["/root/Main/A"]})
        engine.tool("editor.view", {"action": "focus"})
        before = node_transform(engine, "/root/Main/A")
        single = engine.tool("editor.view", {
            "action": "translate", "axis": "x", "translate_distance": 1.0,
        })["data"]
        check("single translate still works",
              single.get("translated") is True and
              near(node_transform(engine, "/root/Main/A")[1], [before[1][0] + 1.0, before[1][1], before[1][2]]),
              f"data={single}")
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": False})

        before = node_scale(engine, "/root/Main/A")
        single = engine.tool("editor.view", {
            "action": "scale", "axis": "y", "scale_factor": 1.5,
        })["data"]
        check("single scale still works",
              single.get("scaled") is True and near(node_scale(engine, "/root/Main/A"), [1.0, 1.5, 1.0]),
              f"data={single} scale={node_scale(engine, '/root/Main/A')}")
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": False})

        rejected = structured_error(engine, "editor.view", {
            "action": "rotate", "axis": "xx", "rotation_degrees": 30.0,
        })
        check("invalid rotate axis is rejected",
              rejected.get("code") == "invalid_params" and
              (rejected.get("data") or {}).get("param") == "axis", str(rejected))
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G59_RESULT passed={passed} failed={failed} total={len(CASES)}")
sys.exit(1 if failed else 0)
