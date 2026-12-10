#!/usr/bin/env python3
"""G74 acceptance: plan -> execute -> verify -> final answer.

Uses the real engine LLM loop with a deterministic SSE server. The plan has one
step and no acceptance criteria, so a successful task.verify with an empty
results array is a valid completion. The probe asserts the plan driver nudged
for verification, the task reached done, and the context snapshot carries the
finished task.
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
FIXTURE = ROOT / "tests" / "fixtures" / "g74-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")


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
        + _sse({"choices": [], "usage": {"prompt_tokens": 200, "completion_tokens": 20}})
        + _sse("[DONE]")
    )


def _final(text: str) -> str:
    return (
        _sse({"choices": [{"delta": {"role": "assistant", "content": text}}]})
        + _sse({"choices": [{"delta": {}, "finish_reason": "stop"}]})
        + _sse({"choices": [], "usage": {"prompt_tokens": 200, "completion_tokens": 20}})
        + _sse("[DONE]")
    )


def decide(body: dict) -> str:
    messages = body.get("messages", [])
    tool_count = sum(1 for message in messages if message.get("role") == "tool")
    print(f"G74_MOCK tool_count={tool_count} roles={[m.get('role') for m in messages]}", flush=True)
    if any(
        message.get("role") == "user" and "g74-context" in str(message.get("content", ""))
        for message in messages
    ):
        return _final("G74_CONTEXT_OK")
    if tool_count == 0:
        return _tool_call(
            "call_plan",
            "task_plan",
            {
                "title": "G74 Plan",
                "steps": [
                    {
                        "id": "s1",
                        "intent": "read project.godot",
                        "tool": "workspace.read",
                        "match": {},
                    }
                ],
                "acceptance": [],
            },
        )
    if tool_count == 1:
        return _tool_call("call_read", "workspace_read", {"path": "project.godot"})
    if tool_count == 2:
        return _tool_call("call_verify", "task_verify", {"results": []})
    return _final("G74_PLAN_OK")


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def do_POST(self) -> None:  # noqa: N802 - BaseHTTPRequestHandler API
        length = int(self.headers.get("Content-Length", "0"))
        raw = self.rfile.read(length)
        try:
            body = json.loads(raw.decode("utf-8"))
        except json.JSONDecodeError:
            body = {}
        data = decide(body).encode("utf-8")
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


def run(exe: Path, keep: bool, timeout: float) -> None:
    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    port = int(server.server_address[1])
    tmp = Path(tempfile.mkdtemp(prefix="g74-plan-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid"))
    log_path = tmp / "g74.log"
    try:
        cmd = [
            str(exe),
            "--editor",
            "--headless",
            "--path",
            str(project),
            "--agent-allow-danger",
            f"--g74-endpoint=http://127.0.0.1:{port}/v1/chat/completions",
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
        for marker in ("G74_RESULT=PASS", "G74_FAILURES=0"):
            if marker not in output:
                raise RuntimeError(f"missing {marker}\n{output[-5000:]}")
        for name in (
            "context_toggle",
            "context_status",
            "context_log",
            "context_api",
            "llm_configured",
            "ask_started",
            "llm_done",
            "final_text",
            "plan_done",
            "verify_prompt",
            "plan_nudges",
            "no_repair",
            "tool_rounds",
            "task_done",
            "task_steps",
            "step_done",
            "context_ok",
            "context_budget",
            "context_used",
            "ambient_project",
            "ambient_task_done",
            "task_ui_done",
            "context_tight_config",
            "context_short_ask",
            "context_short_done",
            "context_tight_budget",
            "context_dropped_old",
            "context_keeps_user",
            "context_long_ask",
            "context_long_done",
            "context_long_truncated",
            "context_long_keeps_user",
        ):
            if f"G74_PASS={name}" not in output:
                raise RuntimeError(f"missing G74_PASS={name}\n{output[-5000:]}")
        print(f"G74_LOG={log_path}")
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
        print(f"G74_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    try:
        run(args.exe, args.keep, args.timeout)
    except Exception as exc:  # noqa: BLE001 - driver reports the failure
        print(f"G74_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    print("G74_RESULT=PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
