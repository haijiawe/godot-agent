#!/usr/bin/env python3
"""G69 acceptance: capture and 3D-pick from a specific Viewport/SubViewport.

Reuses the G68 real-3D fixture but targets its 160x90 SubViewport. Headless
covers SubViewport picking and the expected screenshot refusal; --headful also
captures the root viewport and the SubViewport to real PNG files.
"""

from __future__ import annotations

import argparse
import json
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import g68_visual_loop as base

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g68-project"
DEFAULT_EXE = base.DEFAULT_EXE
TOKEN = base.TOKEN
SUB_VIEWPORT = "/root/G68Game/SubViewport"
SUB_TARGET = "/root/G68Game/SubViewport/SubTarget"

CHECKS = 0
FAILED = 0


def check(condition: bool, name: str, detail: object = None) -> None:
    global CHECKS, FAILED
    CHECKS += 1
    if condition:
        print(f"G69_PASS={name}")
        return
    FAILED += 1
    print(f"G69_FAIL={name} {json.dumps(detail, ensure_ascii=False, default=str)}")


def copy_project() -> tuple[Path, Path]:
    tmp = Path(tempfile.mkdtemp(prefix="g69-game-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid"))
    return tmp, project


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
        "--agent-run-id=run_g69",
        "res://g68_game.tscn",
    ]
    log_path = tmp / "g69.log"
    log_file = log_path.open("wb")
    process = subprocess.Popen(cmd, cwd=project, stdout=log_file, stderr=subprocess.STDOUT)
    rpc: base.Rpc | None = None
    try:
        rpc = base.wait_connect(port, process, timeout)
        ready = rpc.call("runtime.ready")
        check(bool(ready.get("ok")), "ready", ready)
        base.wait_frame(rpc, int(ready["data"]["frame"]) + 2)

        root_pick = rpc.call("runtime.pick", {"position": [0.5, 0.5]})
        check(
            bool(root_pick.get("ok"))
            and root_pick["data"].get("collider_path") == "/root/G68Game/Target"
            and root_pick["data"].get("viewport") == "/root",
            "pick_root_viewport",
            root_pick,
        )

        sub_pick = rpc.call("runtime.pick", {"position": [0.5, 0.5], "viewport": SUB_VIEWPORT})
        check(
            bool(sub_pick.get("ok"))
            and bool(sub_pick["data"].get("hit"))
            and sub_pick["data"].get("collider_path") == SUB_TARGET,
            "pick_subviewport_hit",
            sub_pick,
        )
        check(
            bool(sub_pick.get("ok")) and sub_pick["data"].get("viewport") == SUB_VIEWPORT,
            "pick_subviewport_path",
            sub_pick,
        )

        bad_pick = rpc.call("runtime.pick", {"position": [0.5, 0.5], "viewport": "/root/G68Game/Target"})
        check(not bool(bad_pick.get("ok")) and bad_pick.get("code") == "not_found", "pick_bad_viewport", bad_pick)

        root_capture = rpc.call("runtime.capture", {})
        if headless:
            check(
                not bool(root_capture.get("ok"))
                and root_capture.get("code") == "unsupported"
                and root_capture.get("data", {}).get("reason") == "no_renderer",
                "capture_headless_rejected",
                root_capture,
            )
        else:
            check(
                bool(root_capture.get("ok"))
                and int(root_capture["data"].get("width", 0)) > 0
                and Path(root_capture["data"]["absolute_path"]).is_file(),
                "capture_root_viewport",
                root_capture,
            )
            sub_capture = rpc.call("runtime.capture", {"viewport": SUB_VIEWPORT})
            check(
                bool(sub_capture.get("ok"))
                and int(sub_capture["data"].get("width", 0)) == 160
                and int(sub_capture["data"].get("height", 0)) == 90
                and sub_capture["data"].get("viewport") == SUB_VIEWPORT
                and Path(sub_capture["data"]["absolute_path"]).is_file(),
                "capture_subviewport",
                sub_capture,
            )
            bad_capture = rpc.call("runtime.capture", {"viewport": "/root/G68Game/Target"})
            check(
                not bool(bad_capture.get("ok")) and bad_capture.get("code") == "not_found",
                "capture_bad_viewport",
                bad_capture,
            )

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
            print(f"G69_LOG={log_path}")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--headful", action="store_true")
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=15.0)
    args = parser.parse_args()
    if not args.exe.is_file():
        print(f"G69_FAIL=exe_missing {args.exe}")
        return 2
    try:
        run(args.exe, args.keep, args.timeout, headless=not args.headful)
    except Exception as exc:  # noqa: BLE001 - acceptance harness must report, not traceback
        print(f"G69_ERROR={exc}")
        return 2
    print(f"G69_SUMMARY checks={CHECKS} failed={FAILED}")
    return 0 if FAILED == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
