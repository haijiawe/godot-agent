#!/usr/bin/env python3
"""G68 acceptance: live game capture, 3D picking and extended input.

Starts a real 3D Godot game process and talks to its runtime endpoint directly.
Covers physics raycast hit/miss/exclude, key combos, hold_ms release, joypad
button/axis, path drag, and refreshable capture (headful only).
"""

from __future__ import annotations

import argparse
import json
import shutil
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g68-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
TOKEN = "g68-token"

CHECKS = 0
FAILED = 0


class Rpc:
    def __init__(self, port: int, timeout: float = 5.0) -> None:
        self.sock = socket.create_connection(("127.0.0.1", port), timeout=timeout)
        self.buffer = b""
        self.timeout = timeout

    def call(self, method: str, params: dict | None = None) -> dict:
        request = {"token": TOKEN, "method": method, "params": params or {}}
        self.sock.sendall((json.dumps(request) + "\n").encode("utf-8"))
        self.sock.settimeout(self.timeout)
        while b"\n" not in self.buffer:
            chunk = self.sock.recv(65536)
            if not chunk:
                raise RuntimeError(f"connection closed while waiting for {method}")
            self.buffer += chunk
        line, self.buffer = self.buffer.split(b"\n", 1)
        return json.loads(line.decode("utf-8"))

    def close(self) -> None:
        try:
            self.sock.close()
        except OSError:
            pass


def free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return int(sock.getsockname()[1])


def copy_project() -> tuple[Path, Path]:
    tmp = Path(tempfile.mkdtemp(prefix="g68-game-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid"))
    return tmp, project


def wait_connect(port: int, process: subprocess.Popen, timeout: float) -> Rpc:
    deadline = time.monotonic() + timeout
    last_error: Exception | None = None
    while time.monotonic() < deadline:
        if process.poll() is not None:
            raise RuntimeError(f"game exited early with {process.returncode}")
        try:
            return Rpc(port)
        except OSError as exc:
            last_error = exc
            time.sleep(0.05)
    raise RuntimeError(f"cannot connect to runtime endpoint on {port}: {last_error}")


def check(condition: bool, name: str, detail: object = None) -> None:
    global CHECKS, FAILED
    CHECKS += 1
    if condition:
        print(f"G68_PASS={name}")
        return
    FAILED += 1
    print(f"G68_FAIL={name} {json.dumps(detail, ensure_ascii=False, default=str)}")


def wait_frame(rpc: Rpc, target: int, timeout: float = 3.0) -> dict:
    deadline = time.monotonic() + timeout
    state: dict = {}
    while time.monotonic() < deadline:
        state = rpc.call("runtime.state")
        if not state.get("ok"):
            raise RuntimeError(f"runtime.state failed: {state}")
        if int(state["data"]["frame"]) >= target:
            return state["data"]
        time.sleep(0.005)
    raise RuntimeError(f"frame target {target} not reached: {state}")


def game_state(rpc: Rpc) -> dict:
    reply = rpc.call("runtime.command", {"command": "get_state", "args": {}})
    if not reply.get("ok"):
        raise RuntimeError(f"get_state failed: {reply}")
    return reply["data"]["value"]


def reset_game(rpc: Rpc) -> dict:
    reply = rpc.call("runtime.command", {"command": "reset", "args": {}})
    if not reply.get("ok"):
        raise RuntimeError(f"reset failed: {reply}")
    return game_state(rpc)


def input_event(rpc: Rpc, **params: object) -> dict:
    return rpc.call("runtime.input", params)


