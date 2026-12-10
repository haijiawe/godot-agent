#!/usr/bin/env python3
"""G71 acceptance: SubViewportContainer coordinate mapping and viewport-local key/joypad input.

The fixture has a stretched 200x120 SubViewportContainer (shrink 2, child 100x60)
and a non-stretched 200x120 container (child 60x40). A probe node inside each
SubViewport records the events that actually arrive there.
"""

from __future__ import annotations

import argparse
import json
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

import g68_visual_loop as base

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g68-project"
DEFAULT_EXE = base.DEFAULT_EXE
TOKEN = base.TOKEN

CONTAINER = "/root/G68Game/HUD/SubContainer"
CONTAINER_VIEWPORT = "/root/G68Game/HUD/SubContainer/ContainerViewport"
RAW_CONTAINER = "/root/G68Game/HUD/SubContainerRaw"
RAW_VIEWPORT = "/root/G68Game/HUD/SubContainerRaw/RawViewport"
EMPTY_CONTAINER = "/root/G68Game/HUD/SubContainerEmpty"
MULTI_CONTAINER = "/root/G68Game/HUD/SubContainerMulti"

CHECKS = 0
FAILED = 0


def check(condition: bool, name: str, detail: object = None) -> None:
    global CHECKS, FAILED
    CHECKS += 1
    if condition:
        print(f"G71_PASS={name}")
        return
    FAILED += 1
    print(f"G71_FAIL={name} {json.dumps(detail, ensure_ascii=False, default=str)}")


def copy_project() -> tuple[Path, Path]:
    tmp = Path(tempfile.mkdtemp(prefix="g71-game-"))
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


