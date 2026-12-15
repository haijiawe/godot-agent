"""G60: additive selection through editor.view click and select_box."""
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

SCENE_3D_BOX = """[gd_scene load_steps=2 format=3]

[sub_resource type="BoxMesh" id="BoxMesh_1"]

[node name="Main" type="Node3D"]

[node name="Anchor" type="MeshInstance3D" parent="."]
transform = Transform3D(1, 0, 0, 0, 1, 0, 0, 0, 1, -50, 0, 0)
mesh = SubResource("BoxMesh_1")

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

SCENE_3D_CLICK = """[gd_scene load_steps=2 format=3]

[sub_resource type="BoxMesh" id="BoxMesh_1"]

[node name="Main" type="Node3D"]

[node name="Anchor" type="MeshInstance3D" parent="."]
transform = Transform3D(1, 0, 0, 0, 1, 0, 0, 0, 1, -50, 0, 0)
mesh = SubResource("BoxMesh_1")

[node name="Backdrop" type="MeshInstance3D" parent="."]
transform = Transform3D(5, 0, 0, 0, 5, 0, 0, 0, 5, 0, 0, 0)
mesh = SubResource("BoxMesh_1")
"""


SCENE_2D_BOX = """[gd_scene format=3]

[node name="Main" type="Node2D"]

[node name="Anchor" type="Polygon2D" parent="."]
position = Vector2(10000, 10000)
polygon = PackedVector2Array(-10, -10, 10, -10, 10, 10, -10, 10)
color = Color(0.2, 0.8, 0.3, 1)

[node name="BoxA" type="Polygon2D" parent="."]
polygon = PackedVector2Array(-40, -40, 40, -40, 40, 40, -40, 40)
color = Color(0.85, 0.2, 0.2, 1)

