# -*- coding: utf-8 -*-
"""G236 acceptance: playtest.run drives a real game process end to end.

The fixture is a tiny deterministic slice (640x360): hold ui_right for four
seconds, collect three coins, reach the goal, then assert the game's own
playtest_state command. This proves the agent can start a game, act, wait,
observe, and judge through one editor-side tool call instead of juggling
runtime.run/input/wait/command by hand.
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


def query_run(engine: V2Engine, run_id: str) -> dict:
    return raw(engine, "runtime.run", {"action": "query", "run_id": run_id, "stop": False})


GOOD_STEPS = [
    {"type": "command", "command": "playtest_reset", "label": "reset"},
    {"type": "input", "kind": "action", "action": "ui_right", "pressed": True, "label": "hold-right"},
    {"type": "wait", "mode": "milliseconds", "milliseconds": 4000, "timeout_ms": 8000, "label": "cross-level"},
    {"type": "input", "kind": "action", "action": "ui_right", "pressed": False, "label": "release-right"},
    {
        "type": "command",
        "command": "playtest_state",
        "expect": {"coins": 3, "at_goal": True, "done": True},
        "label": "arrived",
    },
]

BAD_STEPS = [
    {
        "type": "command",
        "command": "playtest_state",
        "expect": {"coins": 99},
        "label": "impossible-assertion",
    },
]

root = Path(tempfile.mkdtemp(prefix="g236-playtest-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g236-playtest", project,
                    ignore=shutil.ignore_patterns(".godot", "*.uid"))

    with V2Engine(exe=args.exe, project=project, token="g236playtest", headless=args.headless) as engine:
        print(f"EDITOR_LOG={engine.log_path}")
        names = {tool["name"] for tool in engine.call("tools/list", {})["result"]["tools"]}
        check("playtest.run is registered", "playtest.run" in names)

        planned = raw(engine, "playtest.run", {
            "scene": "res://main.tscn",
            "steps": GOOD_STEPS,
        }, dry_run=True, confirm=True)
        check("playtest.run dry run plans", planned.get("ok") is True, planned)
        check("playtest.run dry run reports scene and count",
              planned.get("data", {}).get("would_run") is True
              and planned.get("data", {}).get("scene") == "res://main.tscn"
              and planned.get("data", {}).get("step_count") == len(GOOD_STEPS), planned)
        check("playtest.run dry run writes no steps",
              planned.get("data", {}).get("steps", [{}])[0].get("type") == "command", planned)

        report = raw(engine, "playtest.run", {
            "scene": "res://main.tscn",
            "timeout_ms": 30000,
            "steps": GOOD_STEPS,
        }, confirm=True)
        data = report.get("data", {})
        check("playtest.run completes", report.get("ok") is True, report)
        check("playtest.run reports every step",
              data.get("step_count") == len(GOOD_STEPS)
              and data.get("completed_steps") == len(GOOD_STEPS)
              and data.get("failed_step") == -1, report)
        check("playtest.run ends stopped", data.get("status") == "stopped", report)
        state = data.get("steps", [{}])[-1].get("data", {}).get("value", {})
        check("playtest state shows three coins", state.get("coins") == 3, report)
        check("playtest state shows goal reached", state.get("at_goal") is True, report)
        check("playtest state shows done", state.get("done") is True, report)
        check("playtest state advanced", float(state.get("x", 0)) >= 548.0, report)
        check("playtest report carries log tail", isinstance(data.get("logs_tail"), list), report)
        run_id = data.get("run_id", "")
        check("playtest report has run id", bool(run_id), report)

        if run_id:
            after = query_run(engine, run_id)
            check("playtest stopped the game process",
                  after.get("data", {}).get("status") in {"stopped", "exited"}, after)

        # Task layer: a plan can name playtest.run, record the successful call as
        # step evidence, and task.verify can close the acceptance criterion with
        # that evidence. This is the bridge the model uses for playable slices.
        plan = raw(engine, "task.plan", {
            "title": "G236 playable slice",
            "steps": [{
                "id": "play",
                "intent": "run the slice and assert game state",
                "tool": "playtest.run",
            }],
            "acceptance": ["playable slice reaches the goal with all coins"],
        })
        plan_data = plan.get("data", {})
        check("task.plan accepts playtest.run", plan.get("ok") is True, plan)
        check("task.plan starts planning", plan_data.get("state") == "planning", plan)
        task_id = plan_data.get("task_id", "")
        check("task.plan returns an id", bool(task_id), plan)

        task_report = raw(engine, "playtest.run", {
            "scene": "res://main.tscn",
            "timeout_ms": 30000,
            "steps": GOOD_STEPS,
        }, confirm=True)
        task_call_id = task_report.get("call_id", "")
        check("planned playtest succeeds", task_report.get("ok") is True, task_report)
        check("playtest result carries a call id", bool(task_call_id), task_report)

        status = raw(engine, "task.status", {"task_id": task_id})
        status_data = status.get("data", {})
        steps = status_data.get("steps", [])
        check("task records the playtest step done",
              bool(steps) and steps[0].get("state") == "done", status)
        evidence = steps[0].get("evidence", []) if steps else []
        check("task records playtest call evidence",
              bool(evidence) and evidence[-1].get("call_id") == task_call_id, status)
        check("task moves to verifying", status_data.get("state") == "verifying", status)

        verified = raw(engine, "task.verify", {
            "task_id": task_id,
            "results": [{
                "index": 0,
                "passed": True,
                "evidence_call_ids": [task_call_id],
                "note": "coins=3, at_goal=true, done=true",
            }],
        })
        check("task.verify accepts playtest evidence", verified.get("ok") is True, verified)
        check("task reaches done", verified.get("data", {}).get("state") == "done", verified)
        check("acceptance is marked passed",
              verified.get("data", {}).get("acceptance_passed") == 1, verified)
        check("acceptance keeps playtest evidence",
              bool(verified.get("data", {}).get("acceptance", [{}])[0].get("evidence")), verified)

        bad = raw(engine, "playtest.run", {
            "scene": "res://main.tscn",
            "timeout_ms": 30000,
            "steps": BAD_STEPS,
        }, confirm=True)
        bad_data = bad.get("data", {})
        check("playtest assertion fails", bad.get("ok") is False and bad.get("code") == "assertion_failed", bad)
        check("playtest reports failed step", bad_data.get("failed_step") == 0, bad)
        check("playtest reports expected key", bad_data.get("steps", [{}])[0].get("data", {}).get("expected_key") == "coins", bad)
        bad_run_id = bad_data.get("run_id", "")
        if bad_run_id:
            bad_after = query_run(engine, bad_run_id)
            check("playtest failure still stops the game",
                  bad_after.get("data", {}).get("status") in {"stopped", "exited"}, bad_after)
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G236_PLAYTEST_RESULT={'PASS' if failed == 0 else 'FAIL'} checks={passed + failed} failed={failed}")
sys.exit(0 if failed == 0 else 1)
