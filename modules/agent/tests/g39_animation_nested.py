"""G39 nested AnimationTree state machines.

Creates a nested state machine state, edits inside it via machine_path, and
verifies one undo/redo covers the whole nested graph change.
"""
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


def tool(engine: V2Engine, name: str, arguments: dict, *, dry_run: bool = False) -> dict:
    result = call(engine, name, arguments, dry_run=dry_run)
    if result.get("code") != "ok":
        raise RuntimeError(f"{name}: {result.get('code')}: {result.get('message')} {result.get('data')}")
    return result.get("data", {})


def state_names(snapshot: dict) -> list[str]:
    return [str(item.get("name")) for item in snapshot.get("states", [])]


root = Path(tempfile.mkdtemp(prefix="g39-animation-nested-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g25-project", project)
    with V2Engine(exe=args.exe, project=project, token="g39") as engine:
        tool(engine, "scene.open", {"path": "res://g25_tree.tscn"})
        node = "/root/Main/AnimationTree"

        added = tool(
            engine,
            "animation.tree_graph",
            {"node": node, "action": "state.add", "state": "Locomotion", "kind": "state_machine", "position": [100, 100]},
        )
        check("nested state machine added", added.get("kind") == "state_machine", str(added))
        check("root exposes Locomotion", "Locomotion" in state_names(added.get("state_machine_root", {})), str(added))

        inner = tool(
            engine,
            "animation.tree_graph",
            {"node": node, "action": "state.add", "state": "Run", "kind": "animation", "animation": "walk", "machine_path": "Locomotion", "position": [0, 0]},
        )
        check("nested animation state added", inner.get("machine_path") == "Locomotion", str(inner))
        check("nested machine contains Run", "Run" in state_names(inner.get("state_machine", {})), str(inner))
        check("nested edit keeps root Locomotion", "Locomotion" in state_names(inner.get("state_machine_root", {})), str(inner))
        check("nested animation name is set", any(item.get("name") == "Run" and item.get("animation") == "walk" for item in inner.get("state_machine", {}).get("states", [])), str(inner))

        blend = tool(
            engine,
            "animation.tree_graph",
            {"node": node, "action": "state.add", "state": "Blend", "kind": "blend_tree", "machine_path": "Locomotion", "position": [200, 0]},
        )
        check("blend tree state added", blend.get("kind") == "blend_tree", str(blend))
        check("nested machine contains Blend", "Blend" in state_names(blend.get("state_machine", {})), str(blend))

        linked = tool(
            engine,
            "animation.tree_graph",
            {"node": node, "action": "transition.add", "machine_path": "Locomotion", "from": "Start", "to": "Run", "xfade_ms": 100},
        )
        transitions = linked.get("state_machine", {}).get("transitions", [])
        check("nested transition added", len(transitions) == 1 and transitions[0].get("from") == "Start" and transitions[0].get("to") == "Run", str(transitions))

        queried = tool(engine, "animation.tree_query", {"node": node})
        top = queried.get("state_machine", {})
        check("query still sees Locomotion", "Locomotion" in state_names(top), str(top))

        undone = tool(engine, "editor.undo", {"mode": "undo", "steps": 4})
        check("four undos apply", undone.get("applied") is True and undone.get("steps_applied") == 4, str(undone))
        after_undo = tool(engine, "animation.tree_query", {"node": node}).get("state_machine", {})
        check("undo removes nested state", "Locomotion" not in state_names(after_undo), str(after_undo))

        redone = tool(engine, "editor.undo", {"mode": "redo", "steps": 4})
        check("four redos apply", redone.get("applied") is True and redone.get("steps_applied") == 4, str(redone))
        after_redo = tool(engine, "animation.tree_query", {"node": node}).get("state_machine", {})
        check("redo restores nested state", "Locomotion" in state_names(after_redo), str(after_redo))

        missing = call(
            engine,
            "animation.tree_graph",
            {"node": node, "action": "state.add", "state": "Nope", "machine_path": "MissingMachine"},
        )
        check("missing nested path is not_found", missing.get("code") == "not_found", str(missing))
        not_nested = call(
            engine,
            "animation.tree_graph",
            {"node": node, "action": "state.add", "state": "Nope", "machine_path": "Idle"},
        )
        check("animation state is not a machine", not_nested.get("code") == "not_found", str(not_nested))

        wrong_kind = call(
            engine,
            "animation.tree_graph",
            {"node": node, "action": "state.add", "state": "Nope", "kind": "bogus"},
        )
        check("bad kind is invalid_params", wrong_kind.get("code") == "invalid_params", str(wrong_kind))
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G39_RESULT passed={passed} failed={failed}")
sys.exit(1 if failed else 0)