[node name="BoxB" type="Polygon2D" parent="."]
position = Vector2(0, 100)
polygon = PackedVector2Array(-40, -40, 40, -40, 40, 40, -40, 40)
color = Color(0.2, 0.5, 0.9, 1)
"""


def check(name: str, condition: bool, detail: object = "") -> None:
    global passed, failed
    if condition:
        passed += 1
        print(f"PASS {name}")
    else:
        failed += 1
        print(f"FAIL {name} {detail}")


def selected_paths(data: dict) -> list[str]:
    return [str(path) for path in (data.get("selected") or [])]


root = Path(tempfile.mkdtemp(prefix="g60-additive-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g60-project", project)
    (project / "g60_3d_box.tscn").write_text(SCENE_3D_BOX, encoding="utf-8")
    (project / "g60_3d_click.tscn").write_text(SCENE_3D_CLICK, encoding="utf-8")
    (project / "g60_box_2d.tscn").write_text(SCENE_2D_BOX, encoding="utf-8")
    with V2Engine(exe=args.exe, project=project, token="g60", headless=not args.headful) as engine:
        names = {tool["name"] for tool in engine.call("tools/list", {})["result"]["tools"]}
        check("tool count is at least 59", len(names) >= 59, len(names))

        opened3d = engine.tool("scene.open", {"path": "res://g60_3d_box.tscn"})["data"]
        check("3D box scene opens", opened3d.get("path") == "res://g60_3d_box.tscn", str(opened3d))
        state3d = engine.tool("editor.view", {"action": "state"})["data"]
        check("default main screen is 3D", state3d.get("space") == "3d", str(state3d))
        engine.tool("editor.view", {"action": "click", "space": "3d", "x": 0.5, "y": 0.5})
        engine.tool("editor.view", {"action": "click", "space": "3d", "x": 0.5, "y": 0.5})
        engine.tool("editor.selection", {"clear": True})

        engine.tool("editor.selection", {"paths": ["/root/Main/Anchor"]})
        box3d = engine.tool(
            "editor.view",
            {"action": "select_box", "space": "3d", "x": 0.05, "y": 0.05, "x2": 0.95, "y2": 0.95, "additive": True},
        )["data"]
        paths3d = selected_paths(box3d)
        check("3D additive box keeps the anchor", "/root/Main/Anchor" in paths3d, str(box3d))
        check("3D additive box adds the centre node", "/root/Main/B" in paths3d, str(box3d))
        check("3D additive box reports additive true", box3d.get("additive") is True, str(box3d))

        plain_box3d = engine.tool(
            "editor.view",
            {"action": "select_box", "space": "3d", "x": 0.05, "y": 0.05, "x2": 0.95, "y2": 0.95},
        )["data"]
        plain_paths3d = selected_paths(plain_box3d)
        check("3D plain box drops the anchor", "/root/Main/Anchor" not in plain_paths3d, str(plain_box3d))
        check("3D plain box selects the centre node", "/root/Main/B" in plain_paths3d, str(plain_box3d))
        check("3D plain box reports additive false", plain_box3d.get("additive") is False, str(plain_box3d))

        opened3d_click = engine.tool("scene.open", {"path": "res://g60_3d_click.tscn"})["data"]
        check("3D click scene opens", opened3d_click.get("path") == "res://g60_3d_click.tscn", str(opened3d_click))
        engine.tool("editor.view", {"action": "click", "space": "3d", "x": 0.5, "y": 0.5})
        engine.tool("editor.view", {"action": "click", "space": "3d", "x": 0.5, "y": 0.5})
        engine.tool("editor.selection", {"clear": True})
        engine.tool("editor.selection", {"paths": ["/root/Main/Anchor"]})

        clicked3d = engine.tool(
            "editor.view",
            {"action": "click", "space": "3d", "x": 0.5, "y": 0.5, "additive": True},
        )["data"]
        paths3d = selected_paths(clicked3d)
        check("3D additive click keeps the anchor", "/root/Main/Anchor" in paths3d, str(clicked3d))
        check("3D additive click adds the backdrop", "/root/Main/Backdrop" in paths3d, str(clicked3d))
        check("3D additive click reports two nodes", clicked3d.get("selection_count") == 2 and len(paths3d) == 2, str(clicked3d))
        check("3D additive click reports additive true", clicked3d.get("additive") is True, str(clicked3d))

        dry3d = engine.tool(
            "editor.view",
            {"action": "click", "space": "3d", "x": 0.5, "y": 0.5, "additive": True},
            dry_run=True,
        )["data"]
        after_dry3d = engine.tool("editor.selection", {})["data"]
        check("3D additive click dry-run plans", dry3d.get("would_click") is True and dry3d.get("additive") is True, str(dry3d))
        check("3D additive click dry-run keeps selection", after_dry3d.get("count") == 2, str(after_dry3d))

        engine.tool("editor.selection", {"clear": True})
        plain3d = engine.tool("editor.view", {"action": "click", "space": "3d", "x": 0.5, "y": 0.5})["data"]
        plain3d_paths = selected_paths(plain3d)
        check("3D plain click drops the anchor", "/root/Main/Anchor" not in plain3d_paths, str(plain3d))
        check("3D plain click selects the backdrop", "/root/Main/Backdrop" in plain3d_paths, str(plain3d))

        opened = engine.tool("scene.open", {"path": "res://g60_scene.tscn"})["data"]
        check("2D scene opens", opened.get("path") == "res://g60_scene.tscn", str(opened))
        switched = engine.tool("editor.view", {"action": "main_screen", "name": "2D"})["data"]
        check("2D main screen active", switched.get("current") == "2D", str(switched))
        engine.tool("editor.view", {"action": "click", "space": "2d", "x": 0.5, "y": 0.5})
        engine.tool("editor.view", {"action": "click", "space": "2d", "x": 0.5, "y": 0.5})
        engine.tool("editor.selection", {"clear": True})

        clicked_backdrop = engine.tool("editor.view", {"action": "click", "space": "2d", "x": 0.5, "y": 0.5})["data"]
        check("2D plain click selects the backdrop", selected_paths(clicked_backdrop) == ["/root/Main/Backdrop"], str(clicked_backdrop))
        check("2D plain click reports additive false", clicked_backdrop.get("additive") is False, str(clicked_backdrop))

        engine.tool("editor.selection", {"paths": ["/root/Main/Anchor"]})
        clicked2d = engine.tool(
            "editor.view",
            {"action": "click", "space": "2d", "x": 0.5, "y": 0.5, "additive": True},
        )["data"]
        paths2d = selected_paths(clicked2d)
        check("2D additive click keeps the anchor", "/root/Main/Anchor" in paths2d, str(clicked2d))
        check("2D additive click adds the backdrop", "/root/Main/Backdrop" in paths2d, str(clicked2d))
        check("2D additive click reports two nodes", clicked2d.get("selection_count") == 2 and len(paths2d) == 2, str(clicked2d))
        check("2D additive click reports additive true", clicked2d.get("additive") is True, str(clicked2d))

        dry2d = engine.tool(
            "editor.view",
            {"action": "click", "space": "2d", "x": 0.5, "y": 0.5, "additive": True},
            dry_run=True,
        )["data"]
        after_dry2d = engine.tool("editor.selection", {})["data"]
        check("2D additive click dry-run plans", dry2d.get("would_click") is True and dry2d.get("additive") is True, str(dry2d))
        check("2D additive click dry-run keeps selection", after_dry2d.get("count") == 2, str(after_dry2d))

        opened_box = engine.tool("scene.open", {"path": "res://g60_box_2d.tscn"})["data"]
        check("2D box scene opens", opened_box.get("path") == "res://g60_box_2d.tscn", str(opened_box))
        engine.tool("editor.view", {"action": "click", "space": "2d", "x": 0.5, "y": 0.5})
        engine.tool("editor.selection", {"clear": True})
        engine.tool("editor.selection", {"paths": ["/root/Main/Anchor"]})
        # A real window lays the 2D canvas out at ~1227x479; the headless display
        # server gives the editor no window size, so every container collapses to
        # its minimum (~611x31) and a full-surface box covers a 31 px band far
        # above the boxes. Clicks still land because the backdrop is huge, box
        # selection cannot. Run --headful to cover these five checks.
        state_2d = engine.tool("editor.view", {"action": "state"})["data"]
        viewport_size = state_2d.get("viewport_size", [0, 0])
        box_ready = float(viewport_size[1] or 0) >= 64
        if not box_ready:
            print(f"SKIP 2D box selection: headless 2D viewport collapses to {viewport_size}; rerun with --headful")
        else:
            boxed = engine.tool(
                "editor.view",
                {"action": "select_box", "space": "2d", "x": 0.0, "y": 0.0, "x2": 1.0, "y2": 1.0, "additive": True},
            )["data"]
            boxed_paths = selected_paths(boxed)
            check("2D additive box keeps the anchor", "/root/Main/Anchor" in boxed_paths, str(boxed))
            check("2D additive box selects the first box", "/root/Main/BoxA" in boxed_paths, str(boxed))
            check("2D additive box selects the second box", "/root/Main/BoxB" in boxed_paths, str(boxed))
            check("2D additive box reports additive true", boxed.get("additive") is True, str(boxed))

            plain_box = engine.tool(
                "editor.view",
                {"action": "select_box", "space": "2d", "x": 0.0, "y": 0.0, "x2": 1.0, "y2": 1.0},
            )["data"]
            plain_paths = selected_paths(plain_box)
            check("2D plain box drops the anchor", "/root/Main/Anchor" not in plain_paths, str(plain_box))
            check("2D plain box selects the first box", "/root/Main/BoxA" in plain_paths, str(plain_box))
            check("2D plain box reports additive false", plain_box.get("additive") is False, str(plain_box))
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G60_RESULT passed={passed} failed={failed}")
sys.exit(1 if failed else 0)
