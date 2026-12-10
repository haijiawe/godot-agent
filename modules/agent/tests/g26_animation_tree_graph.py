"""G26 AnimationTree graph editing.

The test copies the G25 fixture to a temp directory. It edits the state machine
through animation.tree_graph, verifies the live tree and the returned snapshot,
then checks undo/redo and save/reopen persistence.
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
    reply = engine.call(
        "tools/call",
        {"name": name, "arguments": arguments, "dry_run": dry_run},
    )
    if "error" in reply:
        return {"code": "rpc_error", "message": str(reply["error"]), "data": {}}
    return reply.get("result", {}).get("structuredContent", {})


def tool(engine: V2Engine, name: str, arguments: dict, *, dry_run: bool = False) -> dict:
    result = call(engine, name, arguments, dry_run=dry_run)
    if result.get("code") != "ok":
        raise RuntimeError(f"{name}: {result.get('code')}: {result.get('message')} {result.get('data')}")
    return result.get("data", {})


def query(engine: V2Engine) -> dict:
    return tool(engine, "animation.tree_query", {"node": "/root/Main/AnimationTree"})


def states(snapshot: dict) -> dict[str, dict]:
    machine = snapshot.get("state_machine", {})
    return {item.get("name"): item for item in machine.get("states", [])}


def transitions(snapshot: dict) -> list[dict]:
    return snapshot.get("state_machine", {}).get("transitions", [])


def find_transition(snapshot: dict, source: str, target: str) -> dict:
    for item in transitions(snapshot):
        if item.get("from") == source and item.get("to") == target:
            return item
    return {}


root = Path(tempfile.mkdtemp(prefix="g26-animation-graph-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g25-project", project)
    with V2Engine(exe=args.exe, project=project, token="g26") as engine:
        opened = tool(engine, "scene.open", {"path": "res://g25_tree.tscn"})
        check("scene opens", opened.get("path", "").endswith("g25_tree.tscn"), str(opened))
        version = tool(engine, "scene.query", {"root": "/root/Main", "depth": 1}).get("scene_version")
        initial = query(engine)
        check("initial state count", len(states(initial)) == 4, str(states(initial)))
        check("initial transition count", len(transitions(initial)) == 2, str(transitions(initial)))
        check("initial tree is active", initial.get("active") is True, str(initial))

        dry_add = tool(
            engine,
            "animation.tree_graph",
            {
                "node": "/root/Main/AnimationTree",
                "action": "state.add",
                "state": "Jump",
                "animation": "idle",
                "position": [500, 100],
            },
            dry_run=True,
        )
        check("state.add dry run reports would change", dry_add.get("would_change") is True, str(dry_add))
        check("state.add dry run returns proposed state", "Jump" in states(dry_add), str(dry_add))
        check("state.add dry run keeps live tree", "Jump" not in states(query(engine)), str(query(engine)))
        check(
            "state.add dry run leaves scene version",
            tool(engine, "scene.query", {"root": "/root/Main", "depth": 1}).get("scene_version") == version,
        )

        added = tool(
            engine,
            "animation.tree_graph",
            {
                "node": "/root/Main/AnimationTree",
                "action": "state.add",
                "state": "Jump",
                "animation": "idle",
                "position": [500, 100],
            },
        )
        check("state.add reports added", added.get("added") is True, str(added))
        check("state.add reports undo", added.get("undo_recorded") is True and added.get("undo_seq", 0) > 0, str(added))
        after_add = query(engine)
        check("state.add is visible", "Jump" in states(after_add), str(after_add))
        check("state.add carries animation", states(after_add)["Jump"].get("animation") == "idle", str(states(after_add)["Jump"]))
        check("state.add carries position", states(after_add)["Jump"].get("position") == [500.0, 100.0], str(states(after_add)["Jump"]))
        check("state.add keeps tree active", after_add.get("active") is True, str(after_add))
        version_after_add = tool(engine, "scene.query", {"root": "/root/Main", "depth": 1}).get("scene_version")
        check("state.add bumps scene version", version_after_add > version, str(version_after_add))
        check("state.add snapshot keeps transition count", len(transitions(added)) == 2, str(transitions(added)))

        duplicate = call(
            engine,
            "animation.tree_graph",
            {"node": "/root/Main/AnimationTree", "action": "state.add", "state": "Jump"},
        )
        check("duplicate state is conflict", duplicate.get("code") == "conflict", str(duplicate))
        reserved = call(
            engine,
            "animation.tree_graph",
            {"node": "/root/Main/AnimationTree", "action": "state.add", "state": "Start"},
        )
        check("reserved state add is invalid", reserved.get("code") == "invalid_params", str(reserved))
        missing_animation = call(
            engine,
            "animation.tree_graph",
            {"node": "/root/Main/AnimationTree", "action": "state.add", "state": "Ghost", "animation": "missing"},
        )
        check("state.add missing animation is not_found", missing_animation.get("code") == "not_found", str(missing_animation))
        check("state.add missing animation leaves tree", "Ghost" not in states(query(engine)), str(states(query(engine))))

        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        undone = query(engine)
        check("undo removes added state", "Jump" not in states(undone), str(undone))
        engine.tool("editor.undo", {"mode": "redo", "steps": 1, "agent_only": True})
        redone = query(engine)
        check("redo restores added state", "Jump" in states(redone), str(redone))
        check("redo restores animation", states(redone)["Jump"].get("animation") == "idle", str(states(redone)["Jump"]))

        moved = tool(
            engine,
            "animation.tree_graph",
            {"node": "/root/Main/AnimationTree", "action": "state.set", "state": "Jump", "animation": "walk", "position": [640, 140]},
        )
        check("state.set reports set", moved.get("set") is True, str(moved))
        moved_live = query(engine)
        check("state.set updates animation", states(moved_live)["Jump"].get("animation") == "walk", str(states(moved_live)["Jump"]))
        check("state.set updates position", states(moved_live)["Jump"].get("position") == [640.0, 140.0], str(states(moved_live)["Jump"]))
        empty_set = call(
            engine,
            "animation.tree_graph",
            {"node": "/root/Main/AnimationTree", "action": "state.set", "state": "Jump"},
        )
        check("state.set without fields is invalid", empty_set.get("code") == "invalid_params", str(empty_set))
        not_animation = call(
            engine,
            "animation.tree_graph",
            {"node": "/root/Main/AnimationTree", "action": "state.set", "state": "End", "animation": "idle"},
        )
        check("state.set non-animation node is invalid", not_animation.get("code") == "invalid_params", str(not_animation))

        dry_transition = tool(
            engine,
            "animation.tree_graph",
            {
                "node": "/root/Main/AnimationTree",
                "action": "transition.add",
                "from": "Idle",
                "to": "Jump",
                "advance_condition": "jump",
                "switch_mode": "sync",
                "advance_mode": "auto",
                "xfade_ms": 250,
                "priority": 2,
                "reset": False,
                "break_loop_at_end": True,
            },
            dry_run=True,
        )
        check("transition.add dry run reports change", dry_transition.get("would_change") is True, str(dry_transition))
        check("transition.add dry run keeps live count", len(transitions(query(engine))) == 2, str(transitions(query(engine))))

        transition_added = tool(
            engine,
            "animation.tree_graph",
            {
                "node": "/root/Main/AnimationTree",
                "action": "transition.add",
                "from": "Idle",
                "to": "Jump",
                "advance_condition": "jump",
                "switch_mode": "sync",
                "advance_mode": "auto",
                "xfade_ms": 250,
                "priority": 2,
                "reset": False,
                "break_loop_at_end": True,
            },
        )
        check("transition.add reports index", transition_added.get("transition_index") == 2, str(transition_added))
        after_transition = query(engine)
        check("transition.add increases count", len(transitions(after_transition)) == 3, str(transitions(after_transition)))
        added_transition = find_transition(after_transition, "Idle", "Jump")
        check("transition.add sets from/to", bool(added_transition), str(transitions(after_transition)))
        check("transition.add sets condition", added_transition.get("advance_condition") == "jump", str(added_transition))
        check("transition.add sets sync mode", added_transition.get("switch_mode") == "sync", str(added_transition))
        check("transition.add sets auto advance", added_transition.get("advance_mode") == "auto", str(added_transition))
        check("transition.add sets xfade", abs(added_transition.get("xfade_time", 0.0) - 0.25) < 1e-6, str(added_transition))
        check("transition.add sets priority", added_transition.get("priority") == 2, str(added_transition))
        check("transition.add sets reset", added_transition.get("reset") is False, str(added_transition))
        check("transition.add sets break loop", added_transition.get("break_loop_at_end") is True, str(added_transition))

        transition_set = tool(
            engine,
            "animation.tree_graph",
            {
                "node": "/root/Main/AnimationTree",
                "action": "transition.set",
                "index": 2,
                "switch_mode": "at_end",
                "advance_condition": "jump_again",
                "xfade_ms": 500,
            },
        )
        check("transition.set reports set", transition_set.get("set") is True, str(transition_set))
        changed_transition = transitions(query(engine))[2]
        check("transition.set updates mode", changed_transition.get("switch_mode") == "at_end", str(changed_transition))
        check("transition.set updates condition", changed_transition.get("advance_condition") == "jump_again", str(changed_transition))
        check("transition.set updates xfade", abs(changed_transition.get("xfade_time", 0.0) - 0.5) < 1e-6, str(changed_transition))
        empty_transition_set = call(
            engine,
            "animation.tree_graph",
            {"node": "/root/Main/AnimationTree", "action": "transition.set", "index": 2},
        )
        check("transition.set without fields is invalid", empty_transition_set.get("code") == "invalid_params", str(empty_transition_set))
        bad_mode = call(
            engine,
            "animation.tree_graph",
            {"node": "/root/Main/AnimationTree", "action": "transition.add", "from": "Idle", "to": "Jump", "switch_mode": "bogus"},
        )
        check("transition.add bad mode is invalid", bad_mode.get("code") == "invalid_params", str(bad_mode))
        missing_endpoint = call(
            engine,
            "animation.tree_graph",
            {"node": "/root/Main/AnimationTree", "action": "transition.add", "from": "Idle", "to": "Missing"},
        )
        check("transition.add missing endpoint is not_found", missing_endpoint.get("code") == "not_found", str(missing_endpoint))
        out_of_range = call(
            engine,
            "animation.tree_graph",
            {"node": "/root/Main/AnimationTree", "action": "transition.remove", "index": 99},
        )
        check("transition.remove out of range is invalid", out_of_range.get("code") == "invalid_params", str(out_of_range))

        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        check("undo transition.set restores condition", transitions(query(engine))[2].get("advance_condition") == "jump", str(transitions(query(engine))))
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        check("undo transition.add removes transition", len(transitions(query(engine))) == 2, str(transitions(query(engine))))
        engine.tool("editor.undo", {"mode": "redo", "steps": 1, "agent_only": True})
        check("redo transition.add restores transition", len(transitions(query(engine))) == 3, str(transitions(query(engine))))
        engine.tool("editor.undo", {"mode": "redo", "steps": 1, "agent_only": True})
        check("redo transition.set restores condition", transitions(query(engine))[2].get("advance_condition") == "jump_again", str(transitions(query(engine))))

        removed = tool(
            engine,
            "animation.tree_graph",
            {"node": "/root/Main/AnimationTree", "action": "transition.remove", "index": 2},
        )
        check("transition.remove reports removed", removed.get("removed") is True, str(removed))
        check("transition.remove decreases count", len(transitions(query(engine))) == 2, str(transitions(query(engine))))
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        check("undo transition.remove restores transition", len(transitions(query(engine))) == 3, str(transitions(query(engine))))

        removed_state = tool(
            engine,
            "animation.tree_graph",
            {"node": "/root/Main/AnimationTree", "action": "state.remove", "state": "Jump"},
        )
        check("state.remove reports removed", removed_state.get("removed") is True, str(removed_state))
        check("state.remove hides state", "Jump" not in states(query(engine)), str(states(query(engine))))
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        check("undo state.remove restores state", "Jump" in states(query(engine)), str(states(query(engine))))
        check("undo state.remove restores animation", states(query(engine))["Jump"].get("animation") == "walk", str(states(query(engine))["Jump"]))

        engine.tool(
            "scene.save",
            {"path": "res://g25_graph_saved.tscn", "overwrite": False},
            confirm=True,
        )
        engine.tool("scene.open", {"path": "res://g25_graph_saved.tscn"})
        saved = query(engine)
        check("saved scene keeps Jump", "Jump" in states(saved), str(saved))
        check("saved scene keeps transition", len(transitions(saved)) == 3, str(saved))
        check("saved scene keeps condition", find_transition(saved, "Idle", "Jump").get("advance_condition") == "jump_again", str(saved))

        bad_node = call(engine, "animation.tree_graph", {"node": "/root/Main/Missing", "action": "state.add", "state": "X"})
        check("missing node is not_found", bad_node.get("code") == "not_found", str(bad_node))
        bad_tree = call(engine, "animation.tree_graph", {"node": "/root/Main/Sprite2D", "action": "state.add", "state": "X"})
        check("non-tree node is invalid", bad_tree.get("code") == "invalid_params", str(bad_tree))
        bad_action = call(engine, "animation.tree_graph", {"node": "/root/Main/AnimationTree", "action": "bogus"})
        check("unknown graph action is invalid", bad_action.get("code") == "invalid_params", str(bad_action))
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G26 animation tree graph: {passed} passed, {failed} failed")
raise SystemExit(1 if failed else 0)
