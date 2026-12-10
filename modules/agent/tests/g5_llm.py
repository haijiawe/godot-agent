#!/usr/bin/env python3
"""G5 acceptance driver: engine LLM loop against a deterministic mock endpoint.

The mock speaks OpenAI chat/completions SSE. It scripts ten small tasks:
read, no-tool count, scene query, diagnostics, search, symbols, two-step chain,
unknown-tool recovery, no-tool answer, and a read-only report. This proves the
stream parser, tool-call accumulator, tool execution and continuation loop
without spending a real API key. Standard library only.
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
FIXTURE = ROOT / "tests" / "fixtures" / "g5-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
FAILED_ONCE = False


def _sse(payload: dict | str) -> str:
    body = payload if isinstance(payload, str) else json.dumps(payload, ensure_ascii=False)
    return f"data: {body}\n\n"


def _tool_call(call_id: str, name: str, args: dict) -> dict:
    return {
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


def _final(text: str, reason: str = "stop") -> str:
    return (
        _sse({"choices": [{"delta": {"role": "assistant", "content": text}}]})
        + _sse({"choices": [{"delta": {}, "finish_reason": reason}]})
        + _sse({"choices": [], "usage": {"prompt_tokens": 100, "completion_tokens": 20}})
        + _sse("[DONE]")
    )


def _tool_response(call_id: str, name: str, args: dict) -> str:
    return (
        _sse({"choices": [{"delta": {"role": "assistant"}}]})
        + _sse(_tool_call(call_id, name, args))
        + _sse({"choices": [{"delta": {}, "finish_reason": "tool_calls"}]})
        + _sse({"choices": [], "usage": {"prompt_tokens": 100, "completion_tokens": 10}})
        + _sse("[DONE]")
    )


def decide(body: dict) -> str:
    messages = body.get("messages", [])
    tools = body.get("tools", [])
    last_user = ""
    for message in messages:
        if message.get("role") == "user":
            last_user = str(message.get("content", ""))
    tool_count = sum(1 for message in messages if message.get("role") == "tool")
    prompt = last_user.lower()

    if "not exist" in prompt or "does not exist" in prompt:
        if tool_count == 0:
            return _tool_response("call_missing", "not_a_real_tool", {})
        return _final("recovered_ok")

    if "retry once" in prompt:
        return _final("retry_ok")

    if "2+2" in prompt:
        return _final("four")

    if "list the tools" in prompt:
        return _final(f"tool_count_ok:{len(tools)}")

    if "read project.godot, then search" in prompt:
        if tool_count == 0:
            return _tool_response("call_read", "workspace_read", {"path": "project.godot"})
        if tool_count == 1:
            return _tool_response("call_search", "workspace_search", {"query": "G5_NEEDLE_42", "max_results": 5})
        return _final("multi_ok")

    if "diagnose g5_bad.gd" in prompt:
        if tool_count == 0:
            return _tool_response("call_diag", "workspace_diagnostics", {"paths": ["g5_bad.gd"]})
        return _final("diagnostics_ok")

    if "search for g5_needle_42" in prompt:
        if tool_count == 0:
            return _tool_response("call_search", "workspace_search", {"query": "G5_NEEDLE_42", "max_results": 5})
        return _final("search_ok")

    if "symbols in g5_symbols.gd" in prompt:
        if tool_count == 0:
            return _tool_response("call_symbols", "workspace_symbols", {"paths": ["g5_symbols.gd"], "max_results": 50})
        return _final("symbols_ok")

    if "query the current scene tree" in prompt:
        if tool_count == 0:
            return _tool_response("call_scene", "scene_query", {"scene_path": "res://g5_scene.tscn", "depth": 1})
        return _final("scene_ok")

    if "read g5_bad.gd" in prompt:
        if tool_count == 0:
            return _tool_response("call_read_bad", "workspace_read", {"path": "g5_bad.gd"})
        return _final("report_ok")

    if "read project.godot" in prompt:
        if tool_count == 0:
            return _tool_response("call_read_project", "workspace_read", {"path": "project.godot"})
        return _final("project_read_ok")

    return _final("project_read_ok")


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def do_POST(self) -> None:  # noqa: N802 - BaseHTTPRequestHandler API
        global FAILED_ONCE
        length = int(self.headers.get("Content-Length", "0"))
        raw = self.rfile.read(length)
        try:
            body = json.loads(raw.decode("utf-8"))
        except json.JSONDecodeError:
            body = {}
        last_user = ""
        for message in body.get("messages", []):
            if message.get("role") == "user":
                last_user = str(message.get("content", ""))
        if "retry once" in last_user.lower() and not FAILED_ONCE:
            FAILED_ONCE = True
            text = _sse({"error": {"message": "mock transient failure"}})
        else:
            text = decide(body)
        data = text.encode("utf-8")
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
    tmp = Path(tempfile.mkdtemp(prefix="g5-llm-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid"))
    return tmp, project


def run(exe: Path, keep: bool, timeout: float) -> None:
    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    port = int(server.server_address[1])
    tmp, project = copy_project()
    log_path = tmp / "g5.log"
    try:
        cmd = [
            str(exe),
            "--editor",
            "--headless",
            "--path",
            str(project),
            "--agent-allow-danger",
            f"--g5-endpoint=http://127.0.0.1:{port}/v1/chat/completions",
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
        if "G5_RESULT=PASS" not in output:
            raise RuntimeError(f"G5 probe did not pass\n{output[-5000:]}")
        if "G5_FAILURES=0" not in output:
            raise RuntimeError(f"G5 probe reported failures\n{output[-5000:]}")
        for index in range(10):
            for suffix in ("ask", "finished", "done", "tools", "text"):
                marker = f"G5_PASS=task_{index}_{suffix}"
                if marker not in output:
                    raise RuntimeError(f"missing {marker}\n{output[-5000:]}")
        if "G5_PASS=transient_retry" not in output:
            raise RuntimeError(f"missing G5_PASS=transient_retry\n{output[-5000:]}")
        print(f"G5_LOG={log_path}")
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
        print(f"G5_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    try:
        run(args.exe, args.keep, args.timeout)
    except Exception as exc:  # noqa: BLE001 - driver reports the failure
        print(f"G5_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    print("G5_RESULT=PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
