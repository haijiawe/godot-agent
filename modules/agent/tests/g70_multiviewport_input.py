#!/usr/bin/env python3
"""G70 acceptance: mouse input and UI clicks routed into a SubViewport.

The fixture's 160x90 SubViewport contains a Button. A click sent through
runtime.input must reach that Button's GUI, while a root-viewport click at the
same normalized point must not. The same viewport is also exercised through
runtime.ui.click.
"""

from __future__ import annotations

import argparse
import json
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import g68_visual_loop as base

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g68-project"
DEFAULT_EXE = base.DEFAULT_EXE
TOKEN = base.TOKEN
SUB_VIEWPORT = "/root/G68Game/SubViewport"
SUB_BUTTON = "/root/G68Game/SubViewport/SubButton"

CHECKS = 0
FAILED = 0


def check(condition: bool, name: str, detail: object = None) -> None:
    global CHECKS, FAILED
    CHECKS += 1
    if condition:
        print(f"G70_PASS={name}")
        return
    FAILED += 1
    print(f"G70_FAIL={name} {json.dumps(detail, ensure_ascii=False, default=str)}")


def copy_project() -> tuple[Path, Path]:
    tmp = Path(tempfile.mkdtemp(prefix="g70-game-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid"))
    return tmp, project


def game_state(rpc: base.Rpc) -> dict:
    reply = rpc.call("runtime.command", {"command": "get_state", "args": {}})
    if not reply.get("ok"):
        raise RuntimeError(f"get_state failed: {reply}")
    return reply["data"]["value"]


def send_button(rpc: base.Rpc, params: dict) -> tuple[dict, dict]:
    press = rpc.call("runtime.input", {**params, "kind": "mouse_button", "pressed": True})
    release = rpc.call("runtime.input", {**params, "kind": "mouse_button", "pressed": False})
    return press, release


