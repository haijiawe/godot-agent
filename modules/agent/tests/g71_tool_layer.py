#!/usr/bin/env python3
"""G71 tool-layer acceptance: container mapping and viewport-local keys through the external bridge."""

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

CONTAINER = "/root/G68Game/HUD/SubContainer"
CONTAINER_VIEWPORT = "/root/G68Game/HUD/SubContainer/ContainerViewport"
RAW_CONTAINER = "/root/G68Game/HUD/SubContainerRaw"
RAW_VIEWPORT = "/root/G68Game/HUD/SubContainerRaw/RawViewport"


def check(condition: bool, name: str, detail: object = "") -> None:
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

    root = Path(tempfile.mkdtemp(prefix="g71-tools-"))
    project = root / "project"
    try:
        shutil.copytree(REPO / "tests" / "fixtures" / "g68-project", project,
                        ignore=shutil.ignore_patterns(".godot", "*.uid"))
        with V2Engine(exe=args.exe, project=project, token="g71tools", headless=args.headless) as engine:
            print(f"EDITOR_LOG={engine.log_path}")
            started = engine.tool("runtime.run", {
                "action": "start",
                "scene": "res://g68_game.tscn",
                "ready_marker": "G68_GAME_READY",
                "timeout_ms": 30000,
            })
            run_id = str(started.get("data", {}).get("run_id", ""))
            check(bool(run_id), "game started through runtime.run", started)
            status = ""
            deadline = time.monotonic() + 30.0
            while time.monotonic() < deadline:
                status = str(engine.tool("runtime.run", {"action": "query", "run_id": run_id})["data"].get("status", ""))
                if status == "ready":
                    break
                if status in {"exited", "stopped", "timeout"}:
                    break
                time.sleep(0.1)
            check(status == "ready", "game runtime reached ready", status)

            engine.tool("runtime.command", {"run_id": run_id, "command": "reset", "args": {}})
            press = engine.tool("runtime.input", {
                "run_id": run_id,
                "kind": "mouse_button",
                "viewport": CONTAINER,
                "position": [0.5, 0.5],
                "pressed": True,
            })
            release = engine.tool("runtime.input", {
                "run_id": run_id,
                "kind": "mouse_button",
                "viewport": CONTAINER,
                "position": [0.5, 0.5],
                "pressed": False,
            })
            check(
                press["data"].get("viewport") == CONTAINER_VIEWPORT
                and press["data"].get("container") == CONTAINER
                and press["data"].get("input_space") == "container"
                and int(press["data"].get("viewport_width", 0)) == 100,
                "runtime.input maps container to child viewport",
                press,
            )
            check(release["data"].get("container") == CONTAINER, "runtime.input reports container release", release)
            time.sleep(0.05)
            state = game_state(engine, run_id)
            probe = state.get("container_probe", {})
            check(
                any(isinstance(e, list) and e[1] is True and abs(float(e[2]) - 50.0) < 0.2 for e in probe.get("mouse_buttons", [])),
                "container probe received mapped press",
                probe,
            )

            key = engine.tool("runtime.input", {
                "run_id": run_id,
                "kind": "key",
                "viewport": CONTAINER,
                "keycode": "W",
                "pressed": True,
                "hold_ms": 40,
            })
            check(key["data"].get("viewport") == CONTAINER_VIEWPORT, "runtime.input routes key to container viewport", key)
            time.sleep(0.12)
            state = game_state(engine, run_id)
            probe = state.get("container_probe", {})
            check("W" in probe.get("key_events", []), "container probe received key", probe)
            check("W" in probe.get("key_releases", []), "container probe received timed key release", probe)

            joy = engine.tool("runtime.input", {
                "run_id": run_id,
                "kind": "joypad_button",
                "viewport": CONTAINER,
                "joy_button": "a",
                "pressed": True,
            })
            check(joy["data"].get("container") == CONTAINER, "runtime.input routes joypad to container", joy)

            axis = engine.tool("runtime.input", {
                "run_id": run_id,
                "kind": "joypad_motion",
                "viewport": CONTAINER,
                "joy_axis": "left_x",
                "axis_value": 0.5,
            })
            check(axis["data"].get("viewport") == CONTAINER_VIEWPORT, "runtime.input routes joypad axis to container", axis)

            action_bad = tool_allow_failure(engine, "runtime.input", {
                "run_id": run_id,
                "kind": "action",
                "action": "ui_accept",
                "viewport": CONTAINER,
            })
            check(
                not bool(action_bad.get("ok")) and action_bad.get("code") == "invalid_params",
                "runtime.input rejects viewport for actions",
                action_bad,
            )

            raw = engine.tool("runtime.input", {
                "run_id": run_id,
                "kind": "mouse_button",
                "viewport": RAW_CONTAINER,
                "position": [0.25, 0.25],
                "pressed": True,
            })
            engine.tool("runtime.input", {
                "run_id": run_id,
                "kind": "mouse_button",
                "viewport": RAW_CONTAINER,
                "position": [0.25, 0.25],
                "pressed": False,
            })
            check(
                raw["data"].get("viewport") == RAW_VIEWPORT
                and int(raw["data"].get("viewport_width", 0)) == 60,
                "runtime.input maps non-stretched container",
                raw,
            )

            outside = tool_allow_failure(engine, "runtime.input", {
                "run_id": run_id,
                "kind": "mouse_motion",
                "viewport": RAW_CONTAINER,
                "position": [0.75, 0.75],
            })
            check(
                not bool(outside.get("ok")) and outside.get("code") == "invalid_params",
                "runtime.input rejects point outside non-stretched child",
                outside,
            )

            engine.tool("runtime.run", {"action": "query", "run_id": run_id, "stop": True})
    finally:
        shutil.rmtree(root, ignore_errors=True)

    print(f"G71_TOOL_RESULT={'PASS' if FAILED == 0 else 'FAIL'} checks={PASSED} failed={FAILED}")
    return 0 if FAILED == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
