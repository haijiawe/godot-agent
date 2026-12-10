#!/usr/bin/env python3
"""G100 acceptance: a real game process must be a playable vertical slice.

This is deliberately not a "tool exists" test. It launches the fixture as a
game (no --editor), drives the title screen through runtime.ui, plays with
runtime.input, exercises every gameplay subsystem through the game's own
runtime command surface, and inspects the resulting state/save/screenshot.
Standard library only.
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
FIXTURE = ROOT / "tests" / "fixtures" / "g100-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
TOKEN = "g100-token"
CHECKS = 0
FAILED = 0


class Rpc:
    def __init__(self, port: int, timeout: float = 8.0) -> None:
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
    tmp = Path(tempfile.mkdtemp(prefix="g100-game-"))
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
        print(f"G100_PASS={name}")
        return
    FAILED += 1
    print(f"G100_FAIL={name} {json.dumps(detail, ensure_ascii=False, default=str)}")


def wait_frame(rpc: Rpc, target: int, timeout: float = 8.0) -> dict:
    deadline = time.monotonic() + timeout
    state: dict = {}
    while time.monotonic() < deadline:
        state = rpc.call("runtime.state")
        if not state.get("ok"):
            raise RuntimeError(f"runtime.state failed: {state}")
        if int(state["data"]["frame"]) >= target:
            return state["data"]
        time.sleep(0.004)
    raise RuntimeError(f"frame target {target} not reached: {state}")


def step(rpc: Rpc, frames: int = 1) -> dict:
    reply = rpc.call("runtime.step", {"frames": frames})
    if not reply.get("ok"):
        raise RuntimeError(f"runtime.step failed: {reply}")
    return wait_frame(rpc, int(reply["data"]["target_frame"]))


def command(rpc: Rpc, name: str, args: dict | None = None) -> dict:
    reply = rpc.call("runtime.command", {"command": name, "args": args or {}})
    if not reply.get("ok"):
        raise RuntimeError(f"{name} failed: {reply}")
    value = reply["data"]["value"]
    if not isinstance(value, dict):
        raise RuntimeError(f"{name} returned non-dict: {value!r}")
    return value


def state(rpc: Rpc) -> dict:
    return command(rpc, "g100_state")


def wait_state(rpc: Rpc, predicate, max_frames: int = 240) -> dict:
    current: dict = {}
    for _ in range(max_frames):
        current = state(rpc)
        if predicate(current):
            return current
        step(rpc, 2)
    raise RuntimeError(f"state predicate not reached in {max_frames} frames: {current}")


def wait_phase(rpc: Rpc, phase: str, timeout: float = 8.0) -> dict:
    deadline = time.monotonic() + timeout
    current: dict = {}
    while time.monotonic() < deadline:
        current = state(rpc)
        if current.get("phase") == phase:
            return current
        step(rpc, 2)
        time.sleep(0.01)
    raise RuntimeError(f"phase {phase!r} not reached: {current}")


def wait_wave(rpc: Rpc, target: int, timeout: float = 8.0) -> dict:
    deadline = time.monotonic() + timeout
    current: dict = {}
    while time.monotonic() < deadline:
        current = state(rpc)
        if int(current.get("wave", 0)) == target:
            return current
        step(rpc, 2)
        time.sleep(0.01)
    raise RuntimeError(f"wave {target} not reached: {current}")


def press(rpc: Rpc, action: str, pressed: bool) -> dict:
    reply = rpc.call("runtime.input", {"action": action, "pressed": pressed})
    if not reply.get("ok"):
        raise RuntimeError(f"runtime.input {action} failed: {reply}")
    return reply


def click_ui(rpc: Rpc, path: str) -> dict:
    return rpc.call("runtime.ui", {"action": "click", "path": path})


def query_ui(rpc: Rpc, path: str) -> dict:
    return rpc.call("runtime.ui", {"action": "query", "path": path})


def png_header(path: Path) -> tuple[int, int, int]:
    data = path.read_bytes()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        return 0, 0, len(data)
    width = int.from_bytes(data[16:20], "big")
    height = int.from_bytes(data[20:24], "big")
    return width, height, len(data)


def run(exe: Path, keep: bool, timeout: float, headful: bool) -> None:
    tmp, project = copy_project()
    port = free_port()
    cmd = [str(exe)]
    if not headful:
        cmd.append("--headless")
    cmd += [
        "--path",
        str(project),
        f"--agent-runtime-port={port}",
        f"--agent-runtime-token={TOKEN}",
        "--agent-run-id=run_g100",
        "res://main.tscn",
    ]
    log_path = tmp / "g100.log"
    log_file = log_path.open("wb")
    process = subprocess.Popen(cmd, cwd=project, stdout=log_file, stderr=subprocess.STDOUT)
    rpc: Rpc | None = None
    try:
        rpc = wait_connect(port, process, timeout)
        ready = rpc.call("runtime.ready")
        check(bool(ready.get("ok")), "ready", ready)
        data = ready.get("data", {})
        commands = set(data.get("commands", []))
        expected_commands = {
            "g100_state", "g100_start", "g100_continue", "g100_pause",
            "g100_resume", "g100_restart", "g100_title", "g100_spawn",
            "g100_clear_wave", "g100_force_wave", "g100_damage_player",
            "g100_save", "g100_load", "g100_settings", "g100_metrics",
        }
        check(expected_commands.issubset(commands), "commands_registered", sorted(commands))
        title = wait_phase(rpc, "title")
        check(title.get("hp") == 100.0, "title_player_full_hp", title)
        check(title.get("enemy_count") == 0, "title_is_clean", title)

        start_path = "/root/Game/UI/Root/TitlePanel/Center/Box/StartButton"
        start_query = query_ui(rpc, start_path)
        check(bool(start_query.get("ok")), "title_start_button_found", start_query)
        if start_query.get("ok"):
            start_info = start_query["data"]["controls"][0]
            check(start_info.get("text") == "START RUN", "title_start_label", start_info)
        start_click = click_ui(rpc, start_path)
        check(bool(start_click.get("ok")), "title_start_clicked", start_click)
        playing = wait_phase(rpc, "playing")
        check(playing.get("wave") == 1, "run_starts_wave_one", playing)
        check(int(playing.get("enemy_count", 0)) >= 6, "wave_one_spawned", playing)
        start_pos = playing.get("player", [0.0, 0.0])

        press(rpc, "g100_right", True)
        step(rpc, 12)
        moved = state(rpc)
        press(rpc, "g100_right", False)
        check(float(moved["player"][0]) > float(start_pos[0]) + 20.0, "movement_reaches_player", moved)
        check(abs(float(moved["player"][1]) - float(start_pos[1])) < 2.0, "movement_is_axis_clean", moved)

        command(rpc, "g100_clear_wave")
        score_before_fire = int(state(rpc)["score"])
        target = command(rpc, "g100_spawn", {"kind": "chaser", "x": float(state(rpc)["player"][0]) + 240.0, "y": float(state(rpc)["player"][1])})
        target_id = int(target["enemy_id"])
        step(rpc, 6)
        firing = state(rpc)
        check(int(firing.get("projectile_count", 0)) >= 1, "auto_fire_spawns_projectile", firing)
        def hurt_or_gone(s: dict) -> bool:
            target_state = next((e for e in s.get("enemies", []) if int(e.get("id", -1)) == target_id), None)
            return target_state is None or float(target_state["hp"]) < float(target_state["max_hp"])

        combat = wait_state(rpc, hurt_or_gone, max_frames=120)
        damaged_target = next((e for e in combat.get("enemies", []) if int(e.get("id", -1)) == target_id), None)
        check(damaged_target is None or float(damaged_target["hp"]) < float(damaged_target["max_hp"]), "auto_fire_damages_enemy", combat)
        killed = wait_state(rpc, lambda s: all(int(e.get("id", -1)) != target_id for e in s.get("enemies", [])), max_frames=180)
        check(int(killed["score"]) > score_before_fire, "auto_fire_kills_and_scores", {"before": score_before_fire, "after": killed["score"], "state": killed})

        dash_before = state(rpc)
        press(rpc, "g100_dash", True)
        step(rpc, 8)
        dash_after = state(rpc)
        press(rpc, "g100_dash", False)
        dash_delta = abs(float(dash_after["player"][0]) - float(dash_before["player"][0])) + abs(
            float(dash_after["player"][1]) - float(dash_before["player"][1])
        )
        check(dash_delta > 45.0, "dash_moves_fast", {"before": dash_before, "after": dash_after})
        check(float(dash_after.get("dash_cooldown", 0.0)) > 0.0, "dash_enters_cooldown", dash_after)

        command(rpc, "g100_force_wave", {"wave": 1})
        command(rpc, "g100_clear_wave")
        hp_before = float(state(rpc)["hp"])
        first_hit = command(rpc, "g100_damage_player", {"amount": 10.0, "force": True})
        check(bool(first_hit.get("dealt")), "damage_player_applied", first_hit)
        hp_after = float(state(rpc)["hp"])
        check(hp_after < hp_before, "damage_reduces_hp", {"before": hp_before, "after": hp_after})
        second_hit = command(rpc, "g100_damage_player", {"amount": 10.0})
        check(not bool(second_hit.get("dealt")), "damage_respects_iframes", second_hit)
        recovered = wait_state(rpc, lambda s: not bool(s.get("invulnerable")), max_frames=360)
        third_hit = command(rpc, "g100_damage_player", {"amount": 10.0})
        check(bool(third_hit.get("dealt")), "damage_after_iframes", {"state": recovered, "hit": third_hit})

        pause_before = state(rpc)
        command(rpc, "g100_pause")
        paused = state(rpc)
        check(paused.get("phase") == "paused", "pause_phase", paused)
        paused_pos = paused["player"]
        press(rpc, "g100_right", True)
        step(rpc, 8)
        paused_after = state(rpc)
        press(rpc, "g100_right", False)
        check(abs(float(paused_after["player"][0]) - float(paused_pos[0])) < 1.0, "pause_freezes_player", paused_after)
        command(rpc, "g100_resume")
        check(state(rpc).get("phase") == "playing", "resume_phase")

        save_before = state(rpc)
        save_reply = command(rpc, "g100_save")
        check(bool(save_reply.get("exists")), "save_created", save_reply)
        save_file = Path(str(save_reply.get("path", "")))
        check(save_file.exists(), "save_file_exists", str(save_file))
        saved_json: dict = {}
        if save_file.exists():
            saved_json = json.loads(save_file.read_text(encoding="utf-8"))
            check("checkpoint" in saved_json, "save_has_checkpoint", saved_json)
            check(int(saved_json.get("checkpoint", {}).get("score", -1)) == int(save_before["score"]), "save_checkpoint_score", saved_json)
        command(rpc, "g100_damage_player", {"amount": 40.0, "force": True})
        step(rpc, 2)
        command(rpc, "g100_load")
        loaded = state(rpc)
        check(loaded.get("phase") == "playing", "load_returns_to_run", loaded)
        check(abs(float(loaded["hp"]) - float(save_before["hp"])) < 0.1, "load_restores_hp", {"before": save_before, "after": loaded})
        check(int(loaded["score"]) == int(save_before["score"]), "load_restores_score", {"before": save_before, "after": loaded})
        check(int(loaded["wave"]) == int(save_before["wave"]), "load_restores_wave", {"before": save_before, "after": loaded})

        command(rpc, "g100_start")
        command(rpc, "g100_clear_wave")
        wave_two = wait_wave(rpc, 2)
        check(wave_two.get("wave") == 2, "wave_two_starts", wave_two)
        check(any(e.get("kind") == "spitter" for e in wave_two.get("enemies", [])), "wave_two_has_spitter", wave_two)
        command(rpc, "g100_clear_wave")
        wave_three = wait_wave(rpc, 3)
        check(wave_three.get("wave") == 3, "wave_three_starts", wave_three)
        check(any(e.get("kind") == "warden" for e in wave_three.get("enemies", [])), "wave_three_has_boss", wave_three)

        if headful:
            capture = rpc.call("runtime.capture", {"save_to": "user://agent/g100/play.png"})
            check(bool(capture.get("ok")), "headful_capture_ok", capture)
            if capture.get("ok"):
                capture_info = capture["data"]
                shot_path = Path(str(capture_info.get("absolute_path", "")))
                width, height, size = png_header(shot_path) if shot_path.exists() else (0, 0, 0)
                check(shot_path.exists() and size > 20_000, "headful_capture_nonblank", {"path": str(shot_path), "size": size})
                check((width, height) == (1280, 720), "headful_capture_size", {"width": width, "height": height})

        command(rpc, "g100_clear_wave")
        step(rpc, 100)
        victory = wait_phase(rpc, "victory")
        check(victory.get("phase") == "victory", "victory_reached", victory)
        check(int(victory.get("high_score", 0)) >= int(victory.get("score", 0)), "high_score_recorded", victory)

        command(rpc, "g100_start")
        defeat = command(rpc, "g100_damage_player", {"amount": 999.0, "force": True})
        check(defeat.get("state", {}).get("phase") == "defeat", "defeat_reached", defeat)
        retry_path = "/root/Game/UI/Root/ResultPanel/Center/Panel/Margin/Box/RetryButton"
        retry_query = query_ui(rpc, retry_path)
        check(bool(retry_query.get("ok")), "result_panel_retry_found", retry_query)
        retry_click = click_ui(rpc, retry_path)
        check(bool(retry_click.get("ok")), "result_panel_retry_clicked", retry_click)
        retried = wait_phase(rpc, "playing")
        check(float(retried["hp"]) == 100.0 and int(retried["score"]) == 0, "retry_resets_run", retried)

        settings = command(rpc, "g100_settings", {"volume": 0.33, "shake": False})
        check(abs(float(settings["settings"]["volume"]) - 0.33) < 0.01, "settings_volume_applied", settings)
        check(bool(settings["settings"]["shake"]) is False, "settings_shake_applied", settings)
        command(rpc, "g100_save")
        saved_again = json.loads(save_file.read_text(encoding="utf-8"))
        check(abs(float(saved_again.get("settings", {}).get("volume", -1)) - 0.33) < 0.01, "settings_persisted", saved_again)

        command(rpc, "g100_metrics", {"reset": True})
        step(rpc, 120)
        metrics = command(rpc, "g100_metrics", {"reset": False})
        check(int(metrics.get("count", 0)) >= 60, "metrics_samples", metrics)
        check(float(metrics.get("p95_ms", 999.0)) < 50.0, "metrics_p95_budget", metrics)

        quit_result = rpc.call("runtime.quit")
        check(bool(quit_result.get("ok")), "quit_ok", quit_result)
        process.wait(timeout=20)
        check(process.returncode == 0, "game_exit_clean", process.returncode)
        log_file.flush()
        log_text = log_path.read_text(encoding="utf-8", errors="replace")
        check("SCRIPT ERROR" not in log_text, "no_script_errors", log_text[-2000:])
        check("ERROR:" not in log_text, "no_engine_errors", log_text[-3000:])
        print(f"G100_LOG={log_path}")
        print(f"G100_METRICS={json.dumps(metrics, ensure_ascii=False)}")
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
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=90.0)
    parser.add_argument("--headful", action="store_true", help="also capture a real window screenshot")
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G100_FAIL=missing_executable {args.exe}")
        return 2
    print(f"G100_EXE={args.exe}")
    try:
        run(args.exe, args.keep, args.timeout, args.headful)
    except Exception as exc:  # noqa: BLE001 - acceptance driver must report, not trace
        print(f"G100_FAIL=driver_exception {type(exc).__name__}: {exc}")
        return 1
    print(f"G100_CHECKS={CHECKS} FAILED={FAILED}")
    if FAILED:
        return 1
    print("G100_RESULT=PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
