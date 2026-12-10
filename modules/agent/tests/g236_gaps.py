# -*- coding: utf-8 -*-
"""G236: close the editor-side gaps reported by the game-agent audit.

Covers the parts that do not need a live model:

  * scene.mutate can assign a Texture2D from a resource path and from
    {"path": ...}, not only from a resource handle;
  * export.run reports template status/hint explicitly instead of only
    returning export_unavailable;
  * runtime.capture exposes a pixel sample contract.

The LLM/picture/fork paths are exercised by g236_llm.py; the runtime sample
needs a real game process and is verified by g236_runtime.py.
"""
from __future__ import annotations

import argparse
import json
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


SCENE = """[gd_scene format=3]

[node name="Root" type="Node2D"]

[node name="Sprite" type="Sprite2D" parent="."]
"""

TEXTURE = """[gd_resource type="GradientTexture2D" format=3]

[resource]
width = 4
height = 4
"""

EXPORT_PRESETS = """[preset.0]

name="G236 Windows"
platform="Windows Desktop"
runnable=true
advanced_options=false
dedicated_server=false
custom_features=""
export_filter="all_resources"
include_filter=""
exclude_filter=""
export_path="build/g236.exe"
"""

root = Path(tempfile.mkdtemp(prefix="g236-gaps-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g61-project", project,
                    ignore=shutil.ignore_patterns(".godot", "*.uid"))
    (project / "g236_tex.tres").write_text(TEXTURE, encoding="utf-8")
    scene_path = project / "g236_resource.tscn"
    scene_path.write_text(SCENE, encoding="utf-8")
    (project / "export_presets.cfg").write_text(EXPORT_PRESETS, encoding="utf-8")

    with V2Engine(exe=args.exe, project=project, token="g236gaps", headless=args.headless) as engine:
        print(f"EDITOR_LOG={engine.log_path}")
        names = {tool["name"] for tool in engine.call("tools/list", {})["result"]["tools"]}
        check("scene.mutate is registered", "scene.mutate" in names)
        check("export.run is registered", "export.run" in names)
        check("runtime.capture is registered", "runtime.capture" in names)

        dry = raw(engine, "scene.mutate", {
            "kind": "node",
            "scenes": ["res://g236_resource.tscn"],
            "node": "Sprite",
            "operations": [{"op": "set", "property": "texture", "value": "res://g236_tex.tres"}],
            "atomic": True,
        }, dry_run=True, confirm=True)
        check("resource path dry run prepares", dry.get("ok") is True and dry.get("data", {}).get("prepared_count") == 1, dry)
        check("resource path dry run writes nothing", not scene_path.read_text(encoding="utf-8").count("g236_tex.tres"))

        committed = raw(engine, "scene.mutate", {
            "kind": "node",
            "scenes": ["res://g236_resource.tscn"],
            "node": "Sprite",
            "operations": [{"op": "set", "property": "texture", "value": {"path": "res://g236_tex.tres"}}],
            "atomic": True,
        }, dry_run=False, confirm=True)
        check("resource path commit succeeds",
              committed.get("ok") is True and committed.get("data", {}).get("failed_count") == 0, committed)
        saved = scene_path.read_text(encoding="utf-8")
        check("saved scene references the texture", "g236_tex.tres" in saved and "ExtResource" in saved, saved)

        bad = raw(engine, "scene.mutate", {
            "kind": "node",
            "scenes": ["res://g236_resource.tscn"],
            "node": "Sprite",
            "operations": [{"op": "set", "property": "texture", "value": "res://missing-g236.tres"}],
            "atomic": True,
        }, dry_run=True, confirm=True)
        check("missing resource path is rejected", bad.get("ok") is False or bad.get("data", {}).get("failed_count") == 1, bad)
        check("missing resource path reports property mismatch",
              "property value does not match texture" in json.dumps(bad, ensure_ascii=False), bad)

        export_dry = raw(engine, "export.run", {"name": "G236 Windows"}, dry_run=True)
        data = export_dry.get("data", {})
        check("export.run reports template status", data.get("template_status") in {"missing", "ready", "unavailable"}, export_dry)
        if data.get("template_status") == "missing":
            check("missing templates carry a hint", bool(data.get("template_hint")), export_dry)

        # The contract is visible even without a renderer; a headless call is
        # expected to fail with unsupported, not with a schema error.
        capture = raw(engine, "runtime.capture", {"run_id": "missing-g236", "sample_x": 0.5, "sample_y": 0.5, "stats": True}, dry_run=True)
        check("runtime.capture accepts sample coordinates and stats",
              capture.get("ok") is True or capture.get("code") in {"unsupported", "runtime_not_found", "run_not_found"}, capture)
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G236_GAPS_RESULT={'PASS' if failed == 0 else 'FAIL'} checks={passed + failed} failed={failed}")
sys.exit(0 if failed == 0 else 1)
