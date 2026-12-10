#!/usr/bin/env python3
"""G4 acceptance driver: real game process, runtime control endpoint.

Covers runtime.input / runtime.time / runtime.step / runtime.command against a
real Godot game process (no --editor). The fixture registers commands from
GDScript and polls an InputMap action in _process. Standard library only.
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
TOKEN = "g4-token"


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
    tmp = Path(tempfile.mkdtemp(prefix="g4-game-"))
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


def wait_scene_path(rpc: Rpc, suffix: str, timeout: float = 3.0) -> dict:
    deadline = time.monotonic() + timeout
    state: dict = {}
    while time.monotonic() < deadline:
        state = rpc.call("runtime.scene", {"action": "state"})
        if state.get("ok") and str(state.get("data", {}).get("scene_path", "")).endswith(suffix):
            return state["data"]
        time.sleep(0.005)
    raise RuntimeError(f"scene path {suffix} not reached: {state}")


def expect(condition: bool, name: str, detail: object = None) -> None:
    if condition:
        print(f"G4_PASS={name}")
        return
    print(f"G4_FAIL={name} {json.dumps(detail, ensure_ascii=False)}")
    raise AssertionError(name)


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
        "--agent-run-id=run_g4",
        "res://g4_game.tscn",
    ]
    log_path = tmp / "g4.log"
    log_file = log_path.open("wb")
    process = subprocess.Popen(cmd, cwd=project, stdout=log_file, stderr=subprocess.STDOUT)
    rpc: Rpc | None = None
    try:
        rpc = wait_connect(port, process, timeout)
        ready = rpc.call("runtime.ready")
        expect(bool(ready.get("ok")), "ready", ready)
        data = ready["data"]
        expect(int(data["frame"]) >= 0, "state_has_frame", data)
        commands = set(data.get("commands", []))
        expect({"set_score", "get_state", "echo"}.issubset(commands), "commands_registered", sorted(commands))

        scene = rpc.call("runtime.scene", {"action": "state"})
        expect(bool(scene.get("ok")), "scene_state_ok", scene)
        expect(str(scene["data"].get("scene_path", "")).endswith("g4_game.tscn"), "scene_state_path", scene)
        expect(not bool(scene["data"].get("paused")), "scene_initially_running", scene)

        paused = rpc.call("runtime.scene", {"action": "pause"})
        expect(bool(paused.get("ok")) and bool(paused["data"].get("paused")), "scene_pause", paused)
        resumed = rpc.call("runtime.scene", {"action": "resume"})
        expect(bool(resumed.get("ok")) and not bool(resumed["data"].get("paused")), "scene_resume", resumed)

        bad_scene = rpc.call("runtime.scene", {"action": "change", "scene_path": "g4_other.tscn"})
        expect(bad_scene.get("code") == "invalid_params", "scene_change_needs_res_path", bad_scene)
        missing_scene = rpc.call("runtime.scene", {"action": "change", "scene_path": "res://missing.tscn"})
        expect(missing_scene.get("code") == "not_found", "scene_change_missing", missing_scene)

        unknown = rpc.call("runtime.input", {"action": "not_an_action", "pressed": True})
        expect(unknown.get("code") == "not_found", "unknown_action_not_found", unknown)
        expect("jump" in unknown.get("data", {}).get("available", []), "action_available", unknown)

        pressed = rpc.call("runtime.input", {"action": "jump", "pressed": True})
        expect(bool(pressed.get("ok")), "input_press", pressed)
        expect("jump" in pressed["data"].get("pressed_actions", []), "action_is_pressed", pressed)

        start = int(pressed["data"]["frame"])
        stepped = rpc.call("runtime.step", {"frames": 10})
        expect(bool(stepped.get("ok")), "step_requested", stepped)
        target = int(stepped["data"]["target_frame"])
        state = wait_frame(rpc, target)
        expect(int(state["frame"]) >= start + 10, "step_advanced_frames", state)

        observed = rpc.call("runtime.command", {"command": "get_state", "args": {}})
        expect(bool(observed.get("ok")), "command_ok", observed)
        jump_frames = int(observed["data"]["value"]["jump_frames"])
        expect(jump_frames > 0, "input_reached_game_loop", observed["data"]["value"])

        released = rpc.call("runtime.input", {"action": "jump", "pressed": False})
        expect(bool(released.get("ok")), "input_release", released)
        expect("jump" not in released["data"].get("pressed_actions", []), "action_released", released)

        frozen = rpc.call("runtime.time", {"freeze": True, "scale_percent": 100})
        expect(bool(frozen.get("ok")) and bool(frozen["data"].get("frozen")), "time_frozen", frozen)
        first = frozen["data"]
        time.sleep(0.35)
        second = rpc.call("runtime.state")["data"]
        expect(int(second["frame"]) > int(first["frame"]), "frames_continue_while_frozen", {"first": first["frame"], "second": second["frame"]})
        expect(float(second["elapsed_ms"]) - float(first["elapsed_ms"]) < 1.0, "game_time_stops_while_frozen", {"first": first["elapsed_ms"], "second": second["elapsed_ms"]})

        unfrozen = rpc.call("runtime.time", {"freeze": False, "scale_percent": 100})
        expect(bool(unfrozen.get("ok")) and not bool(unfrozen["data"].get("frozen")), "time_unfrozen", unfrozen)
        before = unfrozen["data"]
        time.sleep(0.2)
        after = rpc.call("runtime.state")["data"]
        expect(float(after["elapsed_ms"]) > float(before["elapsed_ms"]) + 50.0, "game_time_resumes", {"before": before["elapsed_ms"], "after": after["elapsed_ms"]})

        set_score = rpc.call("runtime.command", {"command": "set_score", "args": {"value": 7}})
        expect(bool(set_score.get("ok")) and int(set_score["data"]["value"]["score"]) == 7, "command_set_score", set_score)

        echo = rpc.call("runtime.command", {"command": "echo", "args": {"text": "hello"}})
        expect(bool(echo.get("ok")) and echo["data"]["value"] == "hello", "command_echo", echo)

        missing = rpc.call("runtime.command", {"command": "not_registered", "args": {}})
        expect(missing.get("code") == "not_found", "command_not_found", missing)
        expect("set_score" in missing.get("data", {}).get("available", []), "commands_listed", missing)

        bad_type = rpc.call("runtime.command", {"command": "set_score", "args": {"value": "seven"}})
        expect(bad_type.get("code") == "invalid_params", "command_type_checked", bad_type)

        bad_arg = rpc.call("runtime.command", {"command": "echo", "args": {"text": "x", "extra": 1}})
        expect(bad_arg.get("code") == "invalid_params", "command_unknown_arg_rejected", bad_arg)

        change = rpc.call("runtime.scene", {"action": "change", "scene_path": "res://g4_other.tscn"})
        expect(bool(change.get("ok")) and bool(change["data"].get("accepted")), "scene_change_accepted", change)
        other = wait_scene_path(rpc, "g4_other.tscn")
        expect(other.get("scene_name") == "Other", "scene_change_applied", other)
        reloaded = rpc.call("runtime.scene", {"action": "reload"})
        expect(bool(reloaded.get("ok")) and bool(reloaded["data"].get("accepted")), "scene_reload_accepted", reloaded)
        after_reload = wait_scene_path(rpc, "g4_other.tscn")
        expect(after_reload.get("scene_name") == "Other", "scene_reload_applied", after_reload)

        quit_result = rpc.call("runtime.quit")
        expect(bool(quit_result.get("ok")), "quit_ok", quit_result)
        process.wait(timeout=20)
        expect(process.returncode == 0, "game_exit_clean", process.returncode)
        print(f"G4_LOG={log_path}")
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


def run_editor(exe: Path, keep: bool, timeout: float) -> None:
    tmp, project = copy_project()
    cmd = [
        str(exe),
        "--editor",
        "--headless",
        "--path",
        str(project),
        "--agent-allow-danger",
    ]
    log_path = tmp / "g4-editor.log"
    try:
        completed = subprocess.run(
            cmd,
            cwd=project,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout,
        )
        output = (completed.stdout or "") + "\n" + (completed.stderr or "")
        log_path.write_text(output, encoding="utf-8")
        if completed.returncode != 0:
            raise RuntimeError(f"editor exited {completed.returncode}\n{output[-4000:]}")
        if "G4_PROBE_RESULT=PASS" not in output:
            raise RuntimeError(f"editor probe did not pass\n{output[-4000:]}")
        if "G4_PROBE_FAILURES=0" not in output:
            raise RuntimeError(f"editor probe reported failures\n{output[-4000:]}")
        expected = {
            "host_present",
            "run_started",
            "run_ready",
            "unknown_action",
            "input_pressed",
            "step_advanced",
            "input_reached_game",
            "input_released",
            "time_frozen",
            "game_time_frozen",
            "time_unfrozen",
            "command_set_score",
            "command_not_found",
            "command_type_checked",
            "run_stopped",
        }
        missing = sorted(name for name in expected if f"G4_PROBE_PASS={name}" not in output)
        if missing:
            raise RuntimeError(f"editor probe missing checks: {missing}\n{output[-4000:]}")
        print(f"G4_EDITOR_LOG={log_path}")
    finally:
        if not keep:
            shutil.rmtree(tmp, ignore_errors=True)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--editor", action="store_true")
    parser.add_argument("--timeout", type=float, default=30.0)
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G4_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    try:
        if args.editor:
            run_editor(args.exe, args.keep, max(args.timeout, 120.0))
        else:
            run(args.exe, args.keep, args.timeout)
    except Exception as exc:  # noqa: BLE001 - driver reports the failure
        print(f"G4_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    print("G4_RESULT=PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
