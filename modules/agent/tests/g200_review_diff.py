#!/usr/bin/env python3
"""G200: the review pane shows a real before/after diff.

The deterministic SSE model applies a one-line patch to main.gd. The probe
checks the resource entry carries a captured baseline, the UI renders the
added line, and the selected-file label shows the +/− counts.
"""

from __future__ import annotations

import argparse
import sys
import threading
from http.server import ThreadingHTTPServer
from pathlib import Path

import g126_plan_repair as base


def run(exe: Path, keep: bool, timeout: float, headful: bool, shot: Path | None,
        chat_shot: Path | None, revert: bool) -> None:
    server = ThreadingHTTPServer(("127.0.0.1", 0), base.Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    port = int(server.server_address[1])
    endpoint = f"http://127.0.0.1:{port}/v1/chat/completions"
    extra_args: tuple[str, ...] = ()
    shots: list[str] = []
    if shot is not None:
        shots.append(f"--g200-shot={shot}")
    if chat_shot is not None:
        shots.append(f"--g204-shot={chat_shot}")
    if revert:
        shots.append("--g207-revert=1")
    if shots:
        extra_args = tuple(shots)
    try:
        base._run_mode(
            exe,
            endpoint,
            "review_diff",
            timeout,
            keep,
            headful=headful,
            extra_args=extra_args,
        )
    finally:
        server.shutdown()
        server.server_close()


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=base.DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=240.0)
    parser.add_argument("--headful", action="store_true")
    parser.add_argument("--shot", type=Path)
    parser.add_argument("--g204-shot", type=Path)
    parser.add_argument("--g207-revert", action="store_true")
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G200_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    try:
        run(args.exe, args.keep, args.timeout, args.headful, args.shot, args.g204_shot,
            args.g207_revert)
    except Exception as exc:  # noqa: BLE001 - driver reports the failure
        print(f"G200_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    print("G200_REVIEW_DIFF=PASS")
    if args.g207_revert:
        print("G207_REVERT=PASS")
    print("G200_RESULT=PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
