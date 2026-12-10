#!/usr/bin/env python3
"""G101 acceptance: the professional-floor slice, driven through the real game.

This gate covers the five G101 commitments that G100 could not claim:
  1. eight-wave, 5-8 minute content with two bosses and selectable difficulty
  2. external PNG/WAV/font assets loaded from disk (not drawn or synthesized)
  3. telemetry + atomic save/backup/corruption recovery
  4. platform QA hooks: focus pause, gamepad actions, resize, clean exit
  5. a launchable build path (tested separately by g101_export.py)

The driver still uses only Python's standard library and the real AgentHost
runtime surface; it does not import the game's scripts.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g101-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.exe")
TOKEN = "g101-token"
CHECKS = 0
FAILED = 0


class Rpc:
    """One persistent TCP connection, newline-delimited JSON.

    The runtime endpoint accepts multiple requests on one socket. Reconnecting
    per command churns the server and can be reset under load; keeping the
    connection open matches the editor client and the original protocol.
    """

    def __init__(self, port: int, timeout: float = 10.0) -> None:
        self.port = port
        self.timeout = timeout
        self.sock: socket.socket | None = None
        self.buf = b""
        self._connect()

    def _connect(self) -> None:
        if self.sock is not None:
            try:
                self.sock.close()
            except OSError:
                pass
        self.sock = socket.create_connection(("127.0.0.1", self.port), timeout=self.timeout)
        self.sock.settimeout(self.timeout)
        self.buf = b""

    def call(self, method: str, params: dict | None = None) -> dict:
        request = {"token": TOKEN, "method": method, "params": params or {}}
        last_error: Exception | None = None
        for attempt in range(20):
            try:
                if self.sock is None:
                    self._connect()
                assert self.sock is not None
                self.sock.sendall((json.dumps(request) + "\n").encode("utf-8"))
                while b"\n" not in self.buf:
                    chunk = self.sock.recv(65536)
                    if not chunk:
                        raise ConnectionResetError(f"connection closed while waiting for {method}")
                    self.buf += chunk
                line, self.buf = self.buf.split(b"\n", 1)
                return json.loads(line.decode("utf-8"))
            except (OSError, ConnectionResetError) as exc:
                last_error = exc
                try:
                    if self.sock is not None:
                        self.sock.close()
                except OSError:
                    pass
                self.sock = None
                self.buf = b""
                if attempt == 19:
                    break
                time.sleep(0.25)
        raise RuntimeError(f"runtime endpoint did not answer {method}: {last_error}")

    def close(self) -> None:
        if self.sock is not None:
            try:
                self.sock.close()
            except OSError:
                pass
            self.sock = None


def free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return int(sock.getsockname()[1])


def copy_project() -> tuple[Path, Path]:
    tmp = Path(tempfile.mkdtemp(prefix="g101-game-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid", "build"))
    # Isolate user:// per test run. Otherwise a previous checkpoint/telemetry
    # file from another test would make "fresh run" assertions meaningless.
    config = project / "project.godot"
    text = config.read_text(encoding="utf-8")
    text = re.sub(r'config/name="[^"]*"', f'config/name="Null Signal G101 Test {tmp.name}"', text, count=1)
    config.write_text(text, encoding="utf-8")
    return tmp, project


def import_project(exe: Path, project: Path, timeout: float = 120.0) -> None:
    # The editor build's dock loads user://agent_tasks.json on a fresh user
    # directory; seed an empty store so the import run never sees a missing
    # file it treats as a hard error.
    user_dir = Path(os.environ.get("APPDATA", "")) / "Godot" / "app_userdata" / f"Null Signal G101 Test {project.parent.name}"
    user_dir.mkdir(parents=True, exist_ok=True)
    (user_dir / "agent_tasks.json").write_text("{}", encoding="utf-8")
    log = project.parent / "import.log"
    last_rc = 0
    for attempt in range(2):
        with log.open("wb") as handle:
            proc = subprocess.run(
                [str(exe), "--headless", "--path", str(project), "--import"],
                cwd=project,
                stdout=handle,
                stderr=subprocess.STDOUT,
                timeout=timeout,
            )
        last_rc = proc.returncode
        if proc.returncode == 0:
            return
        # The editor occasionally exits with -1 during a first scan of a fresh
        # copy while still leaving a valid .godot tree; one retry completes it.
        time.sleep(0.5)
    text = log.read_text(encoding="utf-8", errors="replace")[-4000:]
    raise RuntimeError(f"asset import failed with {last_rc}: {text}")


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
        print(f"G101_PASS={name}")
        return
    FAILED += 1
    print(f"G101_FAIL={name} {json.dumps(detail, ensure_ascii=False, default=str)}")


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
    return command(rpc, "g101_state")


def wait_state(rpc: Rpc, predicate, max_frames: int = 300) -> dict:
    current: dict = {}
    for _ in range(max_frames):
        current = state(rpc)
        if predicate(current):
            return current
        step(rpc, 2)
    raise RuntimeError(f"state predicate not reached in {max_frames} frames: {current}")


def wait_phase(rpc: Rpc, phase: str, timeout: float = 10.0) -> dict:
    deadline = time.monotonic() + timeout
    current: dict = {}
    while time.monotonic() < deadline:
        current = state(rpc)
        if current.get("phase") == phase:
            return current
        step(rpc, 2)
        time.sleep(0.01)
    raise RuntimeError(f"phase {phase!r} not reached: {current}")


def wait_wave(rpc: Rpc, target: int, timeout: float = 10.0) -> dict:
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
    import_project(exe, project)
    port = free_port()
    cmd = [str(exe)]
    if not headful:
        cmd.append("--headless")
    cmd += [
        "--path", str(project),
        f"--agent-runtime-port={port}",
        f"--agent-runtime-token={TOKEN}",
        "--agent-run-id=run_g101",
        "res://main.tscn",
    ]
    log_path = tmp / "g101.log"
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
            "g101_state", "g101_start", "g101_continue", "g101_pause",
            "g101_resume", "g101_restart", "g101_title", "g101_spawn",
            "g101_damage_enemy", "g101_clear_wave", "g101_force_wave",
            "g101_damage_player", "g101_save", "g101_load", "g101_settings",
            "g101_metrics", "g101_telemetry", "g101_save_health",
            "g101_set_difficulty", "g101_window", "g101_focus", "g101_quit",
        }
        check(expected_commands.issubset(commands), "commands_registered", sorted(commands))
        title = wait_phase(rpc, "title")
        check(float(title.get("hp", 0.0)) == 200.0, "title_player_full_hp", title)
        check(int(title.get("enemy_count", -1)) == 0, "title_is_clean", title)
        check(int(title.get("wave_cap", 0)) == 8, "eight_wave_cap", title)
        check(title.get("difficulty") == "NORMAL", "difficulty_defaults_normal", title)
        check(bool(title.get("background_asset")), "external_arena_loaded", title)
        check(bool(title.get("checkpoint_exists")) is False, "fresh_run_has_no_checkpoint", title)
        if headful:
            title_capture = rpc.call("runtime.capture", {"save_to": "user://agent/g101/title.png"})
            check(bool(title_capture.get("ok")), "headful_title_capture_ok", title_capture)
            if title_capture.get("ok"):
                title_path = Path(str(title_capture["data"].get("absolute_path", "")))
                width, height, size = png_header(title_path) if title_path.exists() else (0, 0, 0)
                check(size > 30_000 and (width, height) == (1280, 720), "headful_title_capture", {"size": size})
                print(f"G101_TITLE_CAPTURE={title_path}")

        start_path = "/root/Game/UI/Root/TitlePanel/Center/Box/StartButton"
        start_query = query_ui(rpc, start_path)
        check(bool(start_query.get("ok")), "title_start_button_found", start_query)
        if start_query.get("ok"):
            check(start_query["data"]["controls"][0].get("text") == "START RUN", "title_start_label", start_query)
        diff_path = "/root/Game/UI/Root/TitlePanel/Center/Box/DifficultyButton"
        diff_query = query_ui(rpc, diff_path)
        check(bool(diff_query.get("ok")), "difficulty_button_found", diff_query)
        if diff_query.get("ok"):
            check(diff_query["data"]["controls"][0].get("text") == "MODE  NORMAL", "difficulty_label", diff_query)
        check(bool(click_ui(rpc, diff_path).get("ok")), "difficulty_click_hard", None)
        check(state(rpc).get("difficulty") == "HARD", "difficulty_switches_hard", state(rpc))
        click_ui(rpc, diff_path)
        check(state(rpc).get("difficulty") == "NORMAL", "difficulty_switches_normal", state(rpc))

        start_click = click_ui(rpc, start_path)
        check(bool(start_click.get("ok")), "title_start_clicked", start_click)
        playing = wait_phase(rpc, "playing")
        # A real window may lose focus while the test process is inspected;
        # don't let the player-facing auto-pause freeze the measured run.
        command(rpc, "g101_settings", {"auto_pause": False})
        check(int(playing.get("wave", 0)) == 1, "run_starts_wave_one", playing)
        check(int(playing.get("enemy_count", 0)) >= 8, "wave_one_spawned", playing)
        start_pos = playing.get("player", [0.0, 0.0])

        press(rpc, "g101_right", True)
        step(rpc, 12)
        moved = state(rpc)
        press(rpc, "g101_right", False)
        check(float(moved["player"][0]) > float(start_pos[0]) + 20.0, "movement_reaches_player", moved)

        command(rpc, "g101_clear_wave")
        score_before_fire = int(state(rpc)["score"])
        target = command(rpc, "g101_spawn", {"kind": "chaser", "x": float(state(rpc)["player"][0]) + 240.0, "y": float(state(rpc)["player"][1])})
        target_id = int(target["enemy_id"])
        step(rpc, 8)
        firing = state(rpc)
        check(int(firing.get("projectile_count", 0)) >= 1, "auto_fire_spawns_projectile", firing)

        def hurt_or_gone(s: dict) -> bool:
            target_state = next((e for e in s.get("enemies", []) if int(e.get("id", -1)) == target_id), None)
            return target_state is None or float(target_state["hp"]) < float(target_state["max_hp"])

        combat = wait_state(rpc, hurt_or_gone, max_frames=150)
        killed = wait_state(rpc, lambda s: all(int(e.get("id", -1)) != target_id for e in s.get("enemies", [])), max_frames=220)
        check(int(killed["score"]) > score_before_fire, "auto_fire_kills_and_scores", {"before": score_before_fire, "after": killed["score"]})
        check(int(killed.get("kills", 0)) >= 1, "kill_counter_tracks", killed)

        dash_before = state(rpc)
        press(rpc, "g101_dash", True)
        step(rpc, 8)
        dash_after = state(rpc)
        press(rpc, "g101_dash", False)
        dash_delta = abs(float(dash_after["player"][0]) - float(dash_before["player"][0])) + abs(
            float(dash_after["player"][1]) - float(dash_before["player"][1])
        )
        check(dash_delta > 45.0, "dash_moves_fast", {"before": dash_before, "after": dash_after})
        check(float(dash_after.get("dash_cooldown", 0.0)) > 0.0, "dash_enters_cooldown", dash_after)

        command(rpc, "g101_force_wave", {"wave": 1})
        command(rpc, "g101_clear_wave")
        hp_before = float(state(rpc)["hp"])
        first_hit = command(rpc, "g101_damage_player", {"amount": 10.0, "force": True})
        check(bool(first_hit.get("dealt")), "damage_player_applied", first_hit)
        check(float(state(rpc)["hp"]) < hp_before, "damage_reduces_hp", state(rpc))
        second_hit = command(rpc, "g101_damage_player", {"amount": 10.0})
        check(not bool(second_hit.get("dealt")), "damage_respects_iframes", second_hit)
        recovered = wait_state(rpc, lambda s: not bool(s.get("invulnerable")), max_frames=420)
        third_hit = command(rpc, "g101_damage_player", {"amount": 10.0})
        check(bool(third_hit.get("dealt")), "damage_after_iframes", {"state": recovered, "hit": third_hit})
        check(float(state(rpc).get("damage_taken", 0.0)) >= 20.0, "damage_taken_telemetry", state(rpc))

        # All eight waves must exist and contain the advertised archetypes.
        wave_kinds: dict[int, set[str]] = {}
        for wave_no in range(1, 9):
            command(rpc, "g101_force_wave", {"wave": wave_no})
            current = wait_wave(rpc, wave_no)
            wave_kinds[wave_no] = {str(e.get("kind")) for e in current.get("enemies", [])}
        check("sentinel" in wave_kinds.get(4, set()), "wave_four_has_sentinel", wave_kinds.get(4))
        check("warden" in wave_kinds.get(8, set()), "wave_eight_has_warden", wave_kinds.get(8))
        check(all(wave_kinds.get(i) for i in range(1, 9)), "all_eight_waves_spawn", wave_kinds)

        # Mini-boss phase break.
        command(rpc, "g101_force_wave", {"wave": 4})
        sentinel = state(rpc).get("boss", {})
        check(bool(sentinel) and sentinel.get("kind") == "sentinel", "sentinel_tracked_as_boss", sentinel)
        command(rpc, "g101_damage_enemy", {"id": int(sentinel.get("id", -1)), "amount": float(sentinel.get("max_hp", 4500.0)) * 0.55})
        sentinel_after = state(rpc)
        check(bool(sentinel_after.get("boss", {}).get("enraged")), "sentinel_half_health_enrages", sentinel_after.get("boss"))

        # Final boss two-phase break.
        command(rpc, "g101_force_wave", {"wave": 8})
        warden = state(rpc).get("boss", {})
        check(bool(warden) and warden.get("kind") == "warden", "warden_tracked_as_boss", warden)
        command(rpc, "g101_damage_enemy", {"id": int(warden.get("id", -1)), "amount": float(warden.get("max_hp", 12000.0)) * 0.55})
        phase_two = state(rpc)
        check(bool(phase_two.get("boss", {}).get("phase_two")), "warden_enters_phase_two", phase_two.get("boss"))
        check(any(e.get("kind") == "brute" for e in phase_two.get("enemies", [])), "phase_two_spawns_brutes", phase_two.get("enemies"))

        # Save + backup + corruption recovery.
        command(rpc, "g101_force_wave", {"wave": 3})
        save_before = state(rpc)
        save_reply = command(rpc, "g101_save")
        check(bool(save_reply.get("exists")), "save_created", save_reply)
        save_file = Path(str(save_reply.get("path", "")))
        check(save_file.exists(), "save_file_exists", str(save_file))
        command(rpc, "g101_save")
        check(Path(str(save_file) + ".bak").exists(), "save_backup_exists", str(save_file))
        saved_json = json.loads(save_file.read_text(encoding="utf-8"))
        check("checkpoint" in saved_json, "save_has_checkpoint", saved_json)
        check(int(saved_json.get("checkpoint", {}).get("score", -1)) == int(save_before["score"]), "save_checkpoint_score", saved_json)
        save_file.write_text("{ broken", encoding="utf-8")
        health_before = command(rpc, "g101_save_health")
        check(health_before.get("backup_exists") is True, "save_health_reports_backup", health_before)
        command(rpc, "g101_damage_player", {"amount": 40.0, "force": True})
        step(rpc, 2)
        loaded = command(rpc, "g101_load")
        loaded_state = state(rpc)
        check(bool(loaded.get("restored")), "load_recovers_from_corruption", loaded)
        check(loaded.get("health") == "recovered", "save_health_recovered", loaded)
        check(loaded_state.get("phase") == "playing", "load_returns_to_run", loaded_state)
        check(abs(float(loaded_state["hp"]) - float(save_before["hp"])) < 0.1, "load_restores_hp", {"before": save_before, "after": loaded_state})
        check(int(loaded_state["score"]) == int(save_before["score"]), "load_restores_score", {"before": save_before, "after": loaded_state})
        check(int(loaded_state["wave"]) == int(save_before["wave"]), "load_restores_wave", {"before": save_before, "after": loaded_state})

        # Platform hooks: focus pause, resize, telemetry, auto-pause setting.
        focus_reply = command(rpc, "g101_focus", {"focused": False})
        focused_state = state(rpc)
        check(focused_state.get("phase") == "paused", "focus_loss_pauses", focus_reply)
        check(bool(focused_state.get("focus_paused")), "focus_pause_flag", focused_state)
        command(rpc, "g101_resume")
        check(state(rpc).get("phase") == "playing", "resume_after_focus", state(rpc))
        command(rpc, "g101_focus", {"focused": True})
        window_reply = command(rpc, "g101_window", {"width": 960, "height": 540})
        check(bool(window_reply.get("ok")), "window_resize_hook", window_reply)
        if headful:
            check(list(window_reply.get("actual", [])) == [960, 540], "window_resize_actual", window_reply)
        settings = command(rpc, "g101_settings", {"volume": 0.33, "shake": False, "auto_pause": True})
        check(abs(float(settings["settings"]["volume"]) - 0.33) < 0.01, "settings_volume_applied", settings)
        check(bool(settings["settings"]["shake"]) is False, "settings_shake_applied", settings)
        check(bool(settings["settings"]["auto_pause"]) is True, "settings_auto_pause_applied", settings)

        telemetry = command(rpc, "g101_telemetry", {"reset": False})
        check(int(telemetry.get("count", 0)) > 0, "telemetry_written", telemetry)
        check(telemetry.get("human_verified") is False, "telemetry_does_not_claim_humans", telemetry)
        check(Path(str(telemetry.get("path", ""))).exists(), "telemetry_file_exists", telemetry)

        if headful:
            command(rpc, "g101_window", {"width": 1280, "height": 720})
            step(rpc, 3)
            capture = rpc.call("runtime.capture", {"save_to": "user://agent/g101/play.png"})
            check(bool(capture.get("ok")), "headful_capture_ok", capture)
            if capture.get("ok"):
                shot_path = Path(str(capture["data"].get("absolute_path", "")))
                width, height, size = png_header(shot_path) if shot_path.exists() else (0, 0, 0)
                check(shot_path.exists() and size > 30_000, "headful_capture_nonblank", {"path": str(shot_path), "size": size})
                check((width, height) == (1280, 720), "headful_capture_size", {"width": width, "height": height})
                print(f"G101_CAPTURE={shot_path}")

        command(rpc, "g101_metrics", {"reset": True})
        step(rpc, 120)
        metrics = command(rpc, "g101_metrics", {"reset": False})
        check(int(metrics.get("count", 0)) >= 60, "metrics_samples", metrics)
        check(float(metrics.get("p95_ms", 999.0)) < 50.0, "metrics_p95_budget", metrics)
        check(float(metrics.get("memory_mb", 0.0)) < 512.0, "metrics_memory_budget", metrics)

        # Victory and defeat still work after the new content.
        if headful:
            command(rpc, "g101_window", {"width": 1280, "height": 720})
            step(rpc, 3)
        command(rpc, "g101_force_wave", {"wave": 8})
        command(rpc, "g101_clear_wave")
        victory = wait_phase(rpc, "victory", timeout=12.0)
        check(victory.get("phase") == "victory", "victory_reached", victory)
        check(int(victory.get("high_score", 0)) >= int(victory.get("score", 0)), "high_score_recorded", victory)
        command(rpc, "g101_start")
        defeat = command(rpc, "g101_damage_player", {"amount": 999.0, "force": True})
        check(defeat.get("state", {}).get("phase") == "defeat", "defeat_reached", defeat)
        retry_path = "/root/Game/UI/Root/ResultPanel/Center/Panel/Margin/Box/RetryButton"
        retry_query = query_ui(rpc, retry_path)
        check(bool(retry_query.get("ok")), "result_panel_retry_found", retry_query)
        check(bool(click_ui(rpc, retry_path).get("ok")), "result_panel_retry_clicked", None)
        retried = wait_phase(rpc, "playing")
        check(float(retried["hp"]) == 200.0 and int(retried["score"]) == 0, "retry_resets_run", retried)

        quit_result = command(rpc, "g101_quit")
        check(bool(quit_result.get("ok")), "quit_ok", quit_result)
        process.wait(timeout=20)
        check(process.returncode == 0, "game_exit_clean", process.returncode)
        log_file.flush()
        log_text = log_path.read_text(encoding="utf-8", errors="replace")
        check("SCRIPT ERROR" not in log_text, "no_script_errors", log_text[-2000:])
        check("ERROR:" not in log_text, "no_engine_errors", log_text[-3000:])
        check("leaked at exit" not in log_text, "no_object_leaks", log_text[-1200:])
        print(f"G101_LOG={log_path}")
        print(f"G101_METRICS={json.dumps(metrics, ensure_ascii=False)}")
    finally:
        if rpc is not None:
            rpc.close()
        print(f"G101_PROCESS_BEFORE_CLEANUP={process.poll()}")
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
    parser.add_argument("--timeout", type=float, default=120.0)
    parser.add_argument("--headful", action="store_true", help="also capture a real window screenshot")
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G101_FAIL=missing_executable {args.exe}")
        return 2
    print(f"G101_EXE={args.exe}")
    try:
        run(args.exe, args.keep, args.timeout, args.headful)
    except Exception as exc:  # noqa: BLE001 - acceptance driver must report, not trace
        print(f"G101_FAIL=driver_exception {type(exc).__name__}: {exc}")
        return 1
    print(f"G101_CHECKS={CHECKS} FAILED={FAILED}")
    if FAILED:
        return 1
    print("G101_RESULT=PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())


