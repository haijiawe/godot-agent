"""G46 AnimationTree BlendTree node and connection editing.

G45 adds task retention; G46 extends animation.tree_graph beyond the root state
machine: a BlendTree stored as a state can add/remove animation and blend nodes,
connect them to its output, move them and edit their animation. Every action is
one undo step and the edited graph survives save/reopen.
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


def call(engine: V2Engine, name: str, arguments: dict, *, dry_run: bool = False, confirm: bool = False) -> dict:
    params = {"name": name, "arguments": arguments, "dry_run": dry_run}
    if confirm:
        params["confirm"] = True
    reply = engine.call("tools/call", params)
    if "error" in reply:
        return {"code": "rpc_error", "message": str(reply["error"]), "data": {}}
    return reply.get("result", {}).get("structuredContent", {})


def tool(engine: V2Engine, name: str, arguments: dict, *, dry_run: bool = False, confirm: bool = False) -> dict:
    result = call(engine, name, arguments, dry_run=dry_run, confirm=confirm)
    if result.get("code") != "ok":
        raise RuntimeError(f"{name}: {result.get('code')}: {result.get('message')} {result.get('data')}")
    return result.get("data", {})


def query(engine: V2Engine, state: str = '') -> dict:
    args = {'node': '/root/Main/AnimationTree'}
    if state:
        args['state'] = state
    return tool(engine, 'animation.tree_query', args)


def blend_query(engine: V2Engine) -> dict:
    return query(engine, 'Locomotion')


def states(snapshot: dict) -> dict[str, dict]:
    machine = snapshot.get("state_machine", {})
    return {item.get("name"): item for item in machine.get("states", [])}


def blend(snapshot: dict) -> dict:
    return snapshot.get("blend_tree", {})


def blend_nodes(snapshot: dict) -> dict[str, dict]:
    return {item.get("name"): item for item in blend(snapshot).get("nodes", [])}


def connections(snapshot: dict) -> list[dict]:
    return blend(snapshot).get("connections", [])


def graph(engine: V2Engine, action: str, *, dry_run: bool = False, **arguments) -> dict:
    return tool(engine, 'animation.tree_graph', {'node': '/root/Main/AnimationTree', 'action': action, **arguments}, dry_run=dry_run)


def graph_error(engine: V2Engine, action: str, **arguments) -> dict:
    return call(engine, "animation.tree_graph", {"node": "/root/Main/AnimationTree", "action": action, **arguments})


root = Path(tempfile.mkdtemp(prefix="g46-blend-tree-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g25-project", project)
    with V2Engine(exe=args.exe, project=project, token="g46") as engine:
        opened = tool(engine, "scene.open", {"path": "res://g25_tree.tscn"})
        check("scene opens", opened.get("path", "").endswith("g25_tree.tscn"), str(opened))
        initial = query(engine)
        check("initial state count", len(states(initial)) == 4, str(states(initial)))

        added_state = graph(engine, "state.add", state="Locomotion", kind="blend_tree", position=[500, 300])
        check("blend tree state is added", added_state.get("added") is True, str(added_state))
        check("state reports blend tree type", states(query(engine))["Locomotion"].get("type") == "AnimationNodeBlendTree", str(states(query(engine))))

        dry = graph(engine, "blend.add", state="Locomotion", name="Idle", kind="animation", animation="idle", position=[0, 0], dry_run=True)
        check("blend.add dry-run reports change", dry.get("would_change") is True and dry.get("dry_run") is True, str(dry))
        check("dry-run returns no live nodes", len(blend_nodes(blend_query(engine))) == 0, str(blend_nodes(blend_query(engine))))

        added = graph(engine, "blend.add", state="Locomotion", name="Idle", kind="animation", animation="idle", position=[0, 0])
        check("blend.add creates animation node", "Idle" in blend_nodes(added), str(added))
        check("blend.add reports kind", blend_nodes(added)["Idle"].get("kind") == "animation", str(blend_nodes(added)))
        check("blend.add reports animation", blend_nodes(added)["Idle"].get("animation") == "idle", str(blend_nodes(added)))
        check("blend.add reports position", blend_nodes(added)["Idle"].get("position") == [0.0, 0.0], str(blend_nodes(added)))

        graph(engine, "blend.add", state="Locomotion", name="Walk", kind="animation", animation="walk", position=[0, 120])
        graph(engine, "blend.add", state="Locomotion", name="Mix", kind="blend2", position=[320, 60])
        after_add = blend_query(engine)
        check("three blend nodes exist", len(blend_nodes(after_add)) == 3, str(blend_nodes(after_add)))
        check("blend2 reports two inputs", blend_nodes(after_add)["Mix"].get("input_count") == 2, str(blend_nodes(after_add)["Mix"]))

        graph(engine, "blend.connect", state="Locomotion", **{"from": "Idle", "to": "Mix", "port": 0})
        graph(engine, "blend.connect", state="Locomotion", **{"from": "Walk", "to": "Mix", "port": 1})
        graph(engine, "blend.connect", state="Locomotion", **{"from": "Mix", "to": "output", "port": 0})
        wired = blend_query(engine)
        check("three connections exist", len(connections(wired)) == 3, str(connections(wired)))
        check("Idle feeds Mix port 0", {"from": "Idle", "to": "Mix", "port": 0} in connections(wired), str(connections(wired)))
        check("Walk feeds Mix port 1", {"from": "Walk", "to": "Mix", "port": 1} in connections(wired), str(connections(wired)))
        check("Mix feeds output", {"from": "Mix", "to": "output", "port": 0} in connections(wired), str(connections(wired)))

        duplicate = graph_error(engine, "blend.connect", state="Locomotion", **{"from": "Idle", "to": "Mix", "port": 0})
        check("duplicate connection is conflict", duplicate.get("code") == "conflict" and duplicate.get("data", {}).get("reason") == "connection_exists", str(duplicate))
        same = graph_error(engine, "blend.connect", state="Locomotion", **{"from": "Mix", "to": "Mix", "port": 0})
        check("self connection is conflict", same.get("code") == "conflict" and same.get("data", {}).get("reason") == "same_node", str(same))
        bad_port = graph_error(engine, "blend.connect", state="Locomotion", **{"from": "Idle", "to": "Mix", "port": 64})
        check("out-of-range port is conflict", bad_port.get("code") == "conflict" and bad_port.get("data", {}).get("reason") == "no_input_index", str(bad_port))
        missing_from = graph_error(engine, "blend.connect", state="Locomotion", **{"from": "Missing", "to": "Mix", "port": 0})
        check("missing source is conflict", missing_from.get("code") == "conflict", str(missing_from))

        changed = graph(engine, "blend.set", state="Locomotion", name="Idle", animation="walk")
        check("blend.set changes animation", blend_nodes(changed)["Idle"].get("animation") == "walk", str(blend_nodes(changed)))
        moved = graph(engine, "blend.move", state="Locomotion", name="Mix", position=[640, 180])
        check("blend.move changes position", blend_nodes(moved)["Mix"].get("position") == [640.0, 180.0], str(blend_nodes(moved)))

        disconnected = graph(engine, "blend.disconnect", state="Locomotion", to="Mix", port=1)
        check("blend.disconnect reports disconnection", disconnected.get("disconnected") is True, str(disconnected))
        check("blend.disconnect removes one connection", len(connections(blend_query(engine))) == 2, str(connections(blend_query(engine))))
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        check("undo restores disconnected connection", len(connections(blend_query(engine))) == 3, str(connections(blend_query(engine))))
        engine.tool("editor.undo", {"mode": "redo", "steps": 1, "agent_only": True})
        check("redo disconnects again", len(connections(blend_query(engine))) == 2, str(connections(blend_query(engine))))

        graph(engine, "blend.disconnect", state="Locomotion", to="output", port=0)
        output_cut = blend_query(engine)
        check("blend.disconnect can cut the output link", len(connections(output_cut)) == 1 and {"from": "Mix", "to": "output", "port": 0} not in connections(output_cut), str(connections(output_cut)))
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        check("undo restores the output link", len(connections(blend_query(engine))) == 2, str(connections(blend_query(engine))))
        engine.tool("editor.undo", {"mode": "redo", "steps": 1, "agent_only": True})
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})

        graph(engine, "blend.connect", state="Locomotion", **{"from": "Walk", "to": "Mix", "port": 1})
        graph(engine, "blend.remove", state="Locomotion", name="Walk")
        removed = blend_query(engine)
        check("blend.remove drops node", "Walk" not in blend_nodes(removed), str(blend_nodes(removed)))
        check("blend.remove clears its connections", len(connections(removed)) == 2, str(connections(removed)))
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        restored = blend_query(engine)
        check("undo restores removed node", "Walk" in blend_nodes(restored), str(blend_nodes(restored)))
        check("undo restores removed connections", len(connections(restored)) == 3, str(connections(restored)))

        bad_state = graph_error(engine, "blend.add", state="Missing", name="X")
        check("missing blend state is not_found", bad_state.get("code") == "not_found", str(bad_state))
        non_blend = graph_error(engine, "blend.add", state="Idle", name="X")
        check("non-blend state is precondition_failed", non_blend.get("code") == "precondition_failed", str(non_blend))
        duplicate_node = graph_error(engine, "blend.add", state="Locomotion", name="Idle", kind="animation", animation="idle")
        check("duplicate node is conflict", duplicate_node.get("code") == "conflict", str(duplicate_node))
        reserved = graph_error(engine, "blend.add", state="Locomotion", name="output", kind="blend2")
        check("output name is invalid", reserved.get("code") == "invalid_params", str(reserved))
        slash = graph_error(engine, "blend.add", state="Locomotion", name="A/B", kind="blend2")
        check("slash name is invalid", slash.get("code") == "invalid_params", str(slash))
        unknown_kind = graph_error(engine, "blend.add", state="Locomotion", name="X", kind="bogus")
        check("unknown kind is invalid", unknown_kind.get("code") == "invalid_params", str(unknown_kind))
        no_animation = graph_error(engine, "blend.add", state="Locomotion", name="X", kind="animation")
        check("animation node needs animation", no_animation.get("code") == "invalid_params", str(no_animation))
        no_position = graph_error(engine, "blend.move", state="Locomotion", name="Mix")
        check("blend.move needs position", no_position.get("code") == "invalid_params", str(no_position))
        empty_set = graph_error(engine, "blend.set", state="Locomotion", name="Mix")
        check("blend.set needs a field", empty_set.get("code") == "invalid_params", str(empty_set))
        missing_disconnect = graph_error(engine, "blend.disconnect", state="Locomotion", to="Mix", port=64)
        check("missing connection is not_found", missing_disconnect.get("code") == "not_found", str(missing_disconnect))

        tool(engine, "scene.save", {"path": "res://g46_saved.tscn", "overwrite": False}, confirm=True)
        tool(engine, "scene.open", {"path": "res://g46_saved.tscn"})
        saved = blend_query(engine)
        saved_nodes = blend_nodes(saved)
        check("saved scene keeps blend tree state", "Locomotion" in states(saved), str(states(saved)))
        check("saved scene keeps blend nodes", {"Idle", "Walk", "Mix"}.issubset(saved_nodes), str(saved_nodes))
        check("saved scene keeps connections", len(connections(saved)) == 3, str(connections(saved)))
        check("saved scene keeps animation", saved_nodes["Idle"].get("animation") == "walk", str(saved_nodes["Idle"]))
        check("saved scene keeps position", saved_nodes["Mix"].get("position") == [640.0, 180.0], str(saved_nodes["Mix"]))
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G46_RESULT passed={passed} failed={failed}")
sys.exit(1 if failed else 0)
