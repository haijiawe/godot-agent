#!/usr/bin/env python3
"""G273 acceptance: the inline execution stage stays visible above chat.

The deterministic SSE server drives a real editor: open the fixture scene,
create one node through scene.mutate, then read the fixture PNG. The probe
checks the stage model, effect pill, preview texture, preview dialog, collapse
toggle and parent (ChatMain, not the scrolling chat body). In headful mode it
also saves the real editor screenshot used as evidence, verifies that both the
theater button and a live node box select the changed node, then starts a second
2D session to verify the 2D node overlay and click-to-select.
"""

from __future__ import annotations

import argparse
import sys
import threading
from http.server import ThreadingHTTPServer
from pathlib import Path

import g126_plan_repair as base

ROOT = Path(__file__).resolve().parents[1]
EVIDENCE = ROOT / "docs" / "evidence" / "g273"


def run(exe: Path, keep: bool, timeout: float, headful: bool, shot: Path | None,
        theater_shot: Path | None, theater_2d_shot: Path | None,
        inline_shot: Path | None, agent_stage_shot: Path | None) -> None:
    server = ThreadingHTTPServer(("127.0.0.1", 0), base.Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    port = int(server.server_address[1])
    endpoint = f"http://127.0.0.1:{port}/v1/chat/completions"
    try:
        extra = []
        if shot is not None:
            extra.append(f"--g273-shot={shot}")
        if theater_shot is not None:
            extra.append(f"--g273-theater-shot={theater_shot}")
        if theater_2d_shot is not None:
            extra.append(f"--g274-2d-shot={theater_2d_shot}")
        if inline_shot is not None:
            extra.append(f"--g273-inline-shot={inline_shot}")
        if agent_stage_shot is not None:
            extra.append(f"--g273-agent-stage-shot={agent_stage_shot}")
        base._run_mode(exe, endpoint, "visual", timeout, keep, headful=headful, extra_args=tuple(extra))
    finally:
        server.shutdown()
        server.server_close()


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=base.DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--headless", action="store_true", help="skip the real-window screenshot")
    parser.add_argument("--shot", type=Path, default=EVIDENCE / "g273-execution-stage.png")
    parser.add_argument("--theater-shot", type=Path, default=EVIDENCE / "g273-execution-theater.png")
    parser.add_argument("--theater-2d-shot", type=Path, default=EVIDENCE / "g274-execution-theater-2d.png")
    parser.add_argument("--inline-shot", type=Path, default=EVIDENCE / "g273-execution-stage-inline.png")
    parser.add_argument("--agent-stage-shot", type=Path, default=EVIDENCE / "g273-agent-stage.png")
    parser.add_argument("--timeout", type=float, default=180.0)
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G273_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    shot = None
    theater_shot = None
    theater_2d_shot = None
    inline_shot = None
    agent_stage_shot = None
    if not args.headless:
        args.shot.parent.mkdir(parents=True, exist_ok=True)
        args.theater_shot.parent.mkdir(parents=True, exist_ok=True)
        args.theater_2d_shot.parent.mkdir(parents=True, exist_ok=True)
        args.inline_shot.parent.mkdir(parents=True, exist_ok=True)
        args.agent_stage_shot.parent.mkdir(parents=True, exist_ok=True)
        shot = args.shot
        theater_shot = args.theater_shot
        theater_2d_shot = args.theater_2d_shot
        inline_shot = args.inline_shot
        agent_stage_shot = args.agent_stage_shot
    try:
        run(args.exe, args.keep, args.timeout, not args.headless, shot, theater_shot,
            theater_2d_shot, inline_shot, agent_stage_shot)
    except Exception as exc:  # noqa: BLE001 - driver reports the failure
        print(f"G273_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    if shot is not None and not shot.exists():
        print(f"G273_RESULT=FAIL: screenshot not written {shot}", file=sys.stderr)
        return 1
    if theater_shot is not None and not theater_shot.exists():
        print(f"G273_RESULT=FAIL: theater screenshot not written {theater_shot}", file=sys.stderr)
        return 1
    if theater_2d_shot is not None and not theater_2d_shot.exists():
        print(f"G273_RESULT=FAIL: 2D theater screenshot not written {theater_2d_shot}", file=sys.stderr)
        return 1
    if inline_shot is not None and not inline_shot.exists():
        print(f"G273_RESULT=FAIL: inline stage screenshot not written {inline_shot}", file=sys.stderr)
        return 1
    if agent_stage_shot is not None and not agent_stage_shot.exists():
        print(f"G273_RESULT=FAIL: agent stage screenshot not written {agent_stage_shot}", file=sys.stderr)
        return 1
    print("G273_VISUAL_EXECUTION=PASS")
    print("G273_RESULT=PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