def find_button(entries: list, pressed: bool, x: float, y: float) -> bool:
    for entry in entries:
        if (
            isinstance(entry, list)
            and len(entry) >= 4
            and int(entry[1]) == int(pressed)
            and abs(float(entry[2]) - x) < 0.2
            and abs(float(entry[3]) - y) < 0.2
        ):
            return True
    return False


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
        "--agent-run-id=run_g71",
        "res://g68_game.tscn",
    ]
    log_path = tmp / "g71.log"
    log_file = log_path.open("wb")
    process = subprocess.Popen(cmd, cwd=project, stdout=log_file, stderr=subprocess.STDOUT)
    rpc: base.Rpc | None = None
    try:
        rpc = base.wait_connect(port, process, timeout)
        ready = rpc.call("runtime.ready")
        check(bool(ready.get("ok")), "ready", ready)
        base.wait_frame(rpc, int(ready["data"]["frame"]) + 2)
        rpc.call("runtime.command", {"command": "reset", "args": {}})

        press, release = send_button(rpc, {"viewport": CONTAINER, "position": [0.5, 0.5]})
        check(
            bool(press.get("ok"))
            and press["data"].get("viewport") == CONTAINER_VIEWPORT
            and press["data"].get("container") == CONTAINER
            and press["data"].get("input_space") == "container"
            and int(press["data"].get("coordinate_width", 0)) == 200
            and int(press["data"].get("viewport_width", 0)) == 100,
            "container_press_maps_to_child_viewport",
            press,
        )
        check(bool(release.get("ok")) and release["data"].get("container") == CONTAINER, "container_release_maps", release)
        base.wait_frame(rpc, int(rpc.call("runtime.state")["data"]["frame"]) + 2)
        probe = game_state(rpc).get("container_probe", {})
        check(find_button(probe.get("mouse_buttons", []), True, 50.0, 30.0), "container_probe_received_press_at_50_30", probe)
        check(find_button(probe.get("mouse_buttons", []), False, 50.0, 30.0), "container_probe_received_release_at_50_30", probe)

        pick = rpc.call("runtime.pick", {"viewport": CONTAINER, "position": [0.5, 0.5]})
        check(
            not bool(pick.get("ok")) and pick.get("code") == "precondition_failed",
            "pick_accepts_container_and_reports_missing_camera",
            pick,
        )
        if not headless:
            capture = rpc.call("runtime.capture", {"viewport": CONTAINER})
            check(
                bool(capture.get("ok"))
                and capture["data"].get("viewport") == CONTAINER_VIEWPORT
                and capture["data"].get("container") == CONTAINER
                and int(capture["data"].get("width", 0)) == 100
                and int(capture["data"].get("height", 0)) == 60,
                "capture_accepts_container",
                capture,
            )

        key = rpc.call("runtime.input", {
            "kind": "key",
            "viewport": CONTAINER,
            "keycode": "W",
            "pressed": True,
            "hold_ms": 40,
        })
        check(
            bool(key.get("ok"))
            and key["data"].get("viewport") == CONTAINER_VIEWPORT
            and key["data"].get("container") == CONTAINER,
            "key_routes_to_container_viewport",
            key,
        )
        time.sleep(0.12)
        base.wait_frame(rpc, int(rpc.call("runtime.state")["data"]["frame"]) + 2)
        probe = game_state(rpc).get("container_probe", {})
        check("W" in probe.get("key_events", []), "container_probe_received_key", probe)
        check("W" in probe.get("key_releases", []), "container_hold_release_routed", probe)

        key_direct = rpc.call("runtime.input", {
            "kind": "key",
            "viewport": CONTAINER_VIEWPORT,
            "keycode": "B",
            "pressed": True,
        })
        key_direct_release = rpc.call("runtime.input", {
            "kind": "key",
            "viewport": CONTAINER_VIEWPORT,
            "keycode": "B",
            "pressed": False,
        })
        check(
            bool(key_direct.get("ok")) and key_direct["data"].get("viewport") == CONTAINER_VIEWPORT,
            "key_accepts_plain_subviewport",
            key_direct,
        )
        check(bool(key_direct_release.get("ok")), "key_release_plain_subviewport", key_direct_release)

        joy = rpc.call("runtime.input", {
            "kind": "joypad_button",
            "viewport": CONTAINER,
            "joy_button": "a",
            "pressed": True,
        })
        joy_release = rpc.call("runtime.input", {
            "kind": "joypad_button",
            "viewport": CONTAINER,
            "joy_button": "a",
            "pressed": False,
        })
        check(
            bool(joy.get("ok")) and joy["data"].get("viewport") == CONTAINER_VIEWPORT,
            "joypad_button_routes_to_container_viewport",
            joy,
        )
        check(bool(joy_release.get("ok")), "joypad_button_release", joy_release)

        axis = rpc.call("runtime.input", {
            "kind": "joypad_motion",
            "viewport": CONTAINER,
            "joy_axis": "left_x",
            "axis_value": 0.5,
        })
        check(bool(axis.get("ok")) and axis["data"].get("container") == CONTAINER, "joypad_motion_routes_to_container", axis)

        base.wait_frame(rpc, int(rpc.call("runtime.state")["data"]["frame"]) + 2)
        probe = game_state(rpc).get("container_probe", {})
        check(0 in probe.get("joy_buttons", []), "container_probe_received_joypad_button", probe)
        check(abs(float(probe.get("joy_axes", {}).get("0", 0.0)) - 0.5) < 0.01, "container_probe_received_joypad_axis", probe)

        joy_hold = rpc.call("runtime.input", {
            "kind": "joypad_button",
            "viewport": CONTAINER,
            "joy_button": "a",
            "pressed": True,
            "hold_ms": 40,
        })
        check(
            bool(joy_hold.get("ok"))
            and joy_hold["data"].get("viewport") == CONTAINER_VIEWPORT
            and bool(joy_hold["data"].get("release_scheduled")),
            "joypad_hold_routes_to_container_viewport",
            joy_hold,
        )
        time.sleep(0.12)
        base.wait_frame(rpc, int(rpc.call("runtime.state")["data"]["frame"]) + 2)
        probe = game_state(rpc).get("container_probe", {})
        check(0 in probe.get("joy_releases", []), "container_hold_release_routed_for_joypad", probe)

        rpc.call("runtime.command", {"command": "reset", "args": {}})
        drag = rpc.call("runtime.input", {
            "kind": "drag",
            "viewport": CONTAINER,
            "from": [0.1, 0.25],
            "to": [0.6, 0.75],
            "steps": 4,
        })
        check(
            bool(drag.get("ok"))
            and drag["data"].get("viewport") == CONTAINER_VIEWPORT
            and drag["data"].get("container") == CONTAINER
            and [round(float(v), 2) for v in drag["data"].get("from", [])] == [10.0, 15.0]
            and [round(float(v), 2) for v in drag["data"].get("to", [])] == [60.0, 45.0]
            and int(drag["data"].get("motion_events", 0)) == 5,
            "container_drag_maps_from_to",
            drag,
        )
        base.wait_frame(rpc, int(rpc.call("runtime.state")["data"]["frame"]) + 2)
        probe = game_state(rpc).get("container_probe", {})
        check(find_button(probe.get("mouse_buttons", []), True, 10.0, 15.0), "container_drag_press_mapped", probe)
        check(find_button(probe.get("mouse_buttons", []), False, 60.0, 45.0), "container_drag_release_mapped", probe)

        action_bad = rpc.call("runtime.input", {
            "kind": "action",
            "action": "ui_accept",
            "viewport": CONTAINER,
        })
        check(
            not bool(action_bad.get("ok")) and action_bad.get("code") == "invalid_params",
            "action_rejects_viewport",
            action_bad,
        )

        raw_press, raw_release = send_button(rpc, {"viewport": RAW_CONTAINER, "position": [0.25, 0.25]})
        check(
            bool(raw_press.get("ok"))
            and raw_press["data"].get("viewport") == RAW_VIEWPORT
            and raw_press["data"].get("container") == RAW_CONTAINER
            and int(raw_press["data"].get("viewport_width", 0)) == 60,
            "raw_container_maps_identity",
            raw_press,
        )
        check(bool(raw_release.get("ok")), "raw_container_release", raw_release)
        base.wait_frame(rpc, int(rpc.call("runtime.state")["data"]["frame"]) + 2)
        raw_probe = game_state(rpc).get("raw_probe", {})
        check(find_button(raw_probe.get("mouse_buttons", []), True, 50.0, 30.0), "raw_container_probe_received_at_50_30", raw_probe)

        raw_outside = rpc.call("runtime.input", {
            "kind": "mouse_motion",
            "viewport": RAW_CONTAINER,
            "position": [0.75, 0.75],
        })
        check(
            not bool(raw_outside.get("ok"))
            and raw_outside.get("code") == "invalid_params"
            and "outside" in str(raw_outside.get("message", "")),
            "raw_container_rejects_outside_child",
            raw_outside,
        )

        bad_target = rpc.call("runtime.input", {
            "kind": "mouse_motion",
            "viewport": "/root/G68Game/Target",
            "position": [0.5, 0.5],
        })
        check(not bool(bad_target.get("ok")) and bad_target.get("code") == "not_found", "input_rejects_non_viewport", bad_target)

        empty = rpc.call("runtime.input", {
            "kind": "mouse_motion",
            "viewport": EMPTY_CONTAINER,
            "position": [0.5, 0.5],
        })
        check(
            not bool(empty.get("ok"))
            and empty.get("code") == "not_found"
            and empty.get("data", {}).get("container") == EMPTY_CONTAINER,
            "input_rejects_container_without_subviewport",
            empty,
        )

        multi = rpc.call("runtime.input", {
            "kind": "mouse_motion",
            "viewport": MULTI_CONTAINER,
            "position": [0.5, 0.5],
        })
        check(
            not bool(multi.get("ok"))
            and multi.get("code") == "invalid_params"
            and int(multi.get("data", {}).get("matches", 0)) == 2,
            "input_rejects_container_with_multiple_subviewports",
            multi,
        )

        root_key = rpc.call("runtime.input", {"kind": "key", "keycode": "A", "pressed": True})
        root_release = rpc.call("runtime.input", {"kind": "key", "keycode": "A", "pressed": False})
        check(bool(root_key.get("ok")) and root_key["data"].get("viewport") == "/root", "root_key_still_global", root_key)
        check(bool(root_release.get("ok")), "root_key_release", root_release)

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
            print(f"G71_LOG={log_path}")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--headful", action="store_true")
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=15.0)
    args = parser.parse_args()
    if not args.exe.is_file():
        print(f"G71_FAIL=exe_missing {args.exe}")
        return 2
    try:
        run(args.exe, args.keep, args.timeout, headless=not args.headful)
    except Exception as exc:  # noqa: BLE001 - acceptance harness must report, not traceback
        print(f"G71_ERROR={exc}")
        return 2
    print(f"G71_SUMMARY checks={CHECKS} failed={FAILED}")
    return 0 if FAILED == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
