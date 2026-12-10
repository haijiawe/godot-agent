#!/usr/bin/env python3
"""G66 acceptance: live game object layer, command discovery and native input.

Starts a real Godot game process and talks to its runtime endpoint directly.
Covers runtime.object tree/attach/inspect/get/set/call/release/list, command
list/describe, raw key/mouse input and the built-in action input regression.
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
TOKEN = "g66-token"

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
    tmp = Path(tempfile.mkdtemp(prefix="g66-game-"))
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
        print(f"G66_PASS={name}")
        return
    FAILED += 1
    print(f"G66_FAIL={name} {json.dumps(detail, ensure_ascii=False, default=str)}")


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


def run(exe: Path, keep: bool, timeout: float) -> None:
    tmp, project = copy_project()
    port = free_port()
    cmd = [
        str(exe),
        "--headless",
        "--path",
        str(project),
        f"--agent-runtime-port={port}",
        f"--agent-runtime-token={TOKEN}",
        "--agent-run-id=run_g66",
        "res://g4_game.tscn",
    ]
    log_path = tmp / "g66.log"
    log_file = log_path.open("wb")
    process = subprocess.Popen(cmd, cwd=project, stdout=log_file, stderr=subprocess.STDOUT)
    rpc: Rpc | None = None
    try:
        rpc = wait_connect(port, process, timeout)
        ready = rpc.call("runtime.ready")
        check(bool(ready.get("ok")), "ready", ready)
        state = ready["data"]
        check(int(state.get("object_handles", -1)) == 0, "object_handles_start_empty", state)
        check({"set_score", "get_state", "echo"}.issubset(set(state.get("commands", []))), "commands_registered", state)

        listed = rpc.call("runtime.commands")
        check(bool(listed.get("ok")), "command_list_ok", listed)
        commands = listed.get("data", {}).get("commands", [])
        by_name = {item.get("name"): item for item in commands}
        check("set_score" in by_name and "args" in by_name["set_score"].get("schema", {}), "command_schema_listed", by_name)
        described = rpc.call("runtime.commands", {"command": "set_score"})
        check(bool(described.get("ok")) and len(described.get("data", {}).get("commands", [])) == 1, "command_describe", described)
        missing_command = rpc.call("runtime.commands", {"command": "nope"})
        check(missing_command.get("code") == "not_found", "command_describe_not_found", missing_command)

        tree = rpc.call("runtime.object", {"action": "tree", "path": "/root/G4Game", "depth": 2})
        check(bool(tree.get("ok")), "tree_ok", tree)
        paths = [item.get("path") for item in tree.get("data", {}).get("nodes", [])]
        check("/root/G4Game" in paths and "/root/G4Game/Player" in paths, "tree_has_root_and_player", paths)

        bad_tree = rpc.call("runtime.object", {"action": "tree", "path": "/root/NotThere"})
        check(bad_tree.get("code") == "not_found", "tree_missing_not_found", bad_tree)

        root_attach = rpc.call("runtime.object", {"action": "attach", "path": "/root/G4Game"})
        check(bool(root_attach.get("ok")), "attach_root", root_attach)
        root_handle = int(root_attach["data"]["handle"])
        check(root_handle > 0 and root_attach["data"]["origin"] == "node", "attach_root_metadata", root_attach["data"])
        repeat = rpc.call("runtime.object", {"action": "attach", "path": "/root/G4Game"})
        check(int(repeat["data"]["handle"]) == root_handle and bool(repeat["data"]["existing"]), "attach_existing_reuses", repeat["data"])

        inspect = rpc.call("runtime.object", {"action": "inspect", "handle": root_handle, "names": ["hp", "get_player", "take_damage"]})
        check(bool(inspect.get("ok")), "inspect_ok", inspect)
        check("hp" in [p["name"] for p in inspect["data"]["properties"]], "inspect_property", inspect["data"])
        check("get_player" in [m["name"] for m in inspect["data"]["methods"]], "inspect_method", inspect["data"])
        check(inspect["data"]["missing"] == [], "inspect_no_missing", inspect["data"]["missing"])

        hp_get = rpc.call("runtime.object", {"action": "get", "handle": root_handle, "names": ["hp"]})
        check(bool(hp_get.get("ok")) and int(hp_get["data"]["properties"]["hp"]) == 10, "get_hp", hp_get)

        dry_set = rpc.call("runtime.object", {"action": "set", "handle": root_handle, "properties": {"hp": 7}, "dry_run": True})
        check(bool(dry_set.get("ok")) and bool(dry_set["data"].get("dry_run")), "set_dry_run", dry_set)
        check(int(rpc.call("runtime.object", {"action": "get", "handle": root_handle, "names": ["hp"]})["data"]["properties"]["hp"]) == 10, "dry_run_does_not_write")

        set_hp = rpc.call("runtime.object", {"action": "set", "handle": root_handle, "properties": {"hp": 7}})
        check(bool(set_hp.get("ok")), "set_hp", set_hp)
        check(bool(set_hp["data"].get("raw")) and not bool(set_hp["data"].get("undo_recorded")), "set_raw_metadata", set_hp["data"])
        check(int(rpc.call("runtime.object", {"action": "get", "handle": root_handle, "names": ["hp"]})["data"]["properties"]["hp"]) == 7, "set_hp_readback")

        call_read = rpc.call("runtime.object", {"action": "call", "handle": root_handle, "method": "get_hp"})
        check(bool(call_read.get("ok")) and int(call_read["data"]["result"]) == 7, "call_read_only", call_read)
        call_dry = rpc.call("runtime.object", {"action": "call", "handle": root_handle, "method": "take_damage", "args": [2], "dry_run": True})
        check(bool(call_dry.get("ok")) and bool(call_dry["data"].get("dry_run")), "call_dry_run", call_dry)
        call_write = rpc.call("runtime.object", {"action": "call", "handle": root_handle, "method": "take_damage", "args": [2]})
        check(bool(call_write.get("ok")) and int(call_write["data"]["result"]) == 5, "call_mutates", call_write)
        check(int(rpc.call("runtime.object", {"action": "get", "handle": root_handle, "names": ["hp"]})["data"]["properties"]["hp"]) == 5, "call_readback")

        player_call = rpc.call("runtime.object", {"action": "call", "handle": root_handle, "method": "get_player"})
        check(bool(player_call.get("ok")), "call_returns_object", player_call)
        player_handle = int(player_call["data"]["result"].get("handle", 0))
        check(player_handle > 0 and player_call["data"]["result"].get("attached"), "returned_object_auto_handle", player_call["data"])
        player_get = rpc.call("runtime.object", {"action": "get", "handle": player_handle, "names": ["position"]})
        check(bool(player_get.get("ok")) and "position" in player_get["data"]["properties"], "auto_handle_get_position", player_get)

        player_attach = rpc.call("runtime.object", {"action": "attach", "path": "/root/G4Game/Player"})
        check(bool(player_attach.get("ok")) and int(player_attach["data"]["handle"]) == player_handle, "auto_handle_matches_attach", player_attach)

        resource = rpc.call("runtime.object", {"action": "attach", "kind": "resource", "path": "res://probe.tres"})
        check(bool(resource.get("ok")) and resource["data"]["class"] == "Animation", "attach_resource", resource)
        res_handle = int(resource["data"]["handle"])
        length = rpc.call("runtime.object", {"action": "get", "handle": res_handle, "names": ["length"]})
        check(abs(float(length["data"]["properties"]["length"]) - 4.5) < 0.01, "resource_get_length", length)
        set_length = rpc.call("runtime.object", {"action": "set", "handle": res_handle, "properties": {"length": 3.25}})
        check(bool(set_length.get("ok")), "resource_set_length", set_length)
        check(abs(float(rpc.call("runtime.object", {"action": "get", "handle": res_handle, "names": ["length"]})["data"]["properties"]["length"]) - 3.25) < 0.01, "resource_length_readback")

        bad_resource = rpc.call("runtime.object", {"action": "attach", "kind": "resource", "path": "user://probe.tres"})
        check(bad_resource.get("code") == "invalid_params", "resource_non_res_rejected", bad_resource)
        bad_node = rpc.call("runtime.object", {"action": "attach", "path": "/root/NotThere"})
        check(bad_node.get("code") == "not_found", "node_missing_not_found", bad_node)
        bad_action = rpc.call("runtime.object", {"action": "nope"})
        check(bad_action.get("code") == "invalid_params" and "tree" in bad_action["data"].get("allowed", []), "unknown_action_lists_allowed", bad_action)
        bad_handle = rpc.call("runtime.object", {"action": "inspect", "handle": 99999})
        check(bad_handle.get("code") == "not_found", "unknown_handle", bad_handle)

        add_dry = rpc.call("runtime.object", {
            "action": "add", "parent": "/root/G4Game", "type": "Node2D", "name": "G66Spawn", "dry_run": True,
        })
        check(bool(add_dry.get("ok")) and bool(add_dry["data"].get("would_add")), "add_dry_run", add_dry)
        added = rpc.call("runtime.object", {
            "action": "add", "parent": "/root/G4Game", "type": "Node2D", "name": "G66Spawn",
            "properties": {"position": [12.0, 34.0]},
        })
        check(bool(added.get("ok")) and str(added["data"].get("path", "")).endswith("/G66Spawn"), "add_live_node", added)
        spawn_path = str(added["data"].get("path", ""))
        spawn_handle = int(added["data"].get("handle", 0))
        check(spawn_handle > 0 and spawn_path == "/root/G4Game/G66Spawn", "add_returns_handle", added["data"])
        spawn_pos = rpc.call("runtime.object", {"action": "get", "handle": spawn_handle, "names": ["position"]})
        pos = spawn_pos.get("data", {}).get("properties", {}).get("position", {})
        if isinstance(pos, dict):
            pos_x, pos_y = float(pos.get("x", 0)), float(pos.get("y", 0))
        else:
            pos_x, pos_y = float(pos[0]), float(pos[1])
        check(abs(pos_x - 12.0) < 0.01 and abs(pos_y - 34.0) < 0.01, "add_applies_properties", spawn_pos)
        tree_after_add = rpc.call("runtime.object", {"action": "tree", "path": "/root/G4Game", "depth": 2})
        spawn_paths = [item.get("path") for item in tree_after_add["data"]["nodes"]]
        check(spawn_path in spawn_paths, "tree_sees_added_node", spawn_paths)

        bad_add = rpc.call("runtime.object", {
            "action": "add", "parent": "/root/G4Game", "type": "Resource",
        })
        check(bad_add.get("code") == "invalid_params", "add_rejects_non_node", bad_add)

        reparented = rpc.call("runtime.object", {
            "action": "reparent", "path": spawn_path, "parent": "/root/G4Game/Player",
        })
        check(bool(reparented.get("ok")) and reparented["data"].get("new_path") == "/root/G4Game/Player/G66Spawn", "reparent_live_node", reparented)
        readded = rpc.call("runtime.object", {"action": "attach", "path": "/root/G4Game/Player/G66Spawn"})
        check(bool(readded.get("ok")) and int(readded["data"]["handle"]) == spawn_handle, "reparent_keeps_handle", readded)

        remove_dry = rpc.call("runtime.object", {"action": "remove", "path": "/root/G4Game/Player/G66Spawn", "dry_run": True})
        check(bool(remove_dry.get("ok")) and bool(remove_dry["data"].get("would_remove")), "remove_dry_run", remove_dry)
        removed = rpc.call("runtime.object", {"action": "remove", "path": "/root/G4Game/Player/G66Spawn"})
        check(bool(removed.get("ok")) and bool(removed["data"].get("queued_free")), "remove_live_node", removed)
        wait_frame(rpc, int(rpc.call("runtime.state")["data"]["frame"]) + 2)
        tree_after_remove = rpc.call("runtime.object", {"action": "tree", "path": "/root/G4Game", "depth": 2})
        remain = [item.get("path") for item in tree_after_remove["data"]["nodes"]]
        check("/root/G4Game/Player/G66Spawn" not in remain, "queue_free_removes_node", remain)

        root_remove = rpc.call("runtime.object", {"action": "remove", "path": "/root/G4Game"})
        check(root_remove.get("code") == "invalid_params", "remove_current_scene_root_rejected", root_remove)

        listed_handles = rpc.call("runtime.object", {"action": "list"})
        check(bool(listed_handles.get("ok")) and int(listed_handles["data"]["count"]) >= 3, "list_handles", listed_handles)

        released = rpc.call("runtime.object", {"action": "release", "handle": player_handle})
        check(bool(released.get("ok")) and bool(released["data"].get("object_preserved")), "release_preserves_node", released)
        stale = rpc.call("runtime.object", {"action": "get", "handle": player_handle, "names": ["position"]})
        check(stale.get("code") == "stale_handle", "released_handle_stale", stale)
        reattach = rpc.call("runtime.object", {"action": "attach", "path": "/root/G4Game/Player"})
        check(bool(reattach.get("ok")) and int(reattach["data"]["handle"]) != player_handle, "reattach_after_release", reattach)

        key_event = rpc.call("runtime.input", {"kind": "key", "keycode": "A", "pressed": True})
        check(bool(key_event.get("ok")), "key_press_ok", key_event)
        start = int(key_event["data"]["frame"])
        wait_frame(rpc, start + 2)
        key_state = rpc.call("runtime.command", {"command": "get_state", "args": {}})["data"]["value"]
        check(key_state.get("last_key") == "A", "key_reached_game", key_state)
        check(bool(rpc.call("runtime.input", {"kind": "key", "keycode": "A", "pressed": False}).get("ok")), "key_release_ok")

        mouse = rpc.call("runtime.input", {"kind": "mouse_button", "button": "left", "pressed": True, "position": [0.5, 0.5]})
        check(bool(mouse.get("ok")), "mouse_press_ok", mouse)
        mouse_state = rpc.call("runtime.command", {"command": "get_state", "args": {}})["data"]["value"]
        check(int(mouse_state.get("last_mouse_button", 0)) == 1, "mouse_button_reached_game", mouse_state)
        check(int(mouse_state.get("mouse_clicks", 0)) >= 1, "mouse_click_counted", mouse_state)
        check(bool(rpc.call("runtime.input", {"kind": "mouse_button", "button": "left", "pressed": False, "position": [0.5, 0.5]}).get("ok")), "mouse_release_ok")

        motion = rpc.call("runtime.input", {"kind": "mouse_motion", "position": [0.25, 0.75]})
        check(bool(motion.get("ok")), "mouse_motion_ok", motion)
        motion_state = rpc.call("runtime.command", {"command": "get_state", "args": {}})["data"]["value"]
        pos = motion_state.get("last_mouse_position", [])
        check(len(pos) == 2 and abs(float(pos[0]) - 0.25 * motion.get("data", {}).get("viewport_width", 0)) < 2.0,
              "mouse_motion_reached_game", {"pos": pos, "data": motion.get("data")})

        wheel = rpc.call("runtime.input", {"kind": "mouse_wheel", "pressed": True, "position": [0.5, 0.5], "factor": 2.5})
        check(bool(wheel.get("ok")), "mouse_wheel_ok", wheel)
        wheel_state = rpc.call("runtime.command", {"command": "get_state", "args": {}})["data"]["value"]
        check(abs(float(wheel_state.get("last_wheel_factor", 0.0)) - 2.5) < 0.01, "mouse_wheel_factor_reached_game", wheel_state)

        touch = rpc.call("runtime.input", {"kind": "touch", "index": 1, "pressed": True, "position": [0.2, 0.3]})
        check(bool(touch.get("ok")) and int(touch["data"].get("index", -1)) == 1, "touch_press_ok", touch)
        touch_state = rpc.call("runtime.command", {"command": "get_state", "args": {}})["data"]["value"]
        check(int(touch_state.get("touch_presses", 0)) >= 1, "touch_press_reached_game", touch_state)
        check(int(touch_state.get("last_touch_index", -1)) == 1, "touch_index_reached_game", touch_state)
        check(bool(rpc.call("runtime.input", {"kind": "touch", "index": 1, "pressed": False, "position": [0.2, 0.3]}).get("ok")), "touch_release_ok")
        touch_release_state = rpc.call("runtime.command", {"command": "get_state", "args": {}})["data"]["value"]
        check(int(touch_release_state.get("touch_releases", 0)) >= 1, "touch_release_reached_game", touch_release_state)

        touch_drag = rpc.call("runtime.input", {
            "kind": "touch_drag", "index": 2, "from": [0.2, 0.3], "to": [0.6, 0.7], "steps": 5,
        })
        check(bool(touch_drag.get("ok")) and int(touch_drag["data"].get("drag_events", 0)) >= 6, "touch_drag_ok", touch_drag)
        touch_drag_state = rpc.call("runtime.command", {"command": "get_state", "args": {}})["data"]["value"]
        check(int(touch_drag_state.get("touch_drag_count", 0)) >= 5, "touch_drag_reached_game", touch_drag_state)

        bad_touch = rpc.call("runtime.input", {"kind": "touch", "pressed": True})
        check(bad_touch.get("code") == "invalid_params", "touch_without_position_rejected", bad_touch)
        bad_key = rpc.call("runtime.input", {"kind": "key", "keycode": "NotAKey"})
        check(bad_key.get("code") == "invalid_params", "bad_key_rejected", bad_key)
        bad_button = rpc.call("runtime.input", {"kind": "mouse_button", "button": "thumb", "pressed": True})
        check(bad_button.get("code") == "invalid_params", "bad_mouse_button_rejected", bad_button)

        action = rpc.call("runtime.input", {"action": "jump", "pressed": True})
        check(bool(action.get("ok")), "action_input_still_works", action)
        check(bool(rpc.call("runtime.input", {"action": "jump", "pressed": False}).get("ok")), "action_release_still_works")

        quit_result = rpc.call("runtime.quit")
        check(bool(quit_result.get("ok")), "quit_ok", quit_result)
        process.wait(timeout=20)
        check(process.returncode == 0, "game_exit_clean", process.returncode)
        print(f"G66_LOG={log_path}")
    finally:
        if rpc is not None:
            rpc.close()
        if process.poll() is None:
            process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
        log_file.close()
        if not keep:
            shutil.rmtree(tmp, ignore_errors=True)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=30.0)
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G66_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    try:
        run(args.exe, args.keep, args.timeout)
    except Exception as exc:  # noqa: BLE001 - driver reports the failure
        print(f"G66_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    print(f"G66_RESULT={'PASS' if FAILED == 0 else 'FAIL'} checks={CHECKS} failed={FAILED}")
    return 0 if FAILED == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
