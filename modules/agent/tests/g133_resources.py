#!/usr/bin/env python3
"""G133 acceptance: per-chat resources panel in Workbench.

The mock model reads a script, a scene and an image in one chat. The probe
asserts `llm_resources()` and `llm_state().resources` agree, the Resources tab
lists three paths, activating an entry navigates the FileSystem dock, a new
chat starts with an empty list, and switching back restores it.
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
        base._run_mode(exe, endpoint, "resources", timeout, keep)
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
        print(f"G133_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    try:
        run(args.exe, args.keep, args.timeout)
    except Exception as exc:  # noqa: BLE001 - driver reports the failure
        print(f"G133_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    print("G133_RESOURCES=PASS")
    print("G133_RESULT=PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
