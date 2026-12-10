#!/usr/bin/env python3
"""G162 full-access acceptance driver.

Launches a real headless editor with --agent-full and a mock OpenAI endpoint.
The probe proves that role policy, the confirmation gate, the engine.object
blacklist and child write approval are all bypassed for the whole team.
"""

from __future__ import annotations

import argparse
import json
import shutil
import subprocess
import tempfile
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
FIXTURE = Path(__file__).resolve().parent / "fixtures" / "g162-full-access"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
REQUESTS: list[dict] = []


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
        + _sse({"choices": [{"delta": {"tool_calls": [{
            "index": 0,
            "id": call_id,
            "type": "function",
            "function": {"name": name, "arguments": json.dumps(args)},
        }]}}]})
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


def _write_op(path: str) -> dict:
    return {
        "operations": [{
            "action": "write",
            "to": path,
            "data_base64": "ZzE2Mi1vaw==",
            "overwrite": True,
            "create_dirs": True,
        }]
    }


class _Handler(BaseHTTPRequestHandler):
    def do_POST(self) -> None:  # noqa: N802
        length = int(self.headers.get("Content-Length", "0"))
        body = json.loads(self.rfile.read(length) or b"{}")
        REQUESTS.append(body)
        prompt = _last_user(body.get("messages", []))
        has_tool_result = any(message.get("role") == "tool" for message in body.get("messages", []))
        if "G162_CHILD_WRITE" in prompt:
            if has_tool_result:
                payload = _final("g162_child_done")
            else:
                payload = _tool_response(
                    f"call_g162_child_{len(REQUESTS)}",
                    "workspace_batch",
                    _write_op("res://g162_child.txt"),
                )
        else:
            payload = _final("g162_unexpected")
        data = payload.encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream; charset=utf-8")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def log_message(self, fmt: str, *args) -> None:  # noqa: A003
        return


def run(exe: Path, keep: bool, timeout: float) -> None:
    tmp = Path(tempfile.mkdtemp(prefix="g162-full-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid", "*.import"))
    server = ThreadingHTTPServer(("127.0.0.1", 0), _Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    REQUESTS.clear()
    endpoint = f"http://127.0.0.1:{server.server_address[1]}/v1/chat/completions"
    try:
        cmd = [
            str(exe),
            "--editor",
            "--headless",
            "--path",
            str(project),
            "--agent-full",
            f"--g162-endpoint={endpoint}",
        ]
        log_path = tmp / "g162.log"
        with log_path.open("w", encoding="utf-8", errors="replace") as log_file:
            try:
                completed = subprocess.run(
                    cmd, cwd=project, stdout=log_file, stderr=subprocess.STDOUT, timeout=timeout
                )
            except subprocess.TimeoutExpired as exc:
                log_file.flush()
                partial = log_path.read_text(encoding="utf-8", errors="replace")
                raise RuntimeError(f"editor timed out after {timeout:.0f}s\n{partial[-20000:]}") from exc
        output = log_path.read_text(encoding="utf-8", errors="replace")
        if completed.returncode != 0:
            raise RuntimeError(f"editor exited {completed.returncode}\n{output[-16000:]}")
        if "G162_RESULT=PASS" not in output or "G162_FAILURES=0" not in output:
            raise RuntimeError(f"G162 probe did not pass\n{output[-20000:]}")
        if len(REQUESTS) < 2:
            raise RuntimeError(f"mock LLM saw only {len(REQUESTS)} requests\n{output[-20000:]}")
        joined = json.dumps(REQUESTS, ensure_ascii=False)
        if "系统策划" not in joined:
            raise RuntimeError("child prompt lacks the Chinese role label\n" + output[-12000:])
        print(f"G162_MOCK_REQUESTS={len(REQUESTS)}")
        print(f"G162_LOG={log_path}")
        if keep:
            print(f"G162_PROJECT={project}")
        else:
            shutil.rmtree(tmp, ignore_errors=True)
    except Exception:
        print(f"G162_TMP={tmp}")
        raise
    finally:
        server.shutdown()
        server.server_close()
        thread.join(timeout=2)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=180.0)
    args = parser.parse_args()
    run(args.exe, args.keep, args.timeout)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
