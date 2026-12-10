#!/usr/bin/env python3
"""G140 acceptance: Workbench preview thumbnail cache and pixel cap.

The mock model reads a 1600x900 PNG through workspace.read bytes. The probe
asserts the card preview texture is capped to 1024x576, the cache reports a
miss/resize on first load, and opening card details for the same path hits it.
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
        base._run_mode(exe, endpoint, "preview_cache", timeout, keep)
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
        print(f"G140_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    try:
        run(args.exe, args.keep, args.timeout)
    except Exception as exc:  # noqa: BLE001 - driver reports the failure
        print(f"G140_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    print("G140_PREVIEW_CACHE=PASS")
    print("G140_RESULT=PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
