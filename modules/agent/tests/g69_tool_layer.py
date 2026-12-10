#!/usr/bin/env python3
"""G69 tool-layer acceptance: specific-Viewport capture and 3D pick.

Starts a real headful editor and game, reaches the tools through the external
bridge, and selects the fixture's 160x90 SubViewport by path.
"""

from __future__ import annotations

import argparse
import shutil
import sys
import tempfile
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

PASSED = 0
FAILED = 0
SUB_VIEWPORT = "/root/G68Game/SubViewport"


def check(name: str, condition: bool, detail: object = "") -> None:
    global PASSED, FAILED
    if condition:
        PASSED += 1
        print(f"PASS {name}")
    else:
        FAILED += 1
        print(f"FAIL {name} {detail}")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--headless", action="store_true")
    args = parser.parse_args()

    root = Path(tempfile.mkdtemp(prefix="g69-tools-"))
    project = root / "project"
    try:
        shutil.copytree(REPO / "tests" / "fixtures" / "g68-project", project,
                        ignore=shutil.ignore_patterns(".godot", "*.uid"))
        with V2Engine(exe=args.exe, project=project, token="g69tools", headless=args.headless) as engine:
            print(f"EDITOR_LOG={engine.log_path}")
            started = engine.tool("runtime.run", {
                "action": "start",
                "scene": "res://g68_game.tscn",
                "ready_marker": "G68_GAME_READY",
                "timeout_ms": 30000,
            })
            run_id = str(started.get("data", {}).get("run_id", ""))
            check("game started through runtime.run", bool(run_id), started)
            status = ""
            deadline = time.monotonic() + 30.0
            while time.monotonic() < deadline:
                queried = engine.tool("runtime.run", {"action": "query", "run_id": run_id})
                status = str(queried.get("data", {}).get("status", ""))
                if status == "ready":
                    break
                if status in {"exited", "stopped", "timeout"}:
                    break
                time.sleep(0.1)
            check("game runtime reached ready", status == "ready", status)

            pick = engine.tool("runtime.pick", {
                "run_id": run_id,
                "position": [0.5, 0.5],
                "viewport": SUB_VIEWPORT,
            })
            check("runtime.pick hits the SubViewport target",
                  bool(pick.get("ok"))
                  and pick["data"].get("collider_path") == "/root/G68Game/SubViewport/SubTarget", pick)
            check("runtime.pick reports the SubViewport path",
                  bool(pick.get("ok")) and pick["data"].get("viewport") == SUB_VIEWPORT, pick)

            if args.headless:
                capture = engine.tool("runtime.capture", {"run_id": run_id, "viewport": SUB_VIEWPORT})
                check("runtime.capture rejects headless",
                      not bool(capture.get("ok")) and capture.get("code") == "unsupported", capture)
            else:
                capture = engine.tool("runtime.capture", {"run_id": run_id, "viewport": SUB_VIEWPORT})
                check("runtime.capture honors the SubViewport size",
                      bool(capture.get("ok"))
                      and int(capture["data"].get("width", 0)) == 160
                      and int(capture["data"].get("height", 0)) == 90, capture)
                check("runtime.capture reports the SubViewport path",
                      bool(capture.get("ok")) and capture["data"].get("viewport") == SUB_VIEWPORT, capture)

            bad = engine.call("tools/call", {
                "name": "runtime.capture",
                "arguments": {"run_id": run_id, "viewport": "/root/G68Game/Target"},
                "dry_run": False,
            })
            bad_result = bad.get("result", {}).get("structuredContent", {})
            check("runtime.capture rejects a non-Viewport path",
                  not bool(bad_result.get("ok")) and bad_result.get("code") == "not_found", bad_result)

            engine.tool("runtime.run", {"action": "query", "run_id": run_id, "stop": True})
    finally:
        shutil.rmtree(root, ignore_errors=True)

    print(f"G69_TOOL_RESULT={'PASS' if FAILED == 0 else 'FAIL'} checks={PASSED} failed={FAILED}")
    return 0 if FAILED == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
