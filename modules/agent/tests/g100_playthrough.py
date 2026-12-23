#!/usr/bin/env python3
"""G100 playthrough: beat the slice with the real input surface, no cheats.

The functional gate (`g100_vertical_slice.py`) uses explicit commands to reach
every state quickly. This driver is the other half: it starts a normal run,
never calls `g100_clear_wave`/`g100_spawn`/`g100_damage_player`, and kites the
three waves with `runtime.input` until the run ends. A defeat is a failure, so
the slice must be beatable with its shipped balance.

Standard library only; the same executable and fixtures as the main gate.
"""

from __future__ import annotations

import argparse
import json
import math
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import g100_vertical_slice as gate  # noqa: E402

ACTIONS = ["g100_left", "g100_right", "g100_up", "g100_down"]


def drive(rpc: gate.Rpc, seconds: float) -> dict:
    gate.command(rpc, "g100_start")
    gate.wait_phase(rpc, "playing")
    started = time.monotonic()
    last_print = -1.0
    final: dict = {}
    held = {name: False for name in ACTIONS}

    def set_action(name: str, pressed: bool) -> None:
        if held[name] == pressed:
            return
        gate.press(rpc, name, pressed)
        held[name] = pressed

    while time.monotonic() - started < seconds:
        state = gate.state(rpc)
        final = state
        if state.get("phase") in ("victory", "defeat"):
            break
        elapsed = float(state.get("run_time", 0.0))
        if elapsed - last_print >= 5.0:
            last_print = elapsed
            print(
                "G100_PLAY_PROGRESS="
                + json.dumps(
                    {
                        "run_time": round(elapsed, 1),
                        "wave": state.get("wave"),
                        "hp": round(float(state.get("hp", 0.0)), 1),
                        "enemies": state.get("enemy_count"),
                        "score": state.get("score"),
                    },
                    ensure_ascii=False,
                )
            )
        px, py = float(state["player"][0]), float(state["player"][1])
        nearest = None
        nearest_dist = 1e9
        for enemy in state.get("enemies", []):
            dist = math.dist((px, py), enemy["pos"])
            if dist < nearest_dist:
                nearest = enemy
                nearest_dist = dist
        if nearest is not None and nearest_dist < 360.0:
            dx = px - float(nearest["pos"][0])
            dy = py - float(nearest["pos"][1])
            length = max(math.hypot(dx, dy), 1.0)
            dx, dy = dx / length, dy / length
            if abs(px - 640.0) > 430.0 or abs(py - 360.0) > 230.0:
                cx, cy = 640.0 - px, 360.0 - py
                center_len = max(math.hypot(cx, cy), 1.0)
                dx += 0.8 * cx / center_len
                dy += 0.8 * cy / center_len
        else:
            angle = time.monotonic() * 1.2
            dx, dy = math.cos(angle), math.sin(angle)
        want_dash = nearest is not None and nearest_dist < 150.0
        for projectile in state.get("projectiles", []):
            if not projectile.get("hostile"):
                continue
            bx, by = float(projectile["pos"][0]), float(projectile["pos"][1])
            dist = math.hypot(px - bx, py - by)
            if dist > 250.0:
                continue
            vx = float(projectile["direction"][0]) * float(projectile["speed"])
            vy = float(projectile["direction"][1]) * float(projectile["speed"])
            v2 = vx * vx + vy * vy
            if v2 <= 1e-6:
                continue
            rx, ry = px - bx, py - by
            time_to_hit = -(rx * vx + ry * vy) / v2
            if time_to_hit < 0.0 or time_to_hit > 1.0:
                continue
            miss_x, miss_y = rx + vx * time_to_hit, ry + vy * time_to_hit
            miss = math.hypot(miss_x, miss_y)
            if miss > 44.0:
                continue
            cross = vx * ry - vy * rx
            side = 1.0 if cross >= 0.0 else -1.0
            plen = max(math.hypot(vx, vy), 1.0)
            strength = (1.0 - miss / 44.0) * (1.0 - time_to_hit) * 2.5
            dx += (-vy / plen) * side * strength
            dy += (vx / plen) * side * strength
            if time_to_hit < 0.45:
                want_dash = True
        if float(state.get("hp", 0.0)) < 80.0 and (nearest is None or nearest_dist > 120.0):
            for pickup in state.get("pickups", []):
                if pickup.get("kind") != "repair":
                    continue
                pdist = math.dist((px, py), pickup["pos"])
                if 1.0 < pdist < 340.0:
                    weight = 2.0 * (1.0 - pdist / 360.0)
                    dx += (float(pickup["pos"][0]) - px) / pdist * weight
                    dy += (float(pickup["pos"][1]) - py) / pdist * weight
        if px < 140.0 and dx < 0.0:
            dx = 0.25
            dy += 1.2 if py < 360.0 else -1.2
        elif px > 1140.0 and dx > 0.0:
            dx = -0.25
            dy += 1.2 if py < 360.0 else -1.2
        if py < 140.0 and dy < 0.0:
            dy = 0.25
            dx += 1.2 if px < 640.0 else -1.2
        elif py > 580.0 and dy > 0.0:
            dy = -0.25
            dx += 1.2 if px < 640.0 else -1.2
        set_action("g100_right", dx > 0.3)
        set_action("g100_left", dx < -0.3)
        set_action("g100_down", dy > 0.3)
        set_action("g100_up", dy < -0.3)
        if want_dash and float(state.get("dash_cooldown", 0.0)) <= 0.0:
            gate.press(rpc, "g100_dash", True)
            time.sleep(0.03)
            gate.press(rpc, "g100_dash", False)
        time.sleep(0.03)
    for name in ACTIONS:
        set_action(name, False)
    return final


