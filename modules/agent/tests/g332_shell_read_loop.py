#!/usr/bin/env python3
"""G332 acceptance driver: a shell-read loop is refused in favour of file tools.

The mock model asks for `exec.run` with `type project.godot` again and again, the
shape a real run used 40+ times. The first three run (they are real commands),
the fourth is refused with the in-process alternative, a `workspace.read` resets
the streak, and the next shell read is allowed again.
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

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g332-shell-read-loop"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
REQUESTS: list[dict] = []
CALL_SEQ = 0
SHELL_ROUNDS = 3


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
        "index": 0,
        "id": call_id,
        "type": "function",
        "function": {"name": name, "arguments": json.dumps(args)},
    }
    return (
        _sse({"choices": [{"delta": {"role": "assistant"}}]})
        + _sse({"choices": [{"delta": {"tool_calls": [call]}}]})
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


def _tool_rounds(messages: list[dict]) -> int:
    return sum(1 for message in messages if message.get("role") == "tool")


class _Handler(BaseHTTPRequestHandler):
    def do_POST(self) -> None:  # noqa: N802
        global CALL_SEQ
        length = int(self.headers.get("Content-Length", "0"))
        body = json.loads(self.rfile.read(length) or b"{}")
        REQUESTS.append(body)
        messages = body.get("messages", [])
        prompt = _last_user(messages)
        rounds = _tool_rounds(messages)
        CALL_SEQ += 1

        if "G332_MAIN" not in prompt:
            payload = _final("g332_unknown")
        elif rounds > 5:
            payload = _final("G332_MAIN_REPORT 我看了工程文件")
        elif rounds == 4:
            # A real read tool, so the guard has to treat it as progress.
            payload = _tool_response(
                f"call_g332_read_{CALL_SEQ}", "workspace_read", {"path": "res://project.godot"}
            )
        else:
            payload = _tool_response(
                f"call_g332_exec_{CALL_SEQ}",
                "exec_run",
                {"command": "type project.godot", "timeout_sec": 20},
            )

        encoded = payload.encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Content-Length", str(len(encoded)))
        self.end_headers()
        self.wfile.write(encoded)

    def log_message(self, *args: object) -> None:
        pass


REQUIRED = [
    "host_present",
    "session_present",
    "chat_present",
    "full_access",
    "mock_endpoint",
    "mock_llm_configured",
    "ask_ok",
    "lead_finished",
    "call_count",
    "shell_reads_ran",
    "fourth_is_shell",
    "fourth_blocked",
    "block_names_tool",
    "read_tool_ran",
    "shell_allowed_after_reset",
    "streak_after_reset",
]


def run(exe: Path, keep: bool, timeout: float) -> None:
    tmp = Path(tempfile.mkdtemp(prefix="g332-shell-read-"))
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
            "--agent-allow-danger",
            f"--g332-endpoint={endpoint}",
        ]
        log_path = tmp / "g332.log"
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
        if "G332_RESULT=PASS" not in output or "G332_FAILURES=0" not in output:
            raise RuntimeError(f"G332 probe did not pass\n{output[-20000:]}")
        missing = [name for name in REQUIRED if f"G332_PASS={name}" not in output]
        if missing:
            raise RuntimeError(f"missing G332_PASS entries: {missing}\n{output[-20000:]}")
        for line in output.splitlines():
            if line.startswith(("G332_TOOL_COUNT", "G332_SHELL_STREAK", "G332_CALL[", "G332_BLOCK_MESSAGE")):
                print(line.strip())
        print(f"G332_LOG={log_path}")
        print(f"G332_MOCK_REQUESTS={len(REQUESTS)}")
        print(f"G332_CHECKS={len(REQUIRED)}")
        if keep:
            print(f"G332_PROJECT={project}")
        else:
            shutil.rmtree(tmp, ignore_errors=True)
    except Exception:
        print(f"G332_TMP={tmp}")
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