#!/usr/bin/env python3
"""G270 acceptance: team failure and boundary scenarios.

The editor, dispatcher, approval gate, file writes and child lifecycle are real.
Only the OpenAI-compatible model is mocked: each prompt marker maps to a fixed
tool call, a final answer, or a deliberately slow stream.
"""

from __future__ import annotations

import argparse
import base64
import json
import shutil
import subprocess
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g270-team-edge"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
REQUESTS: list[dict] = []
MARKERS: list[str] = []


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
    call = {
        "choices": [{
            "delta": {
                "tool_calls": [{
                    "index": 0,
                    "id": call_id,
                    "type": "function",
                    "function": {
                        "name": name.replace(".", "_"),
                        "arguments": json.dumps(args, ensure_ascii=False),
                    },
                }]
            }
        }]
    }
    return (
        _sse({"choices": [{"delta": {"role": "assistant"}}]})
        + _sse(call)
        + _sse({"choices": [{"delta": {}, "finish_reason": "tool_calls"}]})
        + _sse({"choices": [], "usage": {"prompt_tokens": 100, "completion_tokens": 10}})
        + _sse("[DONE]")
    )


def _last_user(messages: list[dict]) -> str:
    text = ""
    for message in messages:
        if message.get("role") == "user":
            text = str(message.get("content", ""))
    return text


def _b64(text: str) -> str:
    return base64.b64encode(text.encode("utf-8")).decode("ascii")


def _write(path: str, text: str, overwrite: bool = True) -> dict:
    return {
        "action": "write",
        "to": path,
        "data_base64": _b64(text),
        "overwrite": overwrite,
        "create_dirs": True,
    }


def _batch(operations: list[dict]) -> dict:
    return {"operations": operations}


class _Handler(BaseHTTPRequestHandler):
    def handle(self) -> None:
        try:
            super().handle()
        except (BrokenPipeError, ConnectionAbortedError, ConnectionResetError):
            # The editor closes the stream after its final response or timeout.
            pass

    def do_POST(self) -> None:  # noqa: N802
        length = int(self.headers.get("Content-Length", "0"))
        body = json.loads(self.rfile.read(length) or b"{}")
        REQUESTS.append(body)
        messages = body.get("messages", [])
        prompt = _last_user(messages)
        has_tool_result = any(message.get("role") == "tool" for message in messages)

        marker = ""
        for candidate in (
            "G270_NOWRITE", "G270_REJECT", "G270_TIMEOUT", "G270_CANCEL",
            "G270_ESCAPE", "G270_BATCH", "G270_IO", "G270_PARALLEL_A", "G270_PARALLEL_B",
        ):
            if candidate in prompt:
                marker = candidate
                break
        if marker:
            MARKERS.append(marker)

        if marker == "G270_TIMEOUT":
            time.sleep(8.0)
            payload = _final("G270_TIMEOUT_DONE")
        elif marker == "G270_CANCEL":
            time.sleep(8.0)
            payload = _final("G270_CANCEL_DONE")
        elif marker == "G270_PARALLEL_A":
            payload = _final("G270_PARALLEL_A_DONE")
        elif marker == "G270_PARALLEL_B":
            payload = _final("G270_PARALLEL_B_DONE")
        elif marker in ("G270_NOWRITE", "G270_REJECT", "G270_ESCAPE", "G270_BATCH", "G270_IO"):
            if has_tool_result:
                payload = _final(marker + "_DONE")
            else:
                if marker == "G270_NOWRITE":
                    args = _batch([_write("res://g270/nowrite.txt", "nowrite")])
                elif marker == "G270_REJECT":
                    args = _batch([_write("res://g270/rejected.txt", "rejected")])
                elif marker == "G270_ESCAPE":
                    args = _batch([_write("res://g270/../escape.txt", "escape")])
                elif marker == "G270_IO":
                    args = _batch([_write("res://g270/blocked_dir", "not-a-file")])
                else:
                    args = _batch([
                        _write("res://g270/batch_ok.txt", "batch-ok"),
                        _write("res://g270/existing.txt", "overwritten", overwrite=False),
                    ])
                payload = _tool_response(f"call_g270_{marker.lower()}", "workspace_batch", args)
        else:
            payload = _final("g270_unexpected_prompt")

        encoded = payload.encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Content-Length", str(len(encoded)))
        self.end_headers()
        self.wfile.write(encoded)

    def log_message(self, *args: object) -> None:
        pass


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--tier", choices=("danger", "write"), default="danger")
    parser.add_argument("--timeout", type=float, default=300.0)
    args = parser.parse_args()

    if not args.exe.exists():
        print(f"G270_ERROR=missing executable {args.exe}", flush=True)
        return 2
    if not FIXTURE.is_dir():
        print(f"G270_ERROR=missing fixture {FIXTURE}", flush=True)
        return 2

    tmp = Path(tempfile.mkdtemp(prefix="g270-team-edge-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid"))
    server = ThreadingHTTPServer(("127.0.0.1", 0), _Handler)
    server.daemon_threads = True
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    REQUESTS.clear()
    MARKERS.clear()
    endpoint = f"http://127.0.0.1:{server.server_address[1]}/v1/chat/completions"
    try:
        cmd = [
            str(args.exe), "--editor", "--headless", "--path", str(project),
            "--agent-allow-danger" if args.tier == "danger" else "--agent-write",
            f"--g270-endpoint={endpoint}",
        ]
        log_path = tmp / "g270.log"
        with log_path.open("w", encoding="utf-8", errors="replace") as log_file:
            completed = subprocess.run(
                cmd, cwd=project, stdout=log_file, stderr=subprocess.STDOUT,
                timeout=args.timeout,
            )
        output = log_path.read_text(encoding="utf-8", errors="replace")
        highlights = [
            line for line in output.splitlines()
            if line.startswith(("G270_FAIL=", "G270_TOOL_FAIL=", "G270_CHECKS=",
                                 "G270_FAILURES=", "G270_RESULT="))
        ]
        print(f"G270_LOG={log_path}")
        for line in highlights:
            print(line)
        if completed.returncode != 0:
            print(f"G270_ERROR=editor exited {completed.returncode}", flush=True)
            print(output[-30000:])
            return 1
        if "G270_RESULT=PASS" not in output or "G270_FAILURES=0" not in output:
            print("G270_ERROR=probe did not pass", flush=True)
            print(output[-30000:])
            return 1
        missing = [m for m in (
            "G270_NOWRITE", "G270_REJECT", "G270_TIMEOUT", "G270_CANCEL",
            "G270_ESCAPE", "G270_BATCH", "G270_IO", "G270_PARALLEL_A", "G270_PARALLEL_B",
        ) if m not in MARKERS]
        if missing:
            print(f"G270_ERROR=missing mock markers {missing}", flush=True)
            return 1
        print(f"G270_MOCK_REQUESTS={len(REQUESTS)}")
        if args.keep:
            print(f"G270_PROJECT={project}")
        return 0
    finally:
        server.shutdown()
        server.server_close()
        thread.join(timeout=2)
        if not args.keep:
            shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
