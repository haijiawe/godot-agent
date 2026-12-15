#!/usr/bin/env python3
"""G101 no-cheat playthrough with three blind bot policies.

These are *not* human playtests. They are deterministic proxies that exercise
the shipped balance with only `runtime.input`: no `g101_clear_wave`, no
`g101_spawn`, no `g101_damage_player`. A victory is required for the kiter
policy; the other policies report the difficulty curve instead of pretending
every play style must win.

Run one policy:
  python tests/g101_playthrough.py --policy kiter --headful
Run all three (long):
  python tests/g101_playthrough.py --all
"""

from __future__ import annotations

import argparse
import json
import math
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import g101_professional_floor as gate  # noqa: E402

ACTIONS = ["g101_left", "g101_right", "g101_up", "g101_down"]


def _actions_for(dx: float, dy: float) -> dict[str, bool]:
    return {
        "g101_right": dx > 0.28,
        "g101_left": dx < -0.28,
        "g101_down": dy > 0.28,
        "g101_up": dy < -0.28,
    }


def _send_actions(rpc: gate.Rpc, wanted: dict[str, bool], last: dict[str, bool]) -> None:
    for name, pressed in wanted.items():
        if last.get(name, False) != pressed:
            gate.press(rpc, name, pressed)
            last[name] = pressed


def _release_all(rpc: gate.Rpc, last: dict[str, bool]) -> None:
    for name in ACTIONS + ["g101_dash"]:
        if last.get(name, False):
            gate.press(rpc, name, False)
            last[name] = False