def run(exe: Path, keep: bool, timeout: float, headless: bool) -> None:
    tmp, project = copy_project()
    port = base.free_port()
    cmd = [str(exe)]
    if headless:
        cmd.append("--headless")
    cmd += [
        "--path",
        str(project),
        f"--agent-runtime-port={port}",
        f"--agent-runtime-token={TOKEN}",
        "--agent-run-id=run_g70",
        "res://g68_game.tscn",
    ]
    log_path = tmp / "g70.log"
    log_file = log_path.open("wb")
    process = subprocess.Popen(cmd, cwd=project, stdout=log_file, stderr=subprocess.STDOUT)
    rpc: base.Rpc | None = None
    try:
        rpc = base.wait_connect(port, process, timeout)
        ready = rpc.call("runtime.ready")
        check(bool(ready.get("ok")), "ready", ready)
        base.wait_frame(rpc, int(ready["data"]["frame"]) + 2)
        rpc.call("runtime.command", {"command": "reset", "args": {}})

        query = rpc.call("runtime.ui", {"action": "query", "path": SUB_VIEWPORT, "visible_only": True})
        controls = query.get("data", {}).get("controls", []) if query.get("ok") else []
        paths = [str(item.get("path", "")) for item in controls]
        check(SUB_BUTTON in paths, "ui_query_finds_sub_button", query)

        press, release = send_button(rpc, {"viewport": SUB_VIEWPORT, "position": [0.5, 0.39]})
        check(
            bool(press.get("ok"))
            and press["data"].get("viewport") == SUB_VIEWPORT
            and int(press["data"].get("viewport_width", 0)) == 160
            and int(press["data"].get("viewport_height", 0)) == 90,
            "input_press_routes_to_subviewport",
            press,
        )
        check(bool(release.get("ok")) and release["data"].get("viewport") == SUB_VIEWPORT, "input_release_routes_to_subviewport", release)
        base.wait_frame(rpc, int(rpc.call("runtime.state")["data"]["frame"]) + 2)
        state = game_state(rpc)
        check(int(state.get("sub_button_clicks", 0)) == 1, "sub_button_received_input_click", state)

        root_press, root_release = send_button(rpc, {"position": [0.5, 0.39]})
        check(bool(root_press.get("ok")) and root_press["data"].get("viewport") == "/root", "root_press_still_root", root_press)
        check(bool(root_release.get("ok")) and root_release["data"].get("viewport") == "/root", "root_release_still_root", root_release)
        base.wait_frame(rpc, int(rpc.call("runtime.state")["data"]["frame"]) + 2)
        state = game_state(rpc)
        check(int(state.get("sub_button_clicks", 0)) == 1, "root_click_does_not_reach_sub_button", state)

        motion = rpc.call("runtime.input", {
            "kind": "mouse_motion",
            "viewport": SUB_VIEWPORT,
            "position": [0.25, 0.5],
        })
        check(
            bool(motion.get("ok"))
            and motion["data"].get("viewport") == SUB_VIEWPORT
            and abs(float(motion["data"]["position"][0]) - 40.0) < 0.1
            and abs(float(motion["data"]["position"][1]) - 45.0) < 0.1,
            "input_motion_uses_subviewport_coordinates",
            motion,
        )

        drag = rpc.call("runtime.input", {
            "kind": "drag",
            "viewport": SUB_VIEWPORT,
            "from": [0.2, 0.2],
            "to": [0.8, 0.8],
            "steps": 4,
        })
        check(
            bool(drag.get("ok"))
            and drag["data"].get("viewport") == SUB_VIEWPORT
            and int(drag["data"].get("motion_events", 0)) == 5,
            "input_drag_routes_to_subviewport",
            drag,
        )

        bad = rpc.call("runtime.input", {
            "kind": "mouse_button",
            "viewport": "/root/G68Game/Target",
            "position": [0.5, 0.5],
            "pressed": True,
        })
        check(not bool(bad.get("ok")) and bad.get("code") == "not_found", "input_rejects_non_viewport", bad)

        key_ok = rpc.call("runtime.input", {"kind": "key", "keycode": "A", "viewport": SUB_VIEWPORT, "pressed": True})
        key_release = rpc.call("runtime.input", {"kind": "key", "keycode": "A", "viewport": SUB_VIEWPORT, "pressed": False})
        check(
            bool(key_ok.get("ok"))
            and key_ok["data"].get("viewport") == SUB_VIEWPORT
            and bool(key_release.get("ok")),
            "input_accepts_viewport_for_keys",
            key_ok,
        )

        ui_click = rpc.call("runtime.ui", {"action": "click", "path": SUB_BUTTON})
        check(
            bool(ui_click.get("ok"))
            and ui_click["data"].get("viewport") == SUB_VIEWPORT
            and bool(ui_click["data"].get("clicked")),
            "ui_click_routes_to_subviewport",
            ui_click,
        )
        base.wait_frame(rpc, int(rpc.call("runtime.state")["data"]["frame"]) + 2)
        state = game_state(rpc)
        check(int(state.get("sub_button_clicks", 0)) == 2, "sub_button_received_ui_click", state)

        quit_reply = rpc.call("runtime.quit")
        check(bool(quit_reply.get("ok")), "quit", quit_reply)
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            process.terminate()
    finally:
        if rpc is not None:
            rpc.close()
        if process.poll() is None:
            process.kill()
        log_file.close()
        if not keep:
            shutil.rmtree(tmp, ignore_errors=True)
        else:
            print(f"G70_LOG={log_path}")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--headful", action="store_true")
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=15.0)
    args = parser.parse_args()
    if not args.exe.is_file():
        print(f"G70_FAIL=exe_missing {args.exe}")
        return 2
    try:
        run(args.exe, args.keep, args.timeout, headless=not args.headful)
    except Exception as exc:  # noqa: BLE001 - acceptance harness must report, not traceback
        print(f"G70_ERROR={exc}")
        return 2
    print(f"G70_SUMMARY checks={CHECKS} failed={FAILED}")
    return 0 if FAILED == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
