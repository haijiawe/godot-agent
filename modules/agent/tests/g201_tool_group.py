#!/usr/bin/env python3
"""G201: consecutive tool calls render as one compact tool-run group.

The deterministic SSE model returns three read-only calls, one per assistant
turn. The API must still expose three tool cards with three group ids, while the
UI collapses the adjacent run into one "运行 3 个工具" panel with one clickable
row per call. This specifically covers tool cards that cross assistant turns.
"""

from __future__ import annotations

import argparse
import sys
import threading
from http.server import ThreadingHTTPServer
from pathlib import Path

import g126_plan_repair as base


def run(exe: Path, keep: bool, timeout: float, headful: bool, shot: Path | None) -> None:
    server = ThreadingHTTPServer(("127.0.0.1", 0), base.Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    port = int(server.server_address[1])
    endpoint = f"http://127.0.0.1:{port}/v1/chat/completions"
    extra_args: tuple[str, ...] = ()
    if shot is not None:
        extra_args = (f"--g201-shot={shot}",)
    try:
        base._run_mode(
            exe,
            endpoint,
            "tool_group",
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
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G201_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    try:
        run(args.exe, args.keep, args.timeout, args.headful, args.shot)
    except Exception as exc:  # noqa: BLE001 - driver reports the failure
        print(f"G201_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    print("G201_TOOL_GROUP=PASS")
    print("G201_RESULT=PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
