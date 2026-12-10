#!/usr/bin/env python3
"""G67 acceptance: live game Control query/click and atomic drag gestures.

Starts a real Godot game process and talks to its runtime endpoint directly.
Covers runtime.ui query filters, path-based click, hidden/disabled/ignore/
zero-size/subviewport rejection, dry-run, and runtime.input kind=drag with
multiple motion events.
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
FIXTURE = ROOT / "tests" / "fixtures" / "g4-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
TOKEN = "g67-token"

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
    tmp = Path(tempfile.mkdtemp(prefix="g67-game-"))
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
        print(f"G67_PASS={name}")
        return
    FAILED += 1
    print(f"G67_FAIL={name} {json.dumps(detail, ensure_ascii=False, default=str)}")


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


def run(exe: Path, keep: bool, timeout: float, headless: bool = True) -> None:
    tmp, project = copy_project()
    port = free_port()
    cmd = [
        str(exe),
    ]
    if headless:
        cmd.append("--headless")
    cmd += [
        "--path",
        str(project),
        f"--agent-runtime-port={port}",
        f"--agent-runtime-token={TOKEN}",
        "--agent-run-id=run_g67",
        "res://g4_game.tscn",
    ]
    log_path = tmp / "g67.log"
    log_file = log_path.open("wb")
    process = subprocess.Popen(cmd, cwd=project, stdout=log_file, stderr=subprocess.STDOUT)
    rpc: Rpc | None = None
    try:
        rpc = wait_connect(port, process, timeout)
        ready = rpc.call("runtime.ready")
        check(bool(ready.get("ok")), "ready", ready)
        frame = int(ready["data"]["frame"])

        query = rpc.call("runtime.ui", {
            "action": "query",
            "path": "/root/G4Game/UI",
            "depth": 4,
            "limit": 100,
        })
        check(bool(query.get("ok")), "ui_query_ok", query)
        controls = query.get("data", {}).get("controls", [])
        by_path = {item.get("path"): item for item in controls}
        start_path = "/root/G4Game/UI/Root/StartButton"
        check(len(controls) >= 5, "ui_query_finds_controls", [item.get("path") for item in controls])
        start = by_path.get(start_path, {})
        check(start.get("class") == "Button", "ui_query_button_class", start)
        check(start.get("text") == "Start Game", "ui_query_button_text", start)
        check(start.get("visible_in_tree") is True, "ui_query_button_visible", start)
        check(start.get("disabled") is False, "ui_query_button_enabled", start)
        rect = start.get("rect", [])
        center = start.get("center", [])
        check(len(rect) == 4 and abs(rect[2] - 160.0) < 0.5 and abs(rect[3] - 48.0) < 0.5,
              "ui_query_button_rect", rect)
        check(len(center) == 2 and abs(center[0] - 120.0) < 0.5 and abs(center[1] - 64.0) < 0.5,
              "ui_query_button_center", center)

        disabled = by_path.get("/root/G4Game/UI/Root/DisabledButton", {})
        check(disabled.get("disabled") is True, "ui_query_disabled_flag", disabled)

        hidden_visible = by_path.get("/root/G4Game/UI/Root/HiddenButton")
        check(hidden_visible is None, "ui_query_visible_only_hides_hidden", by_path.keys())
        all_query = rpc.call("runtime.ui", {
            "action": "query",
            "path": "/root/G4Game/UI",
            "depth": 4,
            "visible_only": False,
        })
        all_paths = [item.get("path") for item in all_query.get("data", {}).get("controls", [])]
        check("/root/G4Game/UI/Root/HiddenButton" in all_paths, "ui_query_visible_only_false_includes_hidden", all_paths)

        text_query = rpc.call("runtime.ui", {
            "action": "query",
            "path": "/root/G4Game/UI",
            "text": "Start",
        })
        text_matches = text_query.get("data", {}).get("controls", [])
        check(len(text_matches) == 1 and text_matches[0].get("path") == start_path, "ui_query_text_filter", text_matches)

        type_query = rpc.call("runtime.ui", {
            "action": "query",
            "path": "/root/G4Game/UI",
            "type": "Button",
        })
        type_paths = [item.get("path") for item in type_query.get("data", {}).get("controls", [])]
        check(start_path in type_paths and "/root/G4Game/UI/Root/NameEdit" not in type_paths,
              "ui_query_type_filter", type_paths)

        name_path = "/root/G4Game/UI/Root/NameEdit"
        focus = rpc.call("runtime.ui", {"action": "focus", "path": name_path})
        check(bool(focus.get("ok")) and focus["data"].get("focused") is True, "ui_focus_ok", focus)
        focus_dry = rpc.call("runtime.ui", {"action": "focus", "path": "/root/G4Game/UI/Root/StartButton", "dry_run": True})
        check(bool(focus_dry.get("ok")) and focus_dry["data"].get("would_focus") is True,
              "ui_focus_dry_run", focus_dry)
        check(focus_dry["data"].get("focused") is False, "ui_focus_dry_run_does_not_focus", focus_dry["data"])
        label_focus = rpc.call("runtime.ui", {"action": "focus", "path": "/root/G4Game/UI/Root/ScoreLabel"})
        check(label_focus.get("code") == "precondition_failed" and
              label_focus.get("data", {}).get("reason") == "focus_mode_none",
              "ui_focus_non_focusable_rejected", label_focus)

        type_dry = rpc.call("runtime.ui", {
            "action": "type", "path": name_path, "text": "Dry", "clear": True, "dry_run": True,
        })
        check(bool(type_dry.get("ok")) and type_dry["data"].get("would_type") is True,
              "ui_type_dry_run", type_dry)
        check(type_dry["data"].get("text_after") == "Player", "ui_type_dry_run_keeps_text", type_dry["data"])

        typed = rpc.call("runtime.ui", {
            "action": "type", "path": name_path, "text": "Hero", "clear": True, "submit": True,
        })
        check(bool(typed.get("ok")) and typed["data"].get("typed") is True, "ui_type_ok", typed)
        check(typed["data"].get("text_before") == "Player" and typed["data"].get("text_after") == "Hero",
              "ui_type_replaces_text", typed["data"])
        check(typed["data"].get("submitted") is True, "ui_type_submitted", typed["data"])
        wait_frame(rpc, frame + 2)
        typed_state = game_state(rpc)
        check(typed_state.get("last_submitted") == "Hero", "ui_type_reaches_text_submitted", typed_state)
        check(typed_state.get("last_ui_action") == "name_submit", "ui_type_submit_action", typed_state)

        appended = rpc.call("runtime.ui", {"action": "type", "path": name_path, "text": "_II"})
        check(bool(appended.get("ok")) and appended["data"].get("text_after") == "Hero_II",
              "ui_type_appends_at_caret", appended)
        non_text = rpc.call("runtime.ui", {"action": "type", "path": start_path, "text": "x"})
        check(non_text.get("code") == "invalid_params", "ui_type_non_text_rejected", non_text)

        scroll_path = "/root/G4Game/UI/Root/Scroll"
        scroll_child = "/root/G4Game/UI/Root/Scroll/VBox/BottomButton"
        before_scroll = rpc.call("runtime.ui", {"action": "scroll", "path": scroll_path, "delta_y": 0})
        check(before_scroll.get("data", {}).get("scroll_before") == [0, 0],
              "ui_scroll_initial_position", before_scroll)
        scroll_dry = rpc.call("runtime.ui", {
            "action": "scroll", "path": scroll_path, "child": scroll_child, "dry_run": True,
        })
        check(bool(scroll_dry.get("ok")) and scroll_dry["data"].get("would_scroll") is True,
              "ui_scroll_dry_run", scroll_dry)
        scrolled = rpc.call("runtime.ui", {"action": "scroll", "path": scroll_path, "child": scroll_child})
        check(bool(scrolled.get("ok")) and scrolled["data"].get("scroll_after", [0, 0])[1] > 0,
              "ui_scroll_child_into_view", scrolled)
        reset = rpc.call("runtime.ui", {"action": "scroll", "path": scroll_path, "absolute_y": 0})
        check(bool(reset.get("ok")) and reset["data"].get("scroll_after", [1, 1])[1] == 0,
              "ui_scroll_absolute", reset)
        delta = rpc.call("runtime.ui", {"action": "scroll", "path": scroll_path, "delta_y": 30})
        check(bool(delta.get("ok")) and delta["data"].get("scroll_after", [0, 0])[1] == 30,
              "ui_scroll_delta", delta)
        ancestor_scroll = rpc.call("runtime.ui", {"action": "scroll", "path": scroll_child})
        check(bool(ancestor_scroll.get("ok")) and
              ancestor_scroll["data"].get("container") == scroll_path,
              "ui_scroll_uses_ancestor_container", ancestor_scroll)
        foreign_child = rpc.call("runtime.ui", {
            "action": "scroll", "path": scroll_path, "child": "/root/G4Game/UI/Root/StartButton",
        })
        check(foreign_child.get("code") == "invalid_params",
              "ui_scroll_rejects_foreign_child", foreign_child)

        missing_root = rpc.call("runtime.ui", {"action": "query", "path": "/root/NotThere"})
        check(missing_root.get("code") == "not_found", "ui_query_missing_root", missing_root)

        hidden_click = rpc.call("runtime.ui", {
            "action": "click",
            "path": "/root/G4Game/UI/Root/HiddenButton",
        })
        check(hidden_click.get("code") == "not_clickable" and hidden_click.get("data", {}).get("reason") == "hidden",
              "ui_click_hidden_rejected", hidden_click)

        disabled_click = rpc.call("runtime.ui", {
            "action": "click",
            "path": "/root/G4Game/UI/Root/DisabledButton",
        })
        check(disabled_click.get("code") == "not_clickable" and disabled_click.get("data", {}).get("reason") == "disabled",
              "ui_click_disabled_rejected", disabled_click)

        ignore_click = rpc.call("runtime.ui", {
            "action": "click",
            "path": "/root/G4Game/UI/Root/IgnorePanel",
        })
        check(ignore_click.get("code") == "not_clickable" and
              ignore_click.get("data", {}).get("reason") == "mouse_filter_ignore",
              "ui_click_mouse_filter_ignore_rejected", ignore_click)

        zero_click = rpc.call("runtime.ui", {
            "action": "click",
            "path": "/root/G4Game/UI/Root/ZeroControl",
        })
        check(zero_click.get("code") == "not_clickable" and zero_click.get("data", {}).get("reason") == "zero_size",
              "ui_click_zero_size_rejected", zero_click)

        sub_query = rpc.call("runtime.ui", {
            "action": "query",
            "path": "/root/G4Game/SubViewport",
        })
        sub_controls = sub_query.get("data", {}).get("controls", [])
        check(any(item.get("path") == "/root/G4Game/SubViewport/SubRoot" for item in sub_controls),
              "ui_query_sees_subviewport_control", sub_controls)
        sub_click = rpc.call("runtime.ui", {
            "action": "click",
            "path": "/root/G4Game/SubViewport/SubRoot",
        })
        check(
            bool(sub_click.get("ok"))
            and sub_click.get("data", {}).get("viewport") == "/root/G4Game/SubViewport"
            and bool(sub_click.get("data", {}).get("clicked")),
            "ui_click_subviewport_supported",
            sub_click,
        )

        non_control = rpc.call("runtime.ui", {"action": "click", "path": "/root/G4Game/Player"})
        check(non_control.get("code") == "invalid_params", "ui_click_non_control_rejected", non_control)

        missing_click = rpc.call("runtime.ui", {"action": "click", "path": "/root/G4Game/UI/Root/Nope"})
        check(missing_click.get("code") == "not_found", "ui_click_missing_target", missing_click)

        dry = rpc.call("runtime.ui", {"action": "click", "path": start_path, "dry_run": True})
        check(bool(dry.get("ok")) and dry["data"].get("would_click") is True, "ui_click_dry_run", dry)
        check(dry["data"].get("clicked") is False, "ui_click_dry_run_does_not_click", dry["data"])
        check(game_state(rpc).get("ui_clicks") == 0, "ui_click_dry_run_leaves_game_unchanged")

        clicked = rpc.call("runtime.ui", {"action": "click", "path": start_path})
        check(bool(clicked.get("ok")) and clicked["data"].get("clicked") is True, "ui_click_ok", clicked)
        check(clicked["data"].get("button") == 1, "ui_click_left_button", clicked["data"])
        wait_frame(rpc, frame + 3)
        state_after_click = game_state(rpc)
        check(state_after_click.get("ui_clicks") == 1, "ui_click_reached_button", state_after_click)
        check(state_after_click.get("last_ui_action") == "start", "ui_click_action_payload", state_after_click)

        wheel_click = rpc.call("runtime.ui", {"action": "click", "path": start_path, "button": "wheel_up"})
        check(wheel_click.get("code") == "invalid_params", "ui_click_rejects_wheel", wheel_click)

        before_drag = game_state(rpc)
        drag = rpc.call("runtime.input", {
            "kind": "drag",
            "from": [0.2, 0.2],
            "to": [0.6, 0.6],
            "steps": 4,
            "button": "left",
        })
        check(bool(drag.get("ok")), "drag_ok", drag)
        check(drag["data"].get("steps") == 4, "drag_steps_echo", drag["data"])
        check(drag["data"].get("motion_events") == 5, "drag_motion_event_count", drag["data"])
        check(drag["data"].get("pressed") is True and drag["data"].get("released") is True, "drag_press_release", drag["data"])
        wait_frame(rpc, frame + 6)
        after_drag = game_state(rpc)
        check(int(after_drag.get("mouse_clicks", 0)) == int(before_drag.get("mouse_clicks", 0)) + 1,
              "drag_pressed_once", after_drag)
        check(int(after_drag.get("mouse_motion_count", 0)) >= int(before_drag.get("mouse_motion_count", 0)) + 5,
              "drag_sent_motion_steps", after_drag)
        viewport_w = float(drag["data"]["viewport_width"])
        viewport_h = float(drag["data"]["viewport_height"])
        last_position = after_drag.get("last_mouse_position", [0, 0])
        check(abs(float(last_position[0]) - viewport_w * 0.6) <= 2.0 and
              abs(float(last_position[1]) - viewport_h * 0.6) <= 2.0,
              "drag_finished_at_target", {"last": last_position, "viewport": [viewport_w, viewport_h]})

        bad_drag = rpc.call("runtime.input", {"kind": "drag", "to": [0.5, 0.5]})
        check(bad_drag.get("code") == "invalid_params", "drag_missing_from_rejected", bad_drag)
        wheel_drag = rpc.call("runtime.input", {
            "kind": "drag", "from": [0.1, 0.1], "to": [0.2, 0.2], "button": "wheel_up",
        })
        check(wheel_drag.get("code") == "invalid_params", "drag_rejects_wheel", wheel_drag)

        rpc.call("runtime.release_all")
        check(game_state(rpc).get("ui_clicks") == 1, "release_all_preserves_game_state")
        quit_reply = rpc.call("runtime.quit")
        check(bool(quit_reply.get("ok")), "quit_ok", quit_reply)
        process.wait(timeout=10)
        check(process.returncode == 0, "game_exit_clean", process.returncode)
    finally:
        if rpc is not None:
            rpc.close()
        log_file.close()
        if process.poll() is None:
            process.kill()
        if keep:
            print(f"G67_LOG={log_path}")
        else:
            shutil.rmtree(tmp, ignore_errors=True)
    print(f"G67_RESULT={'PASS' if FAILED == 0 else 'FAIL'} checks={CHECKS} failed={FAILED}")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=30.0)
    parser.add_argument("--headful", action="store_true", help="run with a real window instead of --headless")
    args = parser.parse_args()
    run(args.exe, args.keep, args.timeout, headless=not args.headful)
    return 0 if FAILED == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
