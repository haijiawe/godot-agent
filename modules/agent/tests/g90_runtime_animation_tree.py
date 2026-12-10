#!/usr/bin/env python3
"""G90: live AnimationTree parameters and state-machine control.

The G89 fixture now carries a state-machine tree and a blend-tree tree. The
test starts a real debug game and verifies tree snapshots, confirmation gates,
parameter write/readback, and start/travel/next/stop.
"""

from __future__ import annotations

import argparse
import shutil
import sys
import tempfile
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402


def structured(engine: V2Engine, name: str, args: dict, *, dry_run: bool = False, confirm: bool = False) -> dict:
    params: dict = {"name": name, "arguments": args, "dry_run": dry_run}
    if confirm:
        params["confirm"] = True
    reply = engine.call("tools/call", params)
    if "error" in reply:
        raise RuntimeError(f"{name}: {reply['error']}")
    return reply["result"]["structuredContent"]


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    args = parser.parse_args()

    root = Path(tempfile.mkdtemp(prefix="g90-animation-tree-"))
    project = root / "project"
    failures: list[str] = []
    checks = 0

    def check(name: str, condition: bool, detail: object = "") -> None:
        nonlocal checks
        checks += 1
        if not condition:
            failures.append(f"{name}: {detail}")

    try:
        shutil.copytree(REPO / "tests" / "fixtures" / "g89-project", project,
                        ignore=shutil.ignore_patterns(".godot", "*.uid"))

        with V2Engine(exe=args.exe, project=project, token="g90tree") as engine:
            print(f"EDITOR_LOG={engine.log_path}")
            names = {item["name"] for item in engine.call("tools/list", {})["result"]["tools"]}
            check("runtime.animation is visible", "runtime.animation" in names, sorted(names)[:8])

            started = engine.tool("runtime.run", {
                "action": "start", "scene": "res://g89_game.tscn",
                "ready_marker": "G89_GAME_READY", "timeout_ms": 30000,
            })
            run_id = str(started.get("data", {}).get("run_id", ""))
            check("game started", bool(run_id), started)
            status = ""
            deadline = time.monotonic() + 30.0
            while time.monotonic() < deadline:
                queried = engine.tool("runtime.run", {"action": "query", "run_id": run_id})
                status = str(queried.get("data", {}).get("status", ""))
                if status == "ready":
                    break
                if status in {"exited", "stopped", "timeout"}:
                    break
                time.sleep(0.1)
            check("game reached ready", status == "ready", status)

            tree_state = structured(engine, "runtime.animation", {"run_id": run_id, "action": "tree_state"})
            trees = tree_state.get("data", {}).get("trees", [])
            tree = next((item for item in trees if item.get("name") == "Tree"), {})
            params_tree = next((item for item in trees if item.get("name") == "ParamTree"), {})
            check("tree_state lists both trees", bool(tree) and bool(params_tree), trees)
            check("state machine is active", tree.get("active") is True, tree)
            check("state machine root type", tree.get("root_type") == "AnimationNodeStateMachine", tree)
            check("state machine lists Idle/Move",
                  set(tree.get("states", [])) >= {"Idle", "Move"}, tree.get("states"))
            playback = tree.get("playback", {})
            check("state machine playback snapshot", isinstance(playback, dict) and "current" in playback, playback)

            params = params_tree.get("parameters", {})
            blend_key = next((key for key in params if key.endswith("blend_amount")), "")
            check("blend tree exposes blend_amount", bool(blend_key), params)
            check("tree_state needs no confirmation", tree_state.get("ok") is True, tree_state)

            set_args = {"run_id": run_id, "action": "tree_set", "tree": "/root/G89Game/Tree", "active": False}
            set_dry = structured(engine, "runtime.animation", set_args, dry_run=True)
            check("tree_set dry run", set_dry.get("ok") and set_dry.get("data", {}).get("would_set") is True, set_dry)
            check("tree_set dry run reports change", set_dry.get("data", {}).get("changed") is True, set_dry)
            check("tree_set dry run keeps active", set_dry.get("data", {}).get("before", {}).get("active") is True, set_dry)

            set_denied = structured(engine, "runtime.animation", set_args)
            check("tree_set needs confirmation", set_denied.get("code") == "confirmation_required", set_denied)

            set_off = structured(engine, "runtime.animation", set_args, confirm=True)
            check("tree_set places active=false",
                  set_off.get("ok") and set_off.get("data", {}).get("after", {}).get("active") is False, set_off)

            inactive_start = structured(engine, "runtime.animation", {
                "run_id": run_id, "action": "tree_start", "tree": "/root/G89Game/Tree", "state": "Idle",
            }, confirm=True)
            check("inactive tree rejects control", inactive_start.get("code") == "precondition_failed", inactive_start)

            set_on = structured(engine, "runtime.animation", {
                "run_id": run_id, "action": "tree_set", "tree": "/root/G89Game/Tree", "active": True,
            }, confirm=True)
            check("tree_set restores active", set_on.get("ok") and set_on.get("data", {}).get("after", {}).get("active") is True, set_on)

            start_args = {"run_id": run_id, "action": "tree_start", "tree": "/root/G89Game/Tree",
                          "state": "Idle", "reset": True}
            start_dry = structured(engine, "runtime.animation", start_args, dry_run=True)
            check("tree_start dry run", start_dry.get("ok") and start_dry.get("data", {}).get("would_start") is True, start_dry)
            start_denied = structured(engine, "runtime.animation", start_args)
            check("tree_start needs confirmation", start_denied.get("code") == "confirmation_required", start_denied)
            started_ok = structured(engine, "runtime.animation", start_args, confirm=True)
            check("tree_start applies", started_ok.get("ok") and started_ok.get("data", {}).get("started") is True, started_ok)
            check("tree_start lands on Idle",
                  started_ok.get("data", {}).get("after", {}).get("playback", {}).get("current") == "Idle", started_ok)

            travel = structured(engine, "runtime.animation", {
                "run_id": run_id, "action": "tree_travel", "tree": "/root/G89Game/Tree",
                "state": "Move", "reset_on_teleport": True,
            }, confirm=True)
            travel_playback = travel.get("data", {}).get("after", {}).get("playback", {})
            check("tree_travel applies", travel.get("ok") and travel.get("data", {}).get("traveled") is True, travel)
            check("tree_travel targets Move",
                  travel_playback.get("current") == "Move" or "Move" in travel_playback.get("travel_path", []),
                  travel_playback)

            stepped = structured(engine, "runtime.animation", {
                "run_id": run_id, "action": "tree_next", "tree": "/root/G89Game/Tree",
            }, confirm=True)
            check("tree_next applies", stepped.get("ok") and stepped.get("data", {}).get("stepped") is True, stepped)

            stopped = structured(engine, "runtime.animation", {
                "run_id": run_id, "action": "tree_stop", "tree": "/root/G89Game/Tree",
            }, confirm=True)
            check("tree_stop applies", stopped.get("ok") and stopped.get("data", {}).get("stopped") is True, stopped)
            check("tree_stop clears playing", stopped.get("data", {}).get("after", {}).get("playback", {}).get("playing") is False, stopped)

            if blend_key:
                blend_args = {"run_id": run_id, "action": "tree_set", "tree": "/root/G89Game/ParamTree",
                              "parameters": {blend_key: 0.75}}
                blend_dry = structured(engine, "runtime.animation", blend_args, dry_run=True)
                check("tree parameter dry run", blend_dry.get("ok") and blend_dry.get("data", {}).get("would_set") is True, blend_dry)
                blend_denied = structured(engine, "runtime.animation", blend_args)
                check("tree parameter needs confirmation", blend_denied.get("code") == "confirmation_required", blend_denied)
                blend_set = structured(engine, "runtime.animation", blend_args, confirm=True)
                after_params = blend_set.get("data", {}).get("after", {}).get("parameters", {})
                check("tree parameter applies", blend_set.get("ok") and blend_set.get("data", {}).get("applied") is True, blend_set)
                check("tree parameter reads back", abs(float(after_params.get(blend_key, -1)) - 0.75) < 0.01, after_params)

            missing = structured(engine, "runtime.animation", {
                "run_id": run_id, "action": "tree_set", "tree": "/root/G89Game/ParamTree",
                "parameters": {"Nope": 1.0},
            }, confirm=True)
            check("unknown tree parameter is rejected", missing.get("code") == "not_found", missing)

            bad_node = structured(engine, "runtime.animation", {
                "run_id": run_id, "action": "tree_start", "tree": "/root/G89Game/Marker",
                "state": "Idle",
            }, confirm=True)
            check("non-tree node is rejected", bad_node.get("code") == "invalid_params", bad_node)

            engine.tool("runtime.run", {"action": "query", "run_id": run_id, "stop": True})
    finally:
        shutil.rmtree(root, ignore_errors=True)

    print(f"G90 runtime animation tree checks={checks} failures={len(failures)}")
    for failure in failures:
        print(f"FAIL {failure}")
    return 0 if not failures else 1


if __name__ == "__main__":
    raise SystemExit(main())
