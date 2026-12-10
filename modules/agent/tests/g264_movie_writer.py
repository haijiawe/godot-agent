#!/usr/bin/env python3
"""G264 acceptance: runtime.run can record a game run through MovieWriter."""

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


def check(name: str, condition: bool, detail: object = "") -> None:
    global PASSED, FAILED
    if condition:
        PASSED += 1
        print(f"PASS {name}")
    else:
        FAILED += 1
        print(f"FAIL {name} {detail}")


def raw_tool(engine: V2Engine, name: str, args: dict) -> dict:
    reply = engine.call("tools/call", {"name": name, "arguments": args, "dry_run": False})
    if "error" in reply:
        return {"ok": False, "code": "rpc_error", "message": str(reply["error"]), "data": {}}
    return reply["result"]["structuredContent"]


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    args = parser.parse_args()

    root = Path(tempfile.mkdtemp(prefix="g264-movie-"))
    project = root / "project"
    try:
        shutil.copytree(REPO / "tests" / "fixtures" / "g76-project", project,
                        ignore=shutil.ignore_patterns(".godot", "*.uid"))
        with V2Engine(exe=args.exe, project=project, token="g264movie", headless=False) as engine:
            print(f"EDITOR_LOG={engine.log_path}")
            invalid = raw_tool(engine, "runtime.run", {
                "action": "start", "scene": "res://main.tscn", "record_path": "user://clip.mp4",
            })
            check("runtime.run rejects unsupported recording extension",
                  invalid.get("code") == "invalid_params", invalid)

            started = engine.tool("runtime.run", {
                "action": "start",
                "scene": "res://main.tscn",
                "timeout_ms": 20000,
                "record_path": "user://agent_recordings/g264.avi",
                "record_fps": 10,
            })["data"]
            run_id = str(started.get("run_id", ""))
            check("runtime.run starts a recorded run", bool(run_id), started)
            status_text = ""
            deadline = time.monotonic() + 20
            while time.monotonic() < deadline:
                query = engine.tool("runtime.run", {"action": "query", "run_id": run_id})["data"]
                status_text = str(query.get("status", ""))
                if status_text in {"ready", "exited", "stopped", "timeout"}:
                    break
                time.sleep(0.1)
            check("recorded run reaches ready", status_text == "ready", query)
            engine.tool("runtime.wait", {"run_id": run_id, "mode": "frames", "frames": 15})
            stopped = engine.tool("runtime.run", {"action": "query", "run_id": run_id, "stop": True})["data"]
            recording = stopped.get("recording", {})
            check("runtime.run reports recording info", recording.get("path") == "user://agent_recordings/g264.avi", recording)
            check("runtime.run reports a positive recording fps", int(recording.get("fps", 0)) == 10, recording)
            check("recording file exists after stop", recording.get("exists") is True, recording)
            check("recording file has bytes", int(recording.get("bytes", 0)) > 0, recording)

            absolute = Path(str(recording.get("absolute_path", "")))
            header = absolute.read_bytes()[:12] if absolute.is_file() else b""
            check("recording is a RIFF AVI container", header[:4] == b"RIFF" and header[8:12] == b"AVI ", header)

            print(f"RESULT passed={PASSED} failed={FAILED}")
            return 0 if FAILED == 0 else 1
    finally:
        shutil.rmtree(root, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