def drive(rpc: gate.Rpc, policy: str, seconds: float) -> dict:
    gate.command(rpc, "g101_settings", {"auto_pause": False})
    gate.command(rpc, "g101_start")
    gate.wait_phase(rpc, "playing")
    started = time.monotonic()
    last_print = -1.0
    final: dict = {}
    last: dict[str, bool] = {}
    strafe = 1.0
    next_dash = 0.0
    while time.monotonic() - started < seconds:
        state = gate.state(rpc)
        final = state
        if state.get("phase") in ("victory", "defeat"):
            break
        elapsed = float(state.get("run_time", 0.0))
        if elapsed - last_print >= 10.0:
            last_print = elapsed
            print(
                "G101_PLAY_PROGRESS="
                + json.dumps(
                    {
                        "policy": policy,
                        "run_time": round(elapsed, 1),
                        "wall": round(time.monotonic() - started, 1),
                        "wave": state.get("wave"),
                        "hp": round(float(state.get("hp", 0.0)), 1),
                        "enemies": state.get("enemy_count"),
                        "boss": state.get("boss", {}).get("kind") if state.get("boss") else None,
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
        boss = state.get("boss") or {}
        threat = None
        threat_dist = 1e9
        threat_vel = (0.0, 0.0)
        if policy == "kiter":
            for bullet in state.get("projectiles", []):
                if not bullet.get("hostile"):
                    continue
                bx, by = float(bullet["pos"][0]), float(bullet["pos"][1])
                vx, vy = float(bullet["vel"][0]), float(bullet["vel"][1])
                dist = math.hypot(px - bx, py - by)
                if dist >= threat_dist:
                    continue
                # Only dodge bullets that are actually closing in.
                if vx * (px - bx) + vy * (py - by) <= 0.0:
                    continue
                threat = (bx, by)
                threat_dist = dist
                threat_vel = (vx, vy)
        dx, dy = 0.0, 0.0
        repair_target = None
        repair_dist = 1e9
        if float(state.get("hp", 0.0)) < float(state.get("max_hp", 200.0)) * 0.65:
            for item in state.get("pickups", []):
                if item.get("kind") != "repair":
                    continue
                ix, iy = float(item["pos"][0]), float(item["pos"][1])
                dist = math.hypot(px - ix, py - iy)
                if dist < repair_dist:
                    repair_target = (ix, iy)
                    repair_dist = dist
        if threat is not None and threat_dist < 130.0:
            bx, by = threat
            vx, vy = threat_vel
            # Sidestep perpendicular to the bullet, with a small push away.
            perp = (-vy, vx)
            if (px - bx) * perp[0] + (py - by) * perp[1] < 0.0:
                perp = (-perp[0], -perp[1])
            dx = perp[0] + (px - bx) * 0.5
            dy = perp[1] + (py - by) * 0.5
        elif repair_target is not None and repair_dist < max(240.0, nearest_dist * 0.9):
            dx = repair_target[0] - px
            dy = repair_target[1] - py
        elif nearest is not None:
            ex, ey = float(nearest["pos"][0]), float(nearest["pos"][1])
            away = (px - ex, py - ey)
            toward = (ex - px, ey - py)
            if policy == "brawler":
                if nearest_dist > 95.0:
                    dx, dy = toward
                else:
                    dx, dy = away
            elif policy == "drifter":
                tx = -(ey - 360.0)
                ty = ex - 640.0
                dx = tx * 0.7 + toward[0] * 0.15
                dy = ty * 0.7 + toward[1] * 0.15
            else:  # kiter
                if nearest_dist < 340.0:
                    dx, dy = away
                else:
                    # Orbit the arena center while drifting away from the pack.
                    ox, oy = px - 640.0, py - 360.0
                    tx, ty = -oy * strafe, ox * strafe
                    dx = tx + toward[0] * 0.25 + (640.0 - px) * 0.2
                    dy = ty + toward[1] * 0.25 + (360.0 - py) * 0.2
        else:
            angle = time.monotonic() * 0.9
            dx, dy = math.cos(angle), math.sin(angle)
        if px < 125.0:
            dx = 1.0
        if px > 1155.0:
            dx = -1.0
        if py < 125.0:
            dy = 1.0
        if py > 595.0:
            dy = -1.0
        danger = min(nearest_dist, threat_dist)
        if danger < 120.0 and not state.get("invulnerable") and time.monotonic() >= next_dash:
            gate.press(rpc, "g101_dash", True)
            last["g101_dash"] = True
            time.sleep(0.05)
            gate.press(rpc, "g101_dash", False)
            last["g101_dash"] = False
            next_dash = time.monotonic() + 1.15
        _send_actions(rpc, _actions_for(dx, dy), last)
        # Use the boss to bias movement when the nearest add is far away.
        if boss and threat is None and repair_target is None and nearest_dist > 420.0:
            bx, by = float(boss["pos"][0]), float(boss["pos"][1])
            bdx, bdy = bx - px, by - py
            _send_actions(rpc, _actions_for(bdx, bdy), last)
        time.sleep(0.055)
    _release_all(rpc, last)
    return final


def run_policy(exe: Path, policy: str, seconds: float, headful: bool, keep: bool) -> tuple[int, dict]:
    tmp, project = gate.copy_project()
    gate.import_project(exe, project)
    port = gate.free_port()
    cmd = [str(exe)]
    if not headful:
        cmd.append("--headless")
    if os.environ.get("G101_DUMMY_AUDIO") == "1":
        cmd += ["--audio-driver", "Dummy"]
    if os.environ.get("G101_VERBOSE") == "1":
        cmd.append("--verbose")
    if os.environ.get("G101_FIXED_FPS"):
        cmd += ["--fixed-fps", os.environ["G101_FIXED_FPS"]]
    if os.environ.get("G101_MAX_FPS"):
        cmd += ["--max-fps", os.environ["G101_MAX_FPS"]]
    cmd += [
        "--path", str(project),
        f"--agent-runtime-port={port}",
        f"--agent-runtime-token={gate.TOKEN}",
        f"--agent-run-id=run_g101_{policy}",
        "res://main.tscn",
    ]
    log_path = tmp / f"g101-{policy}.log"
    handle = log_path.open("wb")
    proc = subprocess.Popen(cmd, cwd=project, stdout=handle, stderr=subprocess.STDOUT)
    rpc: gate.Rpc | None = None
    try:
        rpc = gate.wait_connect(port, proc, 120.0)
        ready = rpc.call("runtime.ready")
        gate.check(bool(ready.get("ok")), f"play_ready_{policy}", ready)
        try:
            final = drive(rpc, policy, seconds)
        except Exception as exc:  # noqa: BLE001 - report engine state before re-raising
            print(
                "G101_PLAY_CRASH="
                + json.dumps(
                    {
                        "policy": policy,
                        "error": repr(exc),
                        "returncode": proc.poll(),
                        "log": str(log_path),
                    }
                )
            )
            raise
        strict = policy == "kiter"
        if strict:
            gate.check(final.get("phase") == "victory", f"play_victory_{policy}", final)
            gate.check(int(final.get("wave", 0)) == 8, f"play_reached_wave_eight_{policy}", final)
            gate.check(float(final.get("hp", 0.0)) > 0.0, f"play_survived_{policy}", final)
            gate.check(int(final.get("score", 0)) > 0, f"play_scored_{policy}", final)
            gate.check(float(final.get("run_time", 0.0)) >= 300.0, f"play_has_five_minutes_{policy}", final)
        else:
            # Non-kiter policies are balance probes, not pass/fail gates. A
            # brawler dying on wave 6 is useful data; pretending it must win
            # would turn the difficulty curve into a rubber stamp.
            print(
                "G101_PLAY_PROBE="
                + json.dumps(
                    {
                        "policy": policy,
                        "phase": final.get("phase"),
                        "wave": final.get("wave"),
                        "run_time": round(float(final.get("run_time", 0.0)), 1),
                        "hp": round(float(final.get("hp", 0.0)), 1),
                        "score": final.get("score"),
                    },
                    ensure_ascii=False,
                )
            )
        if headful:
            cap = rpc.call("runtime.capture", {"save_to": f"user://agent/g101/{policy}_victory.png"})
            gate.check(bool(cap.get("ok")), f"play_capture_{policy}", cap)
            if cap.get("ok"):
                print(f"G101_PLAY_CAPTURE_{policy}={cap['data']['absolute_path']}")
        gate.command(rpc, "g101_quit")
        proc.wait(timeout=25)
        gate.check(proc.returncode == 0, f"play_exit_clean_{policy}", proc.returncode)
        handle.flush()
        log_text = log_path.read_text(encoding="utf-8", errors="replace")
        gate.check("SCRIPT ERROR" not in log_text, f"play_no_script_errors_{policy}", log_text[-2000:])
        gate.check("ERROR:" not in log_text, f"play_no_engine_errors_{policy}", log_text[-3000:])
        print(f"G101_PLAY_LOG_{policy}={log_path}")
        print(f"G101_PLAY_FINAL_{policy}={json.dumps(final, ensure_ascii=False)}")
        return (0 if gate.FAILED == 0 else 1), final
    finally:
        if rpc is not None:
            rpc.close()
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
        handle.close()
        if not keep:
            shutil.rmtree(tmp, ignore_errors=True)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, default=gate.DEFAULT_EXE)
    parser.add_argument("--policy", choices=["kiter", "brawler", "drifter"], default="kiter")
    parser.add_argument("--all", action="store_true")
    parser.add_argument("--seconds", type=float, default=None,
                        help="simulated seconds per policy; omitted means skip, "
                             "because the 480 s soak cannot fit a CI timeout")
    parser.add_argument("--headful", action="store_true")
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G101_PLAY_FAIL=missing_executable {args.exe}")
        return 2
    if args.seconds is None:
        print("PROBE_SKIP=soak probe; pass --seconds N to run it "
              "(the 480 s default is longer than any CI timeout)")
        return 0
    policies = ["kiter", "brawler", "drifter"] if args.all else [args.policy]
    results = {}
    for policy in policies:
        print(f"G101_PLAY_START={policy}")
        code, final = run_policy(args.exe, policy, args.seconds, args.headful, args.keep)
        results[policy] = {"code": code, "final": final}
        if code != 0 and policy == "kiter":
            break
    print("G101_PLAY_SUMMARY=" + json.dumps(results, ensure_ascii=False, default=str))
    print(f"G101_PLAY_CHECKS={gate.CHECKS} FAILED={gate.FAILED}")
    if gate.FAILED:
        return 1
    print("G101_PLAY_RESULT=PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
