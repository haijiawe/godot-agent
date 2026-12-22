#!/usr/bin/env python3
"""G420 (S2): A4 tools memo + A5 turn journal projection cache.

Boots the real editor with the g420 fixture (an EditorPlugin drives the real
LLM loop) and a deterministic SSE model that answers 5 steps with
`workspace.read` before its final text:

  * every request carries the same tool list (byte-for-byte equal JSON);
  * `build_tools_ms` was sampled once per request, `build_tools_cache_hits`
    counts at least the cached requests, and the cached samples stay under the
    0.2 ms budget;
  * `llm_journal_state()` exposes a monotonic `revision`;
  * repeated `llm_journal_projection()` reads return the same projection and
    each cached read costs < 1 ms;
  * reading the projection never bumps the journal revision.

Run: python tests/g420_s2_cache.py --exe <editor console exe> [--keep]
"""

from __future__ import annotations

import argparse
import json
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g420-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")

STEPS = 5
MARKERS = (
    "host_present",
    "endpoint",
    "configured",
    "asked",
    "turn_done",
    "build_tools_sampled",
    "build_tools_cache_hits",
    "build_tools_median_under_budget",
    "build_tools_hit_under_budget",
    "journal_revision_exposed",
    "journal_projection_stable",
    "journal_projection_cached_under_1ms",
    "journal_revision_unchanged_by_reads",
)


def _sse(payload: dict | str) -> str:
    body = payload if isinstance(payload, str) else json.dumps(payload, ensure_ascii=False)
    return f"data: {body}\n\n"


def _tool_call(call_id: str, name: str, args: dict) -> str:
    return (
        _sse({"choices": [{"delta": {"role": "assistant"}}]})
        + _sse(
            {
                "choices": [
                    {
                        "delta": {
                            "tool_calls": [
                                {
                                    "index": 0,
                                    "id": call_id,
                                    "type": "function",
                                    "function": {"name": name, "arguments": json.dumps(args)},
                                }
                            ]
                        }
                    }
                ]
            }
        )
        + _sse({"choices": [{"delta": {}, "finish_reason": "tool_calls"}]})
        + _sse({"choices": [], "usage": {"prompt_tokens": 120, "completion_tokens": 20}})
        + _sse("[DONE]")
    )


def _final(text: str) -> str:
    return (
        _sse({"choices": [{"delta": {"role": "assistant", "content": text}}]})
        + _sse({"choices": [{"delta": {}, "finish_reason": "stop"}]})
        + _sse({"choices": [], "usage": {"prompt_tokens": 120, "completion_tokens": 8}})
        + _sse("[DONE]")
    )


class State:
    def __init__(self) -> None:
        self.requests = 0
        self.tools_json: list[str] = []
        self.tool_counts: list[int] = []


def make_handler(state: State):
    class Handler(BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def do_POST(self) -> None:  # noqa: N802
            length = int(self.headers.get("Content-Length", "0"))
            raw = self.rfile.read(length)
            try:
                body = json.loads(raw.decode("utf-8"))
            except json.JSONDecodeError:
                body = {}
            state.requests += 1
            n = state.requests
            tools = body.get("tools") or []
            state.tools_json.append(json.dumps(tools, sort_keys=True))
            state.tool_counts.append(len(tools))
            if n <= STEPS:
                path = "project.godot" if n % 2 else "notes.txt"
                payload = _tool_call(f"call_g420_{n}", "workspace_read", {"path": path})
            else:
                payload = _final("g420 cache run finished")
            data = payload.encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.send_header("Cache-Control", "no-cache")
            self.send_header("Content-Length", str(len(data)))
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(data)
            self.wfile.flush()

        def log_message(self, _format: str, *_args: object) -> None:
            return

    return Handler


def _wait_line_safe(text: str) -> str:
    return text


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=240.0)
    args = parser.parse_args()
    if not args.exe.is_file():
        print(f"G420_FAIL missing exe {args.exe}")
        return 2

    state = State()
    server = ThreadingHTTPServer(("127.0.0.1", 0), make_handler(state))
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    port = int(server.server_address[1])
    endpoint = f"http://127.0.0.1:{port}/v1/chat/completions"

    tmp = Path(tempfile.mkdtemp(prefix="g420-s2-"))
    project = tmp / "project"
    log_path = tmp / "g420.log"
    try:
        shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid"))
        completed = subprocess.run(
            [
                str(args.exe),
                "--editor",
                "--headless",
                "--path",
                str(project),
                f"--g420-endpoint={endpoint}",
            ],
            cwd=project,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=args.timeout,
        )
        output = (completed.stdout or "") + "\n" + (completed.stderr or "")
        log_path.write_text(output, encoding="utf-8")
        failures: list[str] = []
        if completed.returncode != 0:
            failures.append(f"editor exited {completed.returncode}")
        for line in output.splitlines():
            if line.startswith("G420_FAIL="):
                failures.append(line)
        for marker in MARKERS:
            if f"G420_PASS={marker}" not in output:
                failures.append(f"missing marker {marker}")
        if "G420_RESULT=PASS" not in output or "G420_FAILURES=0" not in output:
            failures.append("probe did not report PASS")

        py_checks = [
            ("six_requests", state.requests == STEPS + 1, state.requests),
            ("tools_sent_every_request", all(c > 0 for c in state.tool_counts), state.tool_counts),
            (
                "tools_list_identical_across_requests",
                bool(state.tools_json) and all(t == state.tools_json[0] for t in state.tools_json),
                [len(t) for t in state.tools_json],
            ),
        ]
        for name, ok, detail in py_checks:
            if ok:
                print(f"G420_PASS={name}")
            else:
                failures.append(f"{name} {detail!r}")
                print(f"G420_FAIL={name} {detail!r}")

        if failures:
            print("G420_FAILURES_DETAIL=" + json.dumps(failures, ensure_ascii=False))
            print(f"G420_LOG={log_path}")
            return 1
        print(f"G420_TOOLS_COUNT={state.tool_counts[0]}")
        print(f"G420_REQUESTS={state.requests}")
        print("G420_RESULT=PASS")
        return 0
    except subprocess.TimeoutExpired:
        print("G420_FAIL editor timed out")
        return 1
    finally:
        server.shutdown()
        server.server_close()
        if not args.keep:
            shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())