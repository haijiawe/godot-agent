#!/usr/bin/env python3
"""G259 acceptance: paused debugger variables and expression evaluation over the real bridge."""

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

PASSED = 0
FAILED = 0


def check(name: str, condition: bool, detail: object = "") -> None:
    global PASSED, FAILED
    if condition:
        PASSED += 1
        print(f"PASS {name}")
    else:
        FAILED += 1
        print(f"FAIL {name} {detail}")


def wait_for(engine: V2Engine, predicate, *, timeout: float = 15.0, interval: float = 0.1):
    deadline = time.time() + timeout
    last = None
    while time.time() < deadline:
        last = engine.tool("debug.state", {"include_variables": True})["data"]
        if predicate(last):
            return last
        time.sleep(interval)
    return last


def expect_error(engine: V2Engine, name: str, args: dict, code: str) -> bool:
    try:
        engine.tool(name, args)
    except RuntimeError as exc:
        return code in str(exc)
    return False


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    args = parser.parse_args()

    root = Path(tempfile.mkdtemp(prefix="g259-debug-"))
    project = root / "project"
    try:
        shutil.copytree(REPO / "tests" / "fixtures" / "g259-project", project,
                        ignore=shutil.ignore_patterns(".godot", "*.uid"))
        with V2Engine(exe=args.exe, project=project, token="g259debug", headless=True) as engine:
            print(f"EDITOR_LOG={engine.log_path}")
            debug_state = engine.tool("debug.state", {})["data"]
            check("debugger is available", debug_state.get("available") is True, debug_state)
            check("debugger starts idle", debug_state.get("active") is False, debug_state)

            started = engine.tool("debug.control", {
                "action": "start", "uri": "tcp://127.0.0.1:6031",
            })["data"]
            check("debug server starts", started.get("applied") is True, started)

            run = engine.tool("runtime.run", {
                "action": "start",
                "scene": "res://g259_debug.tscn",
                "args": ["--debug", "--remote-debug", "tcp://127.0.0.1:6031", "-b", "res://g259_debug.gd:12"],
            })["data"]
            run_id = run.get("run_id", "")
            check("game starts with remote debug", bool(run_id) and run.get("status") in {"running", "starting"}, run)

            paused = wait_for(engine, lambda state: bool(state.get("active")) and bool(state.get("breaked")) and bool(state.get("stack_ready")))
            check("debugger pauses on the fixture line", bool(paused and paused.get("breaked")), paused)
            check("paused stack is ready", bool(paused and paused.get("stack_ready")), paused)
            check("paused file is the fixture", str(paused.get("file", "")).endswith("g259_debug.gd"), paused)
            check("paused line is local_sum", int(paused.get("line", 0)) == 12, paused)

            requested = engine.tool("debug.control", {"action": "variables", "frame": 0})["data"]
            check("variables request is accepted", requested.get("requested") is True and requested.get("pending") is True, requested)

            with_vars = wait_for(engine, lambda state: int(state.get("variables_count", 0)) > 0)
            variables = with_vars.get("variables", []) if with_vars else []
            by_name = {item.get("name"): item for item in variables if isinstance(item, dict)}
            check("locals are returned", "local_alpha" in by_name and "local_beta" in by_name, variables)
            check("local int value is readable", by_name.get("local_alpha", {}).get("value") == "7", by_name.get("local_alpha"))
            check("local string value is readable", by_name.get("local_beta", {}).get("value") == "hello", by_name.get("local_beta"))
            check("variable scope is labelled", by_name.get("local_alpha", {}).get("scope") == "locals", by_name.get("local_alpha"))

            compact = engine.tool("debug.state", {})["data"]
            check("variables are omitted by default", compact.get("variables") == [] and compact.get("variables_count") == 0, compact)
            check("small snapshots are not capped", with_vars.get("variables_capped") is False, with_vars)

            dry_variables = engine.tool("debug.control", {
                "action": "variables", "frame": 0,
            }, dry_run=True)["data"]
            check("variables dry-run does not request", dry_variables.get("would_request") is True and dry_variables.get("requested") is False, dry_variables)
            check("variables reject an invalid frame", expect_error(
                engine, "debug.control", {"action": "variables", "frame": 999}, "invalid_params"
            ))
            check("evaluate rejects an empty expression", expect_error(
                engine, "debug.control", {"action": "evaluate", "expression": "  "}, "invalid_params"
            ))

            evaluated = engine.tool("debug.control", {
                "action": "evaluate", "expression": "local_alpha * 6", "frame": 0,
            })["data"]
            check("evaluate request is accepted", evaluated.get("requested") is True and evaluated.get("pending") is True, evaluated)

            def has_evaluated(state) -> bool:
                return any(
                    isinstance(item, dict) and item.get("scope") == "evaluated" and item.get("value") == "42"
                    for item in state.get("variables", [])
                )

            eval_state = wait_for(engine, has_evaluated)
            check("evaluated expression returns 42", has_evaluated(eval_state or {}), eval_state)

            watched = engine.tool("debug.control", {
                "action": "watch", "expressions": ["local_beta", "local_alpha + 1"], "frame": 0,
            })["data"]
            check("watch accepts multiple expressions", watched.get("requested") is True and len(watched.get("expressions", [])) == 2, watched)

            def has_watch_values(state) -> bool:
                values = {
                    item.get("value") for item in state.get("variables", [])
                    if isinstance(item, dict) and item.get("scope") == "evaluated"
                }
                return "hello" in values and "8" in values

            watch_state = wait_for(engine, has_watch_values)
            check("watch returns both expression values", has_watch_values(watch_state or {}), watch_state)

            continued = engine.tool("debug.control", {"action": "continue"})["data"]
            check("continue resumes the session", continued.get("applied") is True, continued)
            resumed = wait_for(engine, lambda state: not bool(state.get("breaked")), timeout=5)
            check("session leaves the break state", resumed is not None and not resumed.get("breaked"), resumed)
            check("variables require a paused session", expect_error(
                engine, "debug.control", {"action": "variables", "frame": 0}, "precondition_failed"
            ))

            engine.tool("runtime.run", {"action": "query", "run_id": run_id, "stop": True})
            engine.tool("debug.control", {"action": "stop"})
    finally:
        shutil.rmtree(root, ignore_errors=True)

    print(f"RESULT passed={PASSED} failed={FAILED}")
    return 0 if FAILED == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
