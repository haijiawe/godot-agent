"""G25 AnimationTree query and state-machine control.

The test uses the real editor binary and the external NDJSON bridge. The
fixture is copied to a temp directory so the checked-in scene stays untouched.
AnimationTree control is runtime preview state: it must not create undo
entries or change the scene version.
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


def query(engine: V2Engine, *, include_parameters: bool = False) -> dict:
    return tool(
        engine,
        "animation.tree_query",
        {"node": "/root/Main/AnimationTree", "include_parameters": include_parameters},
    )


root = Path(tempfile.mkdtemp(prefix="g25-animation-tree-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g25-project", project)
    with V2Engine(exe=args.exe, project=project, token="g25") as engine:
        opened = tool(engine, "scene.open", {"path": "res://g25_tree.tscn"})
        check("scene opens", opened.get("path", "").endswith("g25_tree.tscn"), str(opened))
        version = tool(engine, "scene.query", {"root": "/root/Main", "depth": 1}).get("scene_version")

        initial = query(engine)
        check("query reports node", initial.get("node") == "/root/Main/AnimationTree", str(initial))
        check("tree is active", initial.get("active") is True, str(initial))
        check("root is a state machine", initial.get("root_type") == "AnimationNodeStateMachine", str(initial))
        state_machine = initial.get("state_machine", {})
        states = [item.get("name") for item in state_machine.get("states", [])]
        check("state machine contains Idle and Walk", "Idle" in states and "Walk" in states, str(states))
        check("state machine exposes Start and End", "Start" in states and "End" in states, str(states))
        transitions = state_machine.get("transitions", [])
        check("state machine has two transitions", len(transitions) == 2, str(transitions))
        check(
            "transition carries condition and mode",
            transitions[0].get("from") == "Idle"
            and transitions[0].get("to") == "Walk"
            and transitions[0].get("advance_condition") == "go"
            and transitions[0].get("switch_mode") == "immediate",
            str(transitions),
        )
        check("state entries include animation names", any(item.get("animation") == "idle" for item in state_machine.get("states", [])), str(states))
        playback = initial.get("playback", {})
        check("initial playback is at Start", playback.get("current") == "Start", str(playback))
        check("initial playback is playing", playback.get("playing") is True, str(playback))
        check("parameters are omitted by default", initial.get("parameters_included") is False and "parameters" not in initial, str(initial))

        with_parameters = query(engine, include_parameters=True)
        check("parameters can be included", with_parameters.get("parameters_included") is True, str(with_parameters))
        check("advance condition is exposed", with_parameters.get("parameters", {}).get("parameters/conditions/go") is False, str(with_parameters))
        check("parameter count matches", with_parameters.get("parameter_count") == 1, str(with_parameters))
        check("parameters are not truncated", with_parameters.get("parameters_truncated") is False, str(with_parameters))

        missing = call(engine, "animation.tree_query", {"node": "/root/Main/Missing"})
        check("missing node is not found", missing.get("code") == "not_found", str(missing))
        wrong_node = call(engine, "animation.tree_query", {"node": "/root/Main/Sprite2D"})
        check("non-tree node is invalid", wrong_node.get("code") == "invalid_params", str(wrong_node))

        no_fields = call(engine, "animation.tree", {"node": "/root/Main/AnimationTree", "action": "set"})
        check("set without fields is invalid", no_fields.get("code") == "invalid_params", str(no_fields))
        bad_action = call(engine, "animation.tree", {"node": "/root/Main/AnimationTree", "action": "bogus"})
        check("unknown action is invalid", bad_action.get("code") == "invalid_params", str(bad_action))
        bad_active = call(engine, "animation.tree", {"node": "/root/Main/AnimationTree", "action": "set", "active": 1})
        check("active must be a bool", bad_active.get("code") == "invalid_params", str(bad_active))

        deactivated = tool(engine, "animation.tree", {"node": "/root/Main/AnimationTree", "action": "set", "active": False})
        check("deactivate reports changed", deactivated.get("changed") is True and deactivated.get("active") is False, str(deactivated))
        check("deactivate sticks", query(engine).get("active") is False, str(query(engine)))
        inactive_control = call(engine, "animation.tree", {"node": "/root/Main/AnimationTree", "action": "start", "state": "Idle"})
        check("control requires active tree", inactive_control.get("code") == "precondition_failed", str(inactive_control))

        reactivated = tool(engine, "animation.tree", {"node": "/root/Main/AnimationTree", "action": "set", "active": True})
        check("reactivate reports changed", reactivated.get("changed") is True and reactivated.get("active") is True, str(reactivated))
        check("runtime control leaves scene version", tool(engine, "scene.query", {"root": "/root/Main", "depth": 1}).get("scene_version") == version)

        dry_set = tool(
            engine,
            "animation.tree",
            {"node": "/root/Main/AnimationTree", "action": "set", "parameters": {"go": True}},
            dry_run=True,
        )
        check("set dry run reports would_set", dry_set.get("would_set") is True, str(dry_set))
        check("set dry run reports change", dry_set.get("changed") is True, str(dry_set))
        check("set dry run does not change condition", query(engine, include_parameters=True).get("parameters", {}).get("parameters/conditions/go") is False, str(query(engine, include_parameters=True)))

        set_short = tool(
            engine,
            "animation.tree",
            {"node": "/root/Main/AnimationTree", "action": "set", "parameters": {"go": True}},
        )
        check("short condition name is accepted", set_short.get("changed") is True, str(set_short))
        check("short condition name is applied", query(engine, include_parameters=True).get("parameters", {}).get("parameters/conditions/go") is True, str(query(engine, include_parameters=True)))
        set_full = tool(
            engine,
            "animation.tree",
            {"node": "/root/Main/AnimationTree", "action": "set", "parameters": {"parameters/conditions/go": False}},
        )
        check("full parameter name is accepted", set_full.get("changed") is True, str(set_full))
        check("full parameter name is applied", query(engine, include_parameters=True).get("parameters", {}).get("parameters/conditions/go") is False, str(query(engine, include_parameters=True)))

        unknown_parameter = call(
            engine,
            "animation.tree",
            {"node": "/root/Main/AnimationTree", "action": "set", "parameters": {"does_not_exist": True}},
        )
        check("unknown parameter is invalid", unknown_parameter.get("code") == "invalid_params", str(unknown_parameter))
        check(
            "unknown parameter lists available names",
            "parameters/conditions/go" in unknown_parameter.get("data", {}).get("available", []),
            str(unknown_parameter),
        )
        read_only_parameter = call(
            engine,
            "animation.tree",
            {"node": "/root/Main/AnimationTree", "action": "set", "parameters": {"parameters/playback": "x"}},
        )
        check("playback parameter is read-only", read_only_parameter.get("code") == "invalid_params", str(read_only_parameter))
        wrong_type = call(
            engine,
            "animation.tree",
            {"node": "/root/Main/AnimationTree", "action": "set", "parameters": {"go": 1}},
        )
        check("condition rejects non-bool", wrong_type.get("code") == "invalid_params", str(wrong_type))

        bad_state = call(engine, "animation.tree", {"node": "/root/Main/AnimationTree", "action": "start", "state": "Nope"})
        check("unknown state is not found", bad_state.get("code") == "not_found", str(bad_state))
        check("unknown state lists Idle", "Idle" in bad_state.get("data", {}).get("available", []), str(bad_state))

        start_dry = tool(
            engine,
            "animation.tree",
            {"node": "/root/Main/AnimationTree", "action": "start", "state": "Idle"},
            dry_run=True,
        )
        check("start dry run reports would_start", start_dry.get("would_start") is True, str(start_dry))
        check("start dry run keeps Start", query(engine).get("playback", {}).get("current") == "Start", str(query(engine)))

        started = tool(
            engine,
            "animation.tree",
            {"node": "/root/Main/AnimationTree", "action": "start", "state": "Idle"},
        )
        check("start reports started", started.get("started") is True, str(started))
        check("start moves to Idle", started.get("playback", {}).get("current") == "Idle", str(started))
        check("start keeps playing", started.get("playback", {}).get("playing") is True, str(started))
        check("query sees Idle", query(engine).get("playback", {}).get("current") == "Idle", str(query(engine)))

        travel_dry = tool(
            engine,
            "animation.tree",
            {"node": "/root/Main/AnimationTree", "action": "travel", "state": "Walk"},
            dry_run=True,
        )
        check("travel dry run reports would_travel", travel_dry.get("would_travel") is True, str(travel_dry))
        check("travel dry run keeps Idle", query(engine).get("playback", {}).get("current") == "Idle", str(query(engine)))

        traveled = tool(
            engine,
            "animation.tree",
            {"node": "/root/Main/AnimationTree", "action": "travel", "state": "Walk"},
        )
        check("travel reports traveled", traveled.get("traveled") is True, str(traveled))
        check("travel moves to Walk", traveled.get("playback", {}).get("current") == "Walk", str(traveled))
        check("query sees Walk", query(engine).get("playback", {}).get("current") == "Walk", str(query(engine)))

        stepped = tool(engine, "animation.tree", {"node": "/root/Main/AnimationTree", "action": "next"})
        check("next reports stepped", stepped.get("stepped") is True, str(stepped))

        stopped = tool(engine, "animation.tree", {"node": "/root/Main/AnimationTree", "action": "stop"})
        check("stop reports stopped", stopped.get("stopped") is True, str(stopped))
        check("stop is not playing", stopped.get("playback", {}).get("playing") is False, str(stopped))
        check("stop keeps current state", stopped.get("playback", {}).get("current") == "Walk", str(stopped))
        check("runtime control leaves scene version again", tool(engine, "scene.query", {"root": "/root/Main", "depth": 1}).get("scene_version") == version)
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G25 animation tree: {passed} passed, {failed} failed")
raise SystemExit(1 if failed else 0)
