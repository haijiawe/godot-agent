"""G30 AnimationTree transition endpoint changes.

The state machine starts with Idle -> Walk and Walk -> Idle. This test adds a
Jump state, moves endpoints with `transition.set`, checks condition/xfade are
preserved, checks duplicate endpoint rejection, and verifies undo/redo.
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


def call(engine: V2Engine, arguments: dict, *, dry_run: bool = False) -> dict:
    reply = engine.call(
        "tools/call",
        {"name": "animation.tree_graph", "arguments": arguments, "dry_run": dry_run},
    )
    if "error" in reply:
        return {"code": "rpc_error", "message": str(reply["error"]), "data": {}}
    return reply.get("result", {}).get("structuredContent", {})


def graph(engine: V2Engine, arguments: dict, *, dry_run: bool = False) -> dict:
    result = call(engine, arguments, dry_run=dry_run)
    if result.get("code") != "ok":
        raise RuntimeError(f"animation.tree_graph: {result.get('code')}: {result.get('message')} {result.get('data')}")
    return result.get("data", {})


def transitions(engine: V2Engine) -> list[dict]:
    data = engine.tool("animation.tree_query", {"node": "/root/Main/AnimationTree"})["data"]
    return data.get("state_machine", {}).get("transitions", [])


root = Path(tempfile.mkdtemp(prefix="g30-transition-endpoints-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g25-project", project)
    with V2Engine(exe=args.exe, project=project, token="g30") as engine:
        names = {tool["name"] for tool in engine.call("tools/list", {})["result"]["tools"]}
        check("tool count stays at least 59", len(names) >= 59, len(names))
        check("animation.tree_graph is present", "animation.tree_graph" in names, sorted(names))

        opened = engine.tool("scene.open", {"path": "res://g25_tree.tscn"})
        check("scene opens", str(opened.get("data", {}).get("path", "")).endswith("g25_tree.tscn"), str(opened))

        graph(engine, {"node": "/root/Main/AnimationTree", "action": "state.add", "state": "Jump", "animation": "idle"})
        initial = transitions(engine)
        check("initial transition count is two", len(initial) == 2, str(initial))
        check("initial first transition is Idle to Walk", (initial[0].get("from"), initial[0].get("to")) == ("Idle", "Walk"), str(initial))
        check("initial first transition keeps go condition", initial[0].get("advance_condition") == "go", str(initial))

        dry = graph(
            engine,
            {"node": "/root/Main/AnimationTree", "action": "transition.set", "index": 0, "from": "Idle", "to": "Jump"},
            dry_run=True,
        )
        check("dry endpoint move reports change", dry.get("would_change") is True, str(dry))
        check("dry endpoint move keeps live from", transitions(engine)[0].get("to") == "Walk", str(transitions(engine)))

        moved = graph(
            engine,
            {"node": "/root/Main/AnimationTree", "action": "transition.set", "index": 0, "from": "Idle", "to": "Jump"},
        )
        check("endpoint move reports set", moved.get("set") is True, str(moved))
        check("endpoint move reports changed flag", moved.get("endpoints_changed") is True, str(moved))
        live = transitions(engine)
        check("endpoint move updates first transition", (live[0].get("from"), live[0].get("to")) == ("Idle", "Jump"), str(live))
        check("endpoint move keeps index order", (live[1].get("from"), live[1].get("to")) == ("Walk", "Idle"), str(live))
        check("endpoint move preserves condition", live[0].get("advance_condition") == "go", str(live))
        check("endpoint move preserves xfade", abs(live[0].get("xfade_time", 0.0) - 0.2) < 1e-6, str(live))

        moved_second = graph(
            engine,
            {"node": "/root/Main/AnimationTree", "action": "transition.set", "index": 1, "from": "Jump", "to": "Idle"},
        )
        check("second endpoint move reports set", moved_second.get("set") is True, str(moved_second))
        live = transitions(engine)
        check("second endpoint move updates second transition", (live[1].get("from"), live[1].get("to")) == ("Jump", "Idle"), str(live))
        check("second endpoint move keeps first transition", (live[0].get("from"), live[0].get("to")) == ("Idle", "Jump"), str(live))

        duplicate = call(
            engine,
            {"node": "/root/Main/AnimationTree", "action": "transition.set", "index": 1, "from": "Idle", "to": "Jump"},
        )
        check("duplicate endpoints are rejected", duplicate.get("code") == "conflict", str(duplicate))
        check("duplicate rejection keeps order", [(t.get("from"), t.get("to")) for t in transitions(engine)] == [("Idle", "Jump"), ("Jump", "Idle")], str(transitions(engine)))

        only_from = call(
            engine,
            {"node": "/root/Main/AnimationTree", "action": "transition.set", "index": 0, "from": "Idle"},
        )
        check("only from is rejected", only_from.get("code") == "invalid_params", str(only_from))
        missing = call(
            engine,
            {"node": "/root/Main/AnimationTree", "action": "transition.set", "index": 0, "from": "Idle", "to": "Nope"},
        )
        check("missing endpoint is rejected", missing.get("code") == "not_found", str(missing))
        bad_index = call(
            engine,
            {"node": "/root/Main/AnimationTree", "action": "transition.set", "index": 9, "from": "Idle", "to": "Jump"},
        )
        check("bad index is rejected", bad_index.get("code") == "invalid_params", str(bad_index))

        engine.tool("editor.undo", {"mode": "undo", "steps": 2, "agent_only": True})
        undone = transitions(engine)
        check("undo restores first transition", (undone[0].get("from"), undone[0].get("to")) == ("Idle", "Walk"), str(undone))
        check("undo restores second transition", (undone[1].get("from"), undone[1].get("to")) == ("Walk", "Idle"), str(undone))

        engine.tool("editor.undo", {"mode": "redo", "steps": 2, "agent_only": True})
        redone = transitions(engine)
        check("redo restores first transition", (redone[0].get("from"), redone[0].get("to")) == ("Idle", "Jump"), str(redone))
        check("redo restores second transition", (redone[1].get("from"), redone[1].get("to")) == ("Jump", "Idle"), str(redone))
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G30_RESULT passed={passed} failed={failed}")
sys.exit(0 if failed == 0 else 1)
