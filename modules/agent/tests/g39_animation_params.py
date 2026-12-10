"""G39b AnimationTree Vector2 parameter editing."""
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
args = parser.parse_args()

passed = 0
failed = 0


def check(name: str, condition: bool, detail: str = "") -> None:
    global passed, failed
    if condition:
        passed += 1
        print(f"PASS {name}")
    else:
        failed += 1
        print(f"FAIL {name} {detail}")


def call(engine: V2Engine, name: str, arguments: dict, *, dry_run: bool = False) -> dict:
    reply = engine.call("tools/call", {"name": name, "arguments": arguments, "dry_run": dry_run})
    if "error" in reply:
        return {"code": "rpc_error", "message": str(reply["error"]), "data": {}}
    return reply.get("result", {}).get("structuredContent", {})


root = Path(tempfile.mkdtemp(prefix="g39b-animation-params-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g39-project", project)
    with V2Engine(exe=args.exe, project=project, token="g39b") as engine:
        engine.tool("scene.open", {"path": "res://g39_params.tscn"})
        node = "/root/Main/AnimationTree"
        query = engine.tool("animation.tree_query", {"node": node, "include_parameters": True})["data"]
        parameters = query.get("parameters", {})
        check("root is a blend space", query.get("root_type") == "AnimationNodeBlendSpace2D", str(query))
        check("blend_position is exposed", "parameters/blend_position" in parameters, str(parameters))
        check("blend_position is a Vector2", parameters.get("parameters/blend_position") is not None, str(parameters))

        dry = call(engine, "animation.tree", {"node": node, "parameters": {"parameters/blend_position": [0.5, -0.25]}}, dry_run=True)
        check("dry-run accepts Vector2", dry.get("code") == "ok" and dry.get("data", {}).get("changed") is True, str(dry))

        set_result = engine.tool("animation.tree", {"node": node, "parameters": {"parameters/blend_position": [0.5, -0.25]}})["data"]
        check("Vector2 set applies", set_result.get("changed") is True and set_result.get("parameter_count") >= 1, str(set_result))
        after = engine.tool("animation.tree_query", {"node": node, "include_parameters": True})["data"]
        value = after.get("parameters", {}).get("parameters/blend_position")
        check("Vector2 reads back as array", isinstance(value, list) and len(value) == 2, str(value))
        check("Vector2 components round-trip", abs(float(value[0]) - 0.5) < 1e-5 and abs(float(value[1]) + 0.25) < 1e-5, str(value))

        observer = engine.tool("resource.mutate", {"action": "create", "type": "AnimationNodeObserverBlendSpace"})["data"]
        handle = observer.get("handle")
        saved = engine.tool("resource.save", {"handle": handle, "path": "res://g39_observer.tres"}, confirm=True)["data"]
        check("observer resource is saved", saved.get("path") == "res://g39_observer.tres", str(saved))
        object_set = engine.tool(
            "animation.tree",
            {"node": node, "parameters": {"parameters/observer": {"resource": "res://g39_observer.tres"}}},
        )["data"]
        observer_value = object_set.get("parameters", {}).get("parameters/observer")
        check("Object parameter accepts a typed resource", object_set.get("changed") is True and isinstance(observer_value, dict), str(object_set))
        check("Object parameter reports its class", observer_value.get("type") == "AnimationNodeObserverBlendSpace", str(observer_value))
        wrong_object = call(
            engine,
            "animation.tree",
            {"node": node, "parameters": {"parameters/observer": {"resource": "res://g39_params.tscn"}}},
        )
        check("Object parameter rejects a mismatched class", wrong_object.get("code") == "invalid_params", str(wrong_object))

        bad = call(engine, "animation.tree", {"node": node, "parameters": {"parameters/blend_position": [1.0]}})
        check("malformed Vector2 is rejected", bad.get("code") == "invalid_params", str(bad))
        bad_string = call(engine, "animation.tree", {"node": node, "parameters": {"parameters/blend_position": "x"}})
        check("string Vector2 is rejected", bad_string.get("code") == "invalid_params", str(bad_string))
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G39B_RESULT passed={passed} failed={failed}")
sys.exit(1 if failed else 0)
