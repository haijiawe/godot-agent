#!/usr/bin/env python3
"""G127 acceptance: retry the last user request from a stopped error card.

Runs the real engine LLM loop with the G126 deterministic SSE server:

  1. drive the budget scenario to `repair_budget_exhausted`;
  2. assert the error card is marked retryable and Workbench rendered the
     `CardRetry` button;
  3. press it, then assert the loop restarted at step 0 / tool 0 with the
     same prompt and no leftover error card;
  4. cancel and assert the loop returns to idle.

The mock replays the budget sequence after the retry because the retry
truncates the failed turn from history before re-sending the user prompt.
"""

from __future__ import annotations

import argparse
import shutil
import subprocess
import sys
import tempfile
import threading
from http.server import ThreadingHTTPServer
from pathlib import Path

import g126_plan_repair as base

DEFAULT_EXE = base.DEFAULT_EXE
FIXTURE = base.FIXTURE

MARKERS = (
    "mode",
    "endpoint",
    "configured",
    "ask_started",
    "budget_status",
    "budget_error_card",
    "error_card_retryable",
    "retry_button_present",
    "retry_streaming",
    "retry_step_reset",
    "retry_tools_reset",
    "retry_error_card_gone",
    "retry_cancelled",
    "retry_idle",
)


def _run(exe: Path, endpoint: str, timeout: float, keep: bool) -> None:
    tmp = Path(tempfile.mkdtemp(prefix="g127-retry-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid"))
    log_path = tmp / "g127-retry.log"
    try:
        cmd = [
            str(exe),
            "--editor",
            "--headless",
            "--path",
            str(project),
            "--agent-allow-danger",
            f"--g126-endpoint={endpoint}",
            "--g126-mode=retry",
        ]
        completed = subprocess.run(
            cmd,
            cwd=project,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout,
        )
        output = (completed.stdout or "") + "\n" + (completed.stderr or "")
        log_path.write_text(output, encoding="utf-8")
        if completed.returncode != 0:
            raise RuntimeError(f"retry: editor exited {completed.returncode}\n{output[-6000:]}")
        for marker in ("G127_RESULT=PASS", "G127_FAILURES=0"):
            if marker not in output:
                raise RuntimeError(f"retry: missing {marker}\n{output[-6000:]}")
        for name in MARKERS:
            if f"G126_PASS={name}" not in output and f"G127_PASS={name}" not in output:
                raise RuntimeError(f"retry: missing marker {name}\n{output[-6000:]}")
        if "G127_FAIL=" in output or "G126_FAIL=" in output:
            raise RuntimeError(f"retry: failures in probe\n{output[-6000:]}")
        print(f"G127_RETRY_LOG={log_path}")
    finally:
        if not keep:
            shutil.rmtree(tmp, ignore_errors=True)


def run(exe: Path, keep: bool, timeout: float) -> None:
    server = ThreadingHTTPServer(("127.0.0.1", 0), base.Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    port = int(server.server_address[1])
    endpoint = f"http://127.0.0.1:{port}/v1/chat/completions"
    try:
        _run(exe, endpoint, timeout, keep)
    finally:
        server.shutdown()
        server.server_close()


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=180.0)
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G127_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    try:
        run(args.exe, args.keep, args.timeout)
    except Exception as exc:  # noqa: BLE001 - driver reports the failure
        print(f"G127_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    print("G127_RETRY=PASS")
    print("G127_RESULT=PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