def run(exe: Path, timeout: float, seconds: float, headful: bool) -> int:
    tmp, project = gate.copy_project()
    port = gate.free_port()
    cmd = [str(exe)]
    if not headful:
        cmd.append("--headless")
    cmd += [
        "--path",
        str(project),
        f"--agent-runtime-port={port}",
        f"--agent-runtime-token={gate.TOKEN}",
        "--agent-run-id=run_g100_play",
        "res://main.tscn",
    ]
    log_path = tmp / "g100-play.log"
    log_file = log_path.open("wb")
    process = gate.subprocess.Popen(cmd, cwd=project, stdout=log_file, stderr=gate.subprocess.STDOUT)
    rpc: gate.Rpc | None = None
    try:
        rpc = gate.wait_connect(port, process, timeout)
        ready = rpc.call("runtime.ready")
        gate.check(bool(ready.get("ok")), "play_ready", ready)
        final = drive(rpc, seconds)
        gate.check(final.get("phase") == "victory", "play_victory", final)
        gate.check(int(final.get("wave", 0)) == 3, "play_reached_wave_three", final)
        gate.check(float(final.get("hp", 0.0)) > 0.0, "play_survived", final)
        gate.check(int(final.get("score", 0)) > 0, "play_scored", final)
        gate.check(float(final.get("run_time", 0.0)) >= 15.0, "play_has_substance", final)
        if headful:
            capture = rpc.call("runtime.capture", {"save_to": "user://agent/g100/victory.png"})
            gate.check(bool(capture.get("ok")), "play_capture_ok", capture)
        quit_result = rpc.call("runtime.quit")
        gate.check(bool(quit_result.get("ok")), "play_quit_ok", quit_result)
        process.wait(timeout=20)
        gate.check(process.returncode == 0, "play_exit_clean", process.returncode)
        log_file.flush()
        log_text = log_path.read_text(encoding="utf-8", errors="replace")
        gate.check("SCRIPT ERROR" not in log_text, "play_no_script_errors", log_text[-2000:])
        gate.check("ERROR:" not in log_text, "play_no_engine_errors", log_text[-3000:])
        print(f"G100_PLAY_LOG={log_path}")
        print(f"G100_PLAY_FINAL={json.dumps(final, ensure_ascii=False)}")
        return 0 if gate.FAILED == 0 else 1
    finally:
        if rpc is not None:
            rpc.close()
        if process.poll() is None:
            process.terminate()
            try:
                process.wait(timeout=5)
            except gate.subprocess.TimeoutExpired:
                process.kill()
        log_file.close()
        gate.shutil.rmtree(tmp, ignore_errors=True)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=gate.DEFAULT_EXE)
    parser.add_argument("--timeout", type=float, default=120.0, help="startup timeout")
    parser.add_argument("--seconds", type=float, default=120.0, help="maximum play time")
    parser.add_argument("--headful", action="store_true", help="real window + victory screenshot")
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G100_FAIL=missing_executable {args.exe}")
        return 2
    try:
        code = run(args.exe, args.timeout, args.seconds, args.headful)
    except Exception as exc:  # noqa: BLE001 - acceptance driver must report, not trace
        print(f"G100_PLAY_FAIL=driver_exception {type(exc).__name__}: {exc}")
        code = 1
    print(f"G100_PLAY_CHECKS={gate.CHECKS} FAILED={gate.FAILED}")
    if code != 0 or gate.FAILED:
        return 1
    print("G100_PLAY_RESULT=PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
