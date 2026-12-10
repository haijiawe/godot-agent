#!/usr/bin/env python3
"""G132 acceptance: retry one failed tool call from Workbench and external UI.

The mock model calls `workspace.read` on a missing file, then stops. The probe
asserts the tool card is retryable, creates the file, and retries from the
native `CardToolRetry` button. A second chat repeats the flow through
`agent/ui_command { action: "retry", call_id }` and checks the old tool message
is replaced instead of appended. G142 adds two edited-argument phases: the
details dialog's JSON editor rewrites the failed call before retry, and
`ui_command` accepts an `args` object for the same purpose.
"""

from __future__ import annotations

import argparse
import sys
import threading
from http.server import ThreadingHTTPServer
from pathlib import Path

import g126_plan_repair as base


def run(exe: Path, keep: bool, timeout: float) -> None:
    server = ThreadingHTTPServer(("127.0.0.1", 0), base.Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    port = int(server.server_address[1])
    endpoint = f"http://127.0.0.1:{port}/v1/chat/completions"
    try:
        base._run_mode(exe, endpoint, "tool_retry", timeout, keep)
    finally:
        server.shutdown()
        server.server_close()


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=base.DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=180.0)
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G132_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    try:
        run(args.exe, args.keep, args.timeout)
    except Exception as exc:  # noqa: BLE001 - driver reports the failure
        print(f"G132_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    print("G132_TOOL_RETRY=PASS")
    print("G132_RESULT=PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