def run(exe: Path, keep: bool, timeout: float, headless: bool) -> None:
    tmp, project = copy_project()
    port = free_port()
    cmd = [str(exe)]
    if headless:
        cmd.append("--headless")
    cmd += [
        "--path",
        str(project),
        f"--agent-runtime-port={port}",
        f"--agent-runtime-token={TOKEN}",
        "--agent-run-id=run_g68",
        "res://g68_game.tscn",
    ]
    log_path = tmp / "g68.log"
    log_file = log_path.open("wb")
    process = subprocess.Popen(cmd, cwd=project, stdout=log_file, stderr=subprocess.STDOUT)
    rpc: Rpc | None = None
    try:
        rpc = wait_connect(port, process, timeout)
        ready = rpc.call("runtime.ready")
        check(bool(ready.get("ok")), "ready", ready)
        check("get_state" in ready["data"].get("commands", []), "command_discovered", ready["data"].get("commands"))
        wait_frame(rpc, int(ready["data"]["frame"]) + 2)

        state = game_state(rpc)
        check(state.get("ready") is True, "game_state_ready", state)
        check(int(state.get("frame_count", 0)) > 0, "game_process_running", state)

        pick = rpc.call("runtime.pick", {"position": [0.5, 0.5]})
        check(bool(pick.get("ok")), "pick_ok", pick)
        if pick.get("ok"):
            data = pick["data"]
            check(bool(data.get("hit")), "pick_hit_target", data)
            check(data.get("collider_path") == "/root/G68Game/Target", "pick_collider_path", data)
            check(data.get("collider_class") == "StaticBody3D", "pick_collider_class", data)
            point = data.get("point", [0, 0, 0])
            check(abs(float(point[2]) - (-2.9)) < 0.15, "pick_point_on_front_face", data)
            check(abs(float(data.get("distance", 0)) - 7.0) < 0.3, "pick_distance", data)
            check(float(data.get("normal", [0, 0, 0])[2]) > 0.9, "pick_front_normal", data)

        miss = rpc.call("runtime.pick", {"position": [0.5, 0.02]})
        check(bool(miss.get("ok")) and not bool(miss["data"].get("hit")), "pick_miss_sky", miss)

        excluded = rpc.call("runtime.pick", {"position": [0.5, 0.5], "exclude": ["/root/G68Game/Target"]})
        check(bool(excluded.get("ok")) and not bool(excluded["data"].get("hit")), "pick_exclude_target", excluded)

        bad_exclude = rpc.call("runtime.pick", {"position": [0.5, 0.5], "exclude": ["/root/G68Game/Nope"]})
        check(not bool(bad_exclude.get("ok")) and bad_exclude.get("code") == "not_found", "pick_bad_exclude", bad_exclude)

        capture = rpc.call("runtime.capture", {})
        if headless:
            check(
                not bool(capture.get("ok")) and capture.get("code") == "unsupported"
                and capture.get("data", {}).get("reason") == "no_renderer",
                "capture_headless_rejected",
                capture,
            )
        else:
            check(bool(capture.get("ok")), "capture_ok", capture)
            if capture.get("ok"):
                first = capture["data"]
                check(int(first.get("width", 0)) > 0 and int(first.get("height", 0)) > 0, "capture_size", first)
                check(Path(first["absolute_path"]).is_file(), "capture_file_written", first)
                second = rpc.call("runtime.capture", {})
                check(bool(second.get("ok")), "capture_refresh_ok", second)
                if second.get("ok"):
                    check(second["data"]["path"] != first["path"], "capture_paths_unique", [first["path"], second["data"]["path"]])
                scaled = rpc.call("runtime.capture", {"max_width": 64})
                check(bool(scaled.get("ok")) and int(scaled["data"]["width"]) == 64, "capture_max_width", scaled)
                bad_save = rpc.call("runtime.capture", {"save_to": "C:/temp/x.png"})
                check(not bool(bad_save.get("ok")) and bad_save.get("code") == "invalid_params", "capture_save_to_sandbox", bad_save)
                save = rpc.call("runtime.capture", {"save_to": "user://agent/g68/explicit.png"})
                check(bool(save.get("ok")) and save["data"]["path"] == "user://agent/g68/explicit.png", "capture_save_to", save)

        reset_game(rpc)
        pressed = input_event(rpc, kind="key", keycode="W", pressed=True)
        check(bool(pressed.get("ok")) and pressed["data"].get("keycode") == "W", "key_press", pressed)
        time.sleep(0.15)
        moving = game_state(rpc)
        check(float(moving.get("player_z", 0)) < -0.1, "key_moves_player", moving)
        released = input_event(rpc, kind="key", keycode="W", pressed=False)
        check(bool(released.get("ok")), "key_release", released)

        reset_game(rpc)
        hold = input_event(rpc, kind="key", keycode="W", pressed=True, hold_ms=120)
        check(bool(hold.get("ok")) and bool(hold["data"].get("release_scheduled")), "hold_scheduled", hold)
        time.sleep(0.35)
        after_hold = game_state(rpc)
        check(len(after_hold.get("held_keys", [])) == 0, "hold_auto_released", after_hold)
        check(float(after_hold.get("player_z", 0)) < -0.05, "hold_moved_player", after_hold)

        reset_game(rpc)
        input_event(rpc, kind="key", keycode="Shift", pressed=True)
        combo = input_event(rpc, kind="keys", keys=["W"], pressed=True)
        check(bool(combo.get("ok")) and combo["data"].get("keys") == ["W"], "combo_press", combo)
        combo_state = game_state(rpc)
        check(int(combo_state.get("combo_events", 0)) >= 1, "combo_registered", combo_state)
        input_event(rpc, kind="keys", keys=["W"], pressed=False)
        input_event(rpc, kind="key", keycode="Shift", pressed=False)

        reset_game(rpc)
        joy = input_event(rpc, kind="joypad_button", joy_button="a", pressed=True)
        check(bool(joy.get("ok")) and joy["data"].get("button_index") == 0, "joypad_button", joy)
        joy_state = game_state(rpc)
        check(0 in joy_state.get("joy_buttons", []), "joypad_button_reaches_game", joy_state)
        input_event(rpc, kind="joypad_button", joy_button="a", pressed=False)
        axis = input_event(rpc, kind="joypad_motion", joy_axis="left_x", axis_value=0.75)
        check(bool(axis.get("ok")) and abs(float(axis["data"].get("axis_value", 0)) - 0.75) < 0.001, "joypad_axis", axis)
        axis_state = game_state(rpc)
        check(abs(float(axis_state.get("joy_axes", {}).get("0", 0)) - 0.75) < 0.001, "joypad_axis_reaches_game", axis_state)

        reset_game(rpc)
        drag = input_event(rpc, kind="drag", path=[[0.3, 0.5], [0.4, 0.5], [0.5, 0.5]], button="left")
        check(bool(drag.get("ok")) and drag["data"].get("use_path") is True, "path_drag_ok", drag)
        check(int(drag["data"].get("motion_events", 0)) == 3, "path_drag_motion_events", drag)
        drag_state = game_state(rpc)
        check(int(drag_state.get("drag_motion_count", 0)) >= 2, "path_drag_reaches_game", drag_state)
        check(int(drag_state.get("mouse_motion_count", 0)) >= 3, "path_drag_all_motions", drag_state)

        reset_game(rpc)
        input_event(rpc, kind="mouse_button", button="left", pressed=True, position=[0.5, 0.5])
        input_event(rpc, kind="mouse_button", button="left", pressed=False, position=[0.5, 0.5])
        click_state = game_state(rpc)
        check(int(click_state.get("mouse_clicks", 0)) == 1, "click_reaches_game", click_state)
        check(int(click_state.get("target_clicks", 0)) == 1, "game_raycast_agrees_with_pick", click_state)

        bad_key = input_event(rpc, kind="key", keycode="NotAKey", pressed=True)
        check(not bool(bad_key.get("ok")) and bad_key.get("code") == "invalid_params", "bad_key_rejected", bad_key)
        bad_joy = input_event(rpc, kind="joypad_button", joy_button="nope", pressed=True)
        check(not bool(bad_joy.get("ok")) and bad_joy.get("code") == "invalid_params", "bad_joy_rejected", bad_joy)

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
            print(f"G68_LOG={log_path}")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--headful", action="store_true")
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=15.0)
    args = parser.parse_args()
    if not args.exe.is_file():
        print(f"G68_FAIL=exe_missing {args.exe}")
        return 2
    try:
        run(args.exe, args.keep, args.timeout, headless=not args.headful)
    except Exception as exc:  # noqa: BLE001 - acceptance harness must report, not traceback
        print(f"G68_ERROR={exc}")
        return 2
    print(f"G68_SUMMARY checks={CHECKS} failed={FAILED}")
    return 0 if FAILED == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
