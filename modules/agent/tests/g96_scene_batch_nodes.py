# -*- coding: utf-8 -*-
"""G96: cross-scene node-graph transactions through scene.mutate."""
from __future__ import annotations

import argparse
import hashlib
import shutil
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
parser.add_argument("--headless", action="store_true")
args = parser.parse_args()

passed = 0
failed = 0


def check(name: str, condition: bool, detail: object = "") -> None:
    global passed, failed
    if condition:
        passed += 1
        print(f"PASS {name}")
    else:
        failed += 1
        print(f"FAIL {name} {detail}")


def raw(engine: V2Engine, name: str, arguments: dict, *, dry_run: bool = False, confirm: bool = False) -> dict:
    params = {"name": name, "arguments": arguments, "dry_run": dry_run}
    if confirm:
        params["confirm"] = True
    reply = engine.call("tools/call", params)
    if "error" in reply:
        raise RuntimeError(f"{name}: JSON-RPC error {reply['error']}")
    return reply["result"]["structuredContent"]


def sha(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def nodes(engine: V2Engine, scene_path: str) -> list[dict]:
    result = engine.tool("scene.query", {
        "scene_path": scene_path,
        "depth": 3,
        "include_properties": True,
    })
    return result["data"].get("nodes", [])


def find_node(engine: V2Engine, scene_path: str, name: str) -> dict | None:
    for node in nodes(engine, scene_path):
        if node.get("name") == name:
            return node
    return None


SCENE = """[gd_scene format=3]

[node name="Root" type="Node3D"]

[node name="Marker" type="Node3D" parent="."]
"""


root = Path(tempfile.mkdtemp(prefix="g96-node-batch-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g61-project", project)
    scene_a = project / "node_a.tscn"
    scene_b = project / "node_b.tscn"
    scene_bad = project / "node_bad.tscn"
    for path in (scene_a, scene_b):
        path.write_text(SCENE, encoding="utf-8")
    scene_bad.write_text("[gd_scene format=3]\n\n[node name=\"Root\" type=\"Node3D\"]\n", encoding="utf-8")

    with V2Engine(exe=args.exe, project=project, token="g96batch", headless=args.headless) as engine:
        print(f"EDITOR_LOG={engine.log_path}")
        names = {tool["name"] for tool in engine.call("tools/list", {})["result"]["tools"]}
        check("scene.mutate is registered", "scene.mutate" in names, sorted(names))

        before_a = sha(scene_a)
        dry = raw(engine, "scene.mutate", {
            "kind": "node",
            "scenes": ["res://node_a.tscn", "res://node_b.tscn"],
            "node": "Marker",
            "operations": [
                {"op": "set", "property": "position", "value": [1, 2, 3]},
                {"op": "set", "property": "visible", "value": False},
                {"op": "add", "name": "Added", "type": "Node3D", "parent": "Marker"},
                {"op": "set", "path": "Marker/Added", "property": "position", "value": [0, 2, 0]},
                {"op": "rename", "path": "Marker/Added", "name": "Renamed"},
                {"op": "move", "path": "Marker/Renamed", "parent": "."},
            ],
            "atomic": True,
        }, dry_run=True, confirm=True)
        check("node dry run prepares both scenes",
              dry.get("ok") is True and dry.get("data", {}).get("prepared_count") == 2, dry)
        check("node dry run reports would_commit",
              dry.get("data", {}).get("committed") is False and dry.get("data", {}).get("would_commit") is True, dry)
        check("node dry run writes no bytes", sha(scene_a) == before_a)

        committed = raw(engine, "scene.mutate", {
            "kind": "node",
            "scenes": ["res://node_a.tscn", "res://node_b.tscn"],
            "node": "Marker",
            "operations": [
                {"op": "set", "property": "position", "value": [1, 2, 3]},
                {"op": "set", "property": "visible", "value": False},
                {"op": "add", "name": "Added", "type": "Node3D", "parent": "Marker"},
                {"op": "set", "path": "Marker/Added", "property": "position", "value": [0, 2, 0]},
                {"op": "rename", "path": "Marker/Added", "name": "Renamed"},
                {"op": "move", "path": "Marker/Renamed", "parent": "."},
            ],
            "atomic": True,
        }, confirm=True)
        data = committed.get("data", {})
        check("node batch commits atomically",
              committed.get("ok") is True and data.get("committed") is True and data.get("saved_count") == 2, committed)
        check("node batch counts twelve applied operations", data.get("applied_count") == 12, data)

        for scene_path, label in (("res://node_a.tscn", "a"), ("res://node_b.tscn", "b")):
            marker = find_node(engine, scene_path, "Marker")
            renamed = find_node(engine, scene_path, "Renamed")
            check(f"scene {label} has a Marker", marker is not None, scene_path)
            check(f"scene {label} moved Renamed to the root",
                  renamed is not None and renamed.get("path") == "/root/Root/Renamed", renamed)
            check(f"scene {label} saved Marker visibility",
                  marker is not None and marker.get("properties", {}).get("visible") is False, marker)
            check(f"scene {label} saved Marker position",
                  marker is not None and "(1.0, 2.0, 3.0)" in str(marker.get("properties", {}).get("transform", "")),
                  marker)

        removed = raw(engine, "scene.mutate", {
            "kind": "node",
            "scenes": ["res://node_a.tscn", "res://node_b.tscn"],
            "node": "Marker",
            "operations": [{"op": "remove", "path": "Renamed"}],
            "atomic": True,
        }, confirm=True)
        check("node remove commits", removed.get("data", {}).get("applied_count") == 2, removed)
        check("node remove deletes the child",
              all(find_node(engine, path, "Renamed") is None for path in ("res://node_a.tscn", "res://node_b.tscn")))

        before_b = sha(scene_b)
        failed_batch = raw(engine, "scene.mutate", {
            "kind": "node",
            "scenes": ["res://node_b.tscn", "res://node_bad.tscn"],
            "node": "Marker",
            "operations": [{"op": "set", "property": "missing_property", "value": 1}],
            "atomic": True,
        }, confirm=True)
        failed_data = failed_batch.get("data", {})
        check("node failure is reported", failed_data.get("committed") is False and failed_data.get("failed_count") == 1, failed_batch)
        check("node failure saves no scene", failed_data.get("saved_count") == 0 and failed_data.get("prepared_count") == 0, failed_batch)
        check("node failure leaves bytes unchanged", sha(scene_b) == before_b)

        streaming = raw(engine, "scene.mutate", {
            "kind": "node",
            "scenes": ["res://node_a.tscn", "res://node_bad.tscn"],
            "node": "Marker",
            "operations": [{"op": "set", "property": "position", "value": [9, 9, 9]}],
            "atomic": False,
        }, confirm=True)
        stream_data = streaming.get("data", {})
        check("streaming node batch saves the first scene", stream_data.get("saved_count") == 1, streaming)
        check("streaming node batch reports the failed scene", stream_data.get("failed_count") == 1, streaming)
        marker_a = find_node(engine, "res://node_a.tscn", "Marker")
        check("streaming node batch changed the saved property",
              marker_a is not None and "(9.0, 9.0, 9.0)" in str(marker_a.get("properties", {}).get("transform", "")), marker_a)

        unknown_type = raw(engine, "scene.mutate", {
            "kind": "node",
            "scenes": ["res://node_a.tscn"],
            "node": "Marker",
            "operations": [{"op": "add", "name": "Bad", "type": "Environment"}],
            "atomic": True,
        }, confirm=True)
        check("node add rejects non-Node types",
              unknown_type.get("data", {}).get("failed_count") == 1 and
              "unknown node type" in str(unknown_type.get("data", {}).get("scenes", [{}])[0].get("error", "")),
              unknown_type)

        bad_op = raw(engine, "scene.mutate", {
            "kind": "node",
            "scenes": ["res://node_a.tscn"],
            "node": "Marker",
            "operations": [{"op": "explode"}],
        }, confirm=True)
        check("unknown node operation is rejected",
              bad_op.get("ok") is False and bad_op.get("code") == "invalid_params" and
              "set" in bad_op.get("data", {}).get("supported", []), bad_op)

finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G96_RESULT={'PASS' if failed == 0 else 'FAIL'} checks={passed + failed} failed={failed}")
sys.exit(0 if failed == 0 else 1)
