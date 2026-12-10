#!/usr/bin/env python3
"""G70 tool-layer acceptance: SubViewport input through the external bridge."""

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
SUB_VIEWPORT = "/root/G68Game/SubViewport"
SUB_BUTTON = "/root/G68Game/SubViewport/SubButton"


def check(name: str, condition: bool, detail: object = "") -> None:
    global PASSED, FAILED
    if condition:
        PASSED += 1
        print(f"PASS {name}")
    else:
        FAILED += 1
        print(f"FAIL {name} {detail}")


def game_state(engine: V2Engine, run_id: str) -> dict:
    return engine.tool("runtime.command", {"run_id": run_id, "command": "get_state", "args": {}})["data"]["value"]


def tool_allow_failure(engine: V2Engine, name: str, args: dict) -> dict:
    reply = engine.call("tools/call", {"name": name, "arguments": args, "dry_run": False})
    if "error" in reply:
        raise RuntimeError(f"{name}: JSON-RPC error {reply['error']}")
    return reply["result"]["structuredContent"]


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--headless", action="store_true")
    args = parser.parse_args()

    root = Path(tempfile.mkdtemp(prefix="g70-tools-"))
    project = root / "project"
    try:
        shutil.copytree(REPO / "tests" / "fixtures" / "g68-project", project,
                        ignore=shutil.ignore_patterns(".godot", "*.uid"))
        with V2Engine(exe=args.exe, project=project, token="g70tools", headless=args.headless) as engine:
            print(f"EDITOR_LOG={engine.log_path}")
            started = engine.tool("runtime.run", {
                "action": "start",
                "scene": "res://g68_game.tscn",
                "ready_marker": "G68_GAME_READY",
                "timeout_ms": 30000,
            })
            run_id = str(started.get("data", {}).get("run_id", ""))
            check("game started through runtime.run", bool(run_id), started)
            status = ""
            deadline = time.monotonic() + 30.0
            while time.monotonic() < deadline:
                status = str(engine.tool("runtime.run", {"action": "query", "run_id": run_id})["data"].get("status", ""))
                if status == "ready":
                    break
                if status in {"exited", "stopped", "timeout"}:
                    break
                time.sleep(0.1)
            check("game runtime reached ready", status == "ready", status)

            query = engine.tool("runtime.ui", {"run_id": run_id, "action": "query", "path": SUB_VIEWPORT})
            paths = [str(item.get("path", "")) for item in query["data"].get("controls", [])]
            check("runtime.ui query finds the SubViewport button", SUB_BUTTON in paths, query)

            engine.tool("runtime.command", {"run_id": run_id, "command": "reset", "args": {}})
            press = engine.tool("runtime.input", {
                "run_id": run_id,
                "kind": "mouse_button",
                "viewport": SUB_VIEWPORT,
                "position": [0.5, 0.39],
                "pressed": True,
            })
            release = engine.tool("runtime.input", {
                "run_id": run_id,
                "kind": "mouse_button",
                "viewport": SUB_VIEWPORT,
                "position": [0.5, 0.39],
                "pressed": False,
            })
            check("runtime.input press reports SubViewport", press["data"].get("viewport") == SUB_VIEWPORT, press)
            check("runtime.input release reports SubViewport", release["data"].get("viewport") == SUB_VIEWPORT, release)
            time.sleep(0.05)
            state = game_state(engine, run_id)
            check("SubViewport button received runtime.input click", int(state.get("sub_button_clicks", 0)) == 1, state)

            engine.tool("runtime.input", {
                "run_id": run_id,
                "kind": "mouse_button",
                "position": [0.5, 0.39],
                "pressed": True,
            })
            engine.tool("runtime.input", {
                "run_id": run_id,
                "kind": "mouse_button",
                "position": [0.5, 0.39],
                "pressed": False,
            })
            time.sleep(0.05)
            state = game_state(engine, run_id)
            check("root click does not reach SubViewport button", int(state.get("sub_button_clicks", 0)) == 1, state)

            clicked = engine.tool("runtime.ui", {"run_id": run_id, "action": "click", "path": SUB_BUTTON})
            check("runtime.ui click reports SubViewport", clicked["data"].get("viewport") == SUB_VIEWPORT, clicked)
            time.sleep(0.05)
            state = game_state(engine, run_id)
            check("SubViewport button received runtime.ui click", int(state.get("sub_button_clicks", 0)) == 2, state)

            bad = tool_allow_failure(engine, "runtime.input", {
                "run_id": run_id,
                "kind": "mouse_motion",
                "viewport": "/root/G68Game/Target",
                "position": [0.5, 0.5],
            })
            check("runtime.input rejects a non-Viewport path", not bool(bad.get("ok")) and bad.get("code") == "not_found", bad)

            engine.tool("runtime.run", {"action": "query", "run_id": run_id, "stop": True})
    finally:
        shutil.rmtree(root, ignore_errors=True)

    print(f"G70_TOOL_RESULT={'PASS' if FAILED == 0 else 'FAIL'} checks={PASSED} failed={FAILED}")
    return 0 if FAILED == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
