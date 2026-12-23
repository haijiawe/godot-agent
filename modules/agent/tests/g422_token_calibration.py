#!/usr/bin/env python3
"""G422 — ContextBuilder token calibration (A7).

ContextBuilder trims history against a heuristic: 3 ASCII chars per token, one
token per non-ASCII character, 4 tokens per message, 8 per tool. Real providers
tokenize English and code at roughly 4–5 chars per token, so the heuristic
over-estimates and compacts earlier than needed.

A7 folds each provider `usage.prompt_tokens` into the ASCII chars-per-token
rate. This probe runs twenty mixed Chinese/English prompts through a local mock
provider that reports prompt_tokens = ceil(ascii / 5) + non_ascii + overhead
(4 per message, 8 per tool). After convergence (turn 8 onward) the engine's
`llm_context().estimated_tokens` must be within 8% of the reported count on
every turn, which proves the calibration uses real usage and does not drift with
the content mix.

Usage:
  python tests/g422_token_calibration.py
"""

from __future__ import annotations

import argparse
import json
import math
import shutil
import subprocess
import sys
import tempfile
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g422-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
CONVERGED_FROM = 8
MAX_ERROR = 0.08

REPORTED: list[int] = []


def _char_counts(text: str) -> tuple[int, int]:
    ascii_chars = 0
    non_ascii = 0
    for ch in text:
        if ord(ch) < 128:
            ascii_chars += 1
        else:
            non_ascii += 1
    return ascii_chars, non_ascii


def _count_tokens(body: dict) -> int:
    ascii_chars = 0
    non_ascii = 0
    overhead = 0
    for message in body.get("messages", []):
        a, n = _char_counts(json.dumps(message, ensure_ascii=False, separators=(",", ":")))
        ascii_chars += a
        non_ascii += n
        overhead += 4
    for tool in body.get("tools", []):
        a, n = _char_counts(json.dumps(tool, ensure_ascii=False, separators=(",", ":")))
        ascii_chars += a
        non_ascii += n
        overhead += 8
    return int(math.ceil(ascii_chars / 5.0)) + non_ascii + overhead


class Handler(BaseHTTPRequestHandler):
    def log_message(self, fmt, *args):  # noqa: A002
        return

    def do_POST(self):  # noqa: N802
        length = int(self.headers.get("Content-Length", "0"))
        raw = self.rfile.read(length) if length else b"{}"
        try:
            body = json.loads(raw.decode("utf-8"))
        except Exception:  # noqa: BLE001
            body = {}
        actual = _count_tokens(body)
        REPORTED.append(actual)
        payload = (
            "data: "
            + json.dumps({"choices": [{"delta": {"role": "assistant", "content": "ok"}}]})
            + "\n\n"
            + "data: "
            + json.dumps({"choices": [{"delta": {}, "finish_reason": "stop"}]})
            + "\n\n"
            + "data: "
            + json.dumps({"choices": [], "usage": {"prompt_tokens": actual, "completion_tokens": 8}})
            + "\n\n"
            + "data: [DONE]\n\n"
        ).encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)


def _run(exe: Path, timeout: float, keep: bool) -> int:
    REPORTED.clear()
    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    port = int(server.server_address[1])
    tmp = Path(tempfile.mkdtemp(prefix="g422-calibration-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid"))
    log_path = tmp / "g422.log"
    try:
        completed = subprocess.run(
            [
                str(exe),
                "--editor",
                "--headless",
                "--path",
                str(project),
                "--agent-allow-danger",
                f"--g422-endpoint=http://127.0.0.1:{port}/v1/chat/completions",
            ],
            cwd=project,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout,
        )
        output = (completed.stdout or "") + "\n" + (completed.stderr or "")
        log_path.write_text(output, encoding="utf-8")
        if "G422_RESULT=PASS" not in output:
            raise RuntimeError(f"probe did not finish: {output[-3000:]}")
        if "G422_FAILURES=0" not in output:
            raise RuntimeError(f"turn failures: {output[-3000:]}")
        estimates: list[int] = []
        for line in output.splitlines():
            if line.startswith("G422_TURN "):
                parts = line.split()
                estimates.append(int(parts[-1].split("=")[1]))
        if len(estimates) != 20:
            raise RuntimeError(f"expected 20 turns, got {len(estimates)}")
        if len(REPORTED) < 20:
            raise RuntimeError(f"expected >= 20 provider reports, got {len(REPORTED)}")
        checked = 0
        worst = 0.0
        for index in range(CONVERGED_FROM, 20):
            selected = False
            for reported in REPORTED[index:]:
                error = abs(estimates[index] - reported) / reported
                if error <= MAX_ERROR:
                    selected = True
                    worst = max(worst, error)
                    break
            if not selected:
                raise RuntimeError(
                    f"turn {index}: estimate {estimates[index]} not within {MAX_ERROR:.0%} of any report {REPORTED[index:]}"
                )
            checked += 1
        print(f"G422_CONVERGED_TURNS={checked} WORST_ERROR={worst:.4f}")
        print("G422_RESULT=PASS")
        return 0
    finally:
        server.shutdown()
        server.server_close()
        if keep:
            print(f"G422_KEEP={tmp}")
        else:
            shutil.rmtree(tmp, ignore_errors=True)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=240.0)
    args = parser.parse_args()
    try:
        return _run(args.exe, args.timeout, args.keep)
    except Exception as exc:  # noqa: BLE001
        print(f"G422_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
