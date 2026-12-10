#!/usr/bin/env python3
"""G145 acceptance driver: exact-request LLM response cache.

The mock endpoint returns a counter-bearing final answer. The editor probe asks
the same prompt twice, then disables the cache, waits for the TTL, exercises
LRU eviction, and finally proves a tool call is still executed when only the
final tool-free answer is cached. Standard library only.
"""

from __future__ import annotations

import argparse
import json
import shutil
import subprocess
import sys
import tempfile
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g145-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")

COUNT = 0
COUNT_LOCK = threading.Lock()


def _sse(payload: dict | str) -> str:
    body = payload if isinstance(payload, str) else json.dumps(payload, ensure_ascii=False)
    return f"data: {body}\n\n"


def _final(text: str) -> str:
    return (
        _sse({"choices": [{"delta": {"role": "assistant", "content": text}}]})
        + _sse({"choices": [{"delta": {}, "finish_reason": "stop"}]})
        + _sse({"choices": [], "usage": {"prompt_tokens": 100, "completion_tokens": 20}})
        + _sse("[DONE]")
    )


def _tool_response(call_id: str, name: str, args: dict) -> str:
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
        + _sse({"choices": [], "usage": {"prompt_tokens": 100, "completion_tokens": 10}})
        + _sse("[DONE]")
    )


def decide(body: dict, count: int) -> str:
    messages = body.get("messages", [])
    last_user = ""
    for message in messages:
        if message.get("role") == "user":
            content = message.get("content", "")
            last_user = str(content) if isinstance(content, str) else json.dumps(content, ensure_ascii=False)
    prompt = last_user.lower()
    tool_count = sum(1 for message in messages if message.get("role") == "tool")
    if "cache tool once" in prompt:
        if tool_count == 0:
            return _tool_response("call_read", "workspace_read", {"path": "project.godot"})
        return _final(f"tool_done_{count}")
    if "alpha" in prompt:
        return _final(f"cache_alpha_{count}")
    if "beta" in prompt:
        return _final(f"cache_beta_{count}")
    if "gamma" in prompt:
        return _final(f"cache_gamma_{count}")
    return _final(f"cache_other_{count}")


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def do_POST(self) -> None:  # noqa: N802 - BaseHTTPRequestHandler API
        global COUNT
        length = int(self.headers.get("Content-Length", "0"))
        raw = self.rfile.read(length)
        try:
            body = json.loads(raw.decode("utf-8"))
        except json.JSONDecodeError:
            body = {}
        with COUNT_LOCK:
            COUNT += 1
            count = COUNT
        data = decide(body, count).encode("utf-8")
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


def copy_project() -> tuple[Path, Path]:
    tmp = Path(tempfile.mkdtemp(prefix="g145-cache-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid"))
    return tmp, project


def run(exe: Path, keep: bool, timeout: float) -> None:
    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    port = int(server.server_address[1])
    tmp, project = copy_project()
    log_path = tmp / "g145.log"
    try:
        cmd = [
            str(exe),
            "--editor",
            "--headless",
            "--path",
            str(project),
            "--agent-allow-danger",
            f"--g145-endpoint=http://127.0.0.1:{port}/v1/chat/completions",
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
            raise RuntimeError(f"editor exited {completed.returncode}\n{output[-5000:]}")
        if "G145_RESULT=PASS" not in output:
            raise RuntimeError(f"G145 probe did not pass\n{output[-5000:]}")
        if "G145_FAILURES=0" not in output:
            raise RuntimeError(f"G145 probe reported failures\n{output[-5000:]}")
        with COUNT_LOCK:
            count = COUNT
        print(f"G145_HTTP_REQUESTS={count}")
        if count != 11:
            raise RuntimeError(f"expected 11 HTTP requests, got {count}\n{output[-5000:]}")
        print(f"G145_LOG={log_path}")
    finally:
        server.shutdown()
        server.server_close()
        if not keep:
            shutil.rmtree(tmp, ignore_errors=True)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=180.0)
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G145_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    try:
        run(args.exe, args.keep, args.timeout)
    except Exception as exc:  # noqa: BLE001 - driver reports the failure
        print(f"G145_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    print("G145_RESULT=PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
