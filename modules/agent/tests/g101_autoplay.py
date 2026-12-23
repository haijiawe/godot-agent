#!/usr/bin/env python3
"""Run G101's built-in no-cheat autoplay and check the real victory record.

The bot lives inside game.gd behind --g101-autoplay. It reads the live scene and
drives the same player controller (movement intent, dash request, auto-aim) with
no runtime endpoint and no debug cheats, then quits with the real result. The
default target is the exported release build: the editor build carries AgentHost
and is not representative of the shipped game's long-session stability.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import g101_professional_floor as gate  # noqa: E402

APP = "Null Signal G101"
EXPORTED = gate.ROOT / "tests" / "fixtures" / "g101-project" / "build" / "windows" / "NullSignal.exe"
CHECKS = 0
FAILED = 0


def check(ok: bool, name: str, detail=None) -> None:
    global CHECKS, FAILED
    CHECKS += 1
    if not ok:
        FAILED += 1
    print(
        ("G101_PASS=" if ok else "G101_FAIL=") + name, "" if detail is None else json.dumps(detail, ensure_ascii=False)
    )


def user_dir() -> Path:
    return Path(os.environ.get("APPDATA", "")) / "Godot" / "app_userdata" / APP


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=EXPORTED)
    parser.add_argument("--seconds", type=float, default=600.0)
    parser.add_argument(
        "--editor", action="store_true", help="run the editor binary on a copied project instead of the exported build"
    )
    parser.add_argument("--keep", action="store_true")
    parser.add_argument(
        "--out",
        type=Path,
        default=Path(os.environ.get("AGENT_EVIDENCE_DIR", str(gate.ROOT.parents[2] / "agent-evidence")))
        / "g101"
        / "g101-autoplay-victory.png",
    )
    args = parser.parse_args()

    # The default target is the exported release build. It is a build product, not
    # something a checkout carries, so an unexported tree cannot run this probe:
    # say that instead of spending ten minutes on a missing executable. run_all
    # passes the editor binary to every probe, which is not the shipped game the
    # long-session run is supposed to measure.
    editor_like = "editor" in args.exe.name.lower()
    if not args.editor and (editor_like or not args.exe.exists()):
        if EXPORTED.exists():
            args.exe = EXPORTED
        else:
            print(
                f"PROBE_SKIP=needs the exported release build at {EXPORTED}; "
                f"run g101_export.py first (run_all passes the editor binary, "
                f"which is not the shipped game)"
            )
            return 0

    tmp = None
    if args.editor:
        tmp, project = gate.copy_project()
        gate.import_project(args.exe, project)
        log_path = tmp / "g101-autoplay.log"
        cmd = [str(args.exe), "--path", str(project), "res://main.tscn", "--", "--g101-autoplay"]
        cwd = project
    else:
        project = args.exe.parent
        log_path = Path(os.environ.get("TEMP", ".")) / "g101-autoplay.log"
        cmd = [str(args.exe)]
        if os.environ.get("G101_FIXED_FPS"):
            cmd += ["--fixed-fps", os.environ["G101_FIXED_FPS"], "--disable-vsync"]
        cmd += ["--", "--g101-autoplay"]
        cwd = project
    udir = user_dir()
    result_path = udir / "g101_autoplay.json"
    shot_path = udir / "g101_autoplay.png"
    for stale in (result_path, shot_path):
        if stale.exists():
            stale.unlink()
    with log_path.open("wb") as handle:
        proc = subprocess.Popen(cmd, cwd=cwd, stdout=handle, stderr=subprocess.STDOUT)
    started = time.monotonic()
    result = None
    try:
        while time.monotonic() - started < args.seconds:
            if result_path.exists():
                try:
                    result = json.loads(result_path.read_text(encoding="utf-8"))
                    break
                except (OSError, json.JSONDecodeError):
                    pass
            if proc.poll() is not None:
                break
            time.sleep(1.0)
    finally:
        if result is not None:
            deadline = time.monotonic() + 10.0
            while proc.poll() is None and time.monotonic() < deadline:
                time.sleep(0.2)
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=10)
            except subprocess.TimeoutExpired:
                proc.kill()

    if result is None:
        print("G101_AUTOPLAY_NO_RESULT", {"returncode": proc.poll(), "log": str(log_path)})
        return 1
    elapsed = float(result.get("run_time", 0.0))
    check(bool(result.get("victory")), "autoplay_victory", result)
    check(str(result.get("phase")) == "victory", "autoplay_phase_victory", result)
    check(int(result.get("wave", 0)) == 8, "autoplay_wave_eight", result)
    check(float(result.get("hp", 0.0)) > 0.0, "autoplay_hp_positive", result)
    check(int(result.get("score", 0)) > 0, "autoplay_score_positive", result)
    check(300.0 <= elapsed <= 480.0, "autoplay_five_to_eight_minutes", result)
    check(int(result.get("kills", 0)) > 0, "autoplay_kills_positive", result)
    check(proc.returncode == 0, "autoplay_exit_zero", {"returncode": proc.returncode})
    log_text = log_path.read_text(encoding="utf-8", errors="replace")
    check("SCRIPT ERROR" not in log_text, "autoplay_no_script_errors", {"log": str(log_path)})
    check("ERROR:" not in log_text, "autoplay_no_engine_errors", {"log": str(log_path)})
    check(shot_path.exists() and shot_path.stat().st_size > 30_000, "autoplay_screenshot", {"path": str(shot_path)})
    if shot_path.exists():
        args.out.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(shot_path, args.out)
        check(args.out.exists(), "autoplay_screenshot_copied", {"path": str(args.out)})
    print("G101_AUTOPLAY_RESULT=" + json.dumps(result, ensure_ascii=False))
    print("G101_AUTOPLAY_LOG=" + str(log_path))
    print("G101_AUTOPLAY_SHOT=" + str(args.out))
    print(f"G101_AUTOPLAY_CHECKS={CHECKS} FAILED={FAILED}")
    if not args.keep and tmp is not None:
        shutil.rmtree(tmp, ignore_errors=True)
    return 0 if FAILED == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
