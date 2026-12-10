#!/usr/bin/env python3
"""G271 acceptance: nested subagent timeout and abrupt editor crash recovery.

The editor, real LlmAgent parent/child loop, real agent.spawn/agent.wait tools,
team history storage and process kill are real. Only model responses are mocked.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g271-nested-edge"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
PROJECT_NAME = "g271-nested-edge"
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
            content = message.get("content", "")
            text = content if isinstance(content, str) else json.dumps(content, ensure_ascii=False)
    return text


def _tool_payloads(messages: list[dict]) -> list[dict]:
    payloads: list[dict] = []
    for message in messages:
        if message.get("role") != "tool":
            continue
        content = message.get("content", "")
        if not isinstance(content, str):
            continue
        try:
            value = json.loads(content)
        except json.JSONDecodeError:
            continue
        if isinstance(value, dict):
            payloads.append(value)
    return payloads


def _find_key(value: object, key: str):
    if isinstance(value, dict):
        if key in value:
            return value[key]
        for child in value.values():
            found = _find_key(child, key)
            if found is not None:
                return found
    elif isinstance(value, list):
        for child in value:
            found = _find_key(child, key)
            if found is not None:
                return found
    return None


def _last_child_id(messages: list[dict]) -> str:
    for payload in reversed(_tool_payloads(messages)):
        found = _find_key(payload, "child_id")
        if isinstance(found, str) and found:
            return found
    return ""


def _last_done(messages: list[dict]) -> bool:
    for payload in reversed(_tool_payloads(messages)):
        found = _find_key(payload, "done")
        if isinstance(found, bool):
            return found
    return False


class _Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def handle(self) -> None:
        try:
            super().handle()
        except (BrokenPipeError, ConnectionAbortedError, ConnectionResetError):
            # The driver kills the editor while the hold child is in flight.
            pass

    def do_POST(self) -> None:  # noqa: N802
        length = int(self.headers.get("Content-Length", "0"))
        try:
            body = json.loads(self.rfile.read(length).decode("utf-8"))
        except (UnicodeDecodeError, json.JSONDecodeError):
            body = {}
        REQUESTS.append(body)
        messages = body.get("messages", [])
        prompt = _last_user(messages)
        tool_count = sum(1 for m in messages if m.get("role") == "tool")

        if "G271_NESTED_GRAND" in prompt:
            time.sleep(8.0)
            payload = _final("G271_GRAND_LATE")
        elif "G271_NESTED_PARENT" in prompt:
            if tool_count == 0:
                payload = _tool_response(
                    "call_g271_nested_spawn",
                    "agent_spawn",
                    {
                        "task": "G271_NESTED_GRAND 超时子任务",
                        "roles": [],
                        "max_steps": 1,
                        "timeout_ms": 5000,
                    },
                )
            else:
                child_id = _last_child_id(messages)
                if child_id and not _last_done(messages) and tool_count < 8:
                    # agent.wait is a non-blocking snapshot. Keep the model
                    # request in flight long enough for the 5s grandchild
                    # timeout to fire before returning the wait result.
                    time.sleep(6.0)
                    payload = _tool_response(
                        "call_g271_nested_wait", "agent_wait", {"child_id": child_id}
                    )
                else:
                    payload = _final("G271_PARENT_TIMEOUT_OK")
        elif "G271_HOLD" in prompt:
            time.sleep(30.0)
            payload = _final("G271_HOLD_DONE")
        else:
            payload = _final("g271_unexpected_prompt")

        encoded = payload.encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream; charset=utf-8")
        self.send_header("Content-Length", str(len(encoded)))
        self.end_headers()
        try:
            self.wfile.write(encoded)
            self.wfile.flush()
        except (BrokenPipeError, ConnectionAbortedError, ConnectionResetError):
            pass

    def log_message(self, *args: object) -> None:
        pass


def _user_dir() -> Path:
    appdata = os.environ.get("APPDATA")
    if appdata:
        return Path(appdata) / "Godot" / "app_userdata" / PROJECT_NAME
    return Path.home() / ".local" / "share" / "godot" / "app_userdata" / PROJECT_NAME


def _copy_fixture(tmp: Path) -> Path:
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid"))
    shutil.rmtree(_user_dir(), ignore_errors=True)
    return project


def _run_editor(exe: Path, project: Path, mode: str, endpoint: str, log_path: Path,
                timeout: float) -> subprocess.CompletedProcess:
    cmd = [
        str(exe), "--editor", "--headless", "--path", str(project),
        "--agent-allow-danger", f"--g271-mode={mode}", f"--g271-endpoint={endpoint}",
    ]
    with log_path.open("w", encoding="utf-8", errors="replace") as log_file:
        return subprocess.run(
            cmd, cwd=project, stdout=log_file, stderr=subprocess.STDOUT, timeout=timeout,
        )


def _run_nested(exe: Path, timeout: float) -> None:
    tmp = Path(tempfile.mkdtemp(prefix="g271-nested-"))
    project = _copy_fixture(tmp)
    server = ThreadingHTTPServer(("127.0.0.1", 0), _Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    endpoint = f"http://127.0.0.1:{server.server_address[1]}/v1/chat/completions"
    log_path = tmp / "nested.log"
    try:
        completed = _run_editor(exe, project, "nested", endpoint, log_path, timeout)
        output = log_path.read_text(encoding="utf-8", errors="replace")
        print(f"G271_NESTED_LOG={log_path}")
        for line in output.splitlines():
            if line.startswith(("G271_CHECK=", "G271_FAIL=", "G271_CHECKS=",
                                "G271_FAILURES=", "G271_RESULT=")):
                print(line)
        if completed.returncode != 0 or "G271_RESULT=PASS" not in output or "G271_FAILURES=0" not in output:
            print(output[-20000:])
            raise RuntimeError("G271 nested phase failed")
    finally:
        server.shutdown()
        server.server_close()
        thread.join(timeout=2)
        shutil.rmtree(_user_dir(), ignore_errors=True)


def _run_crash(exe: Path, timeout: float, keep: bool) -> None:
    tmp = Path(tempfile.mkdtemp(prefix="g271-crash-"))
    project = _copy_fixture(tmp)
    server = ThreadingHTTPServer(("127.0.0.1", 0), _Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    endpoint = f"http://127.0.0.1:{server.server_address[1]}/v1/chat/completions"
    hold_log = tmp / "hold.log"
    report_log = tmp / "report.log"
    marker = project / "g271_hold_ready.txt"
    try:
        cmd = [
            str(exe), "--editor", "--headless", "--path", str(project),
            "--agent-allow-danger", "--g271-mode=hold", f"--g271-endpoint={endpoint}",
        ]
        with hold_log.open("w", encoding="utf-8", errors="replace") as hold_file:
            proc = subprocess.Popen(cmd, cwd=project, stdout=hold_file, stderr=subprocess.STDOUT)
        child_id = ""
        for _ in range(600):
            if marker.exists():
                child_id = marker.read_text(encoding="utf-8", errors="replace").strip()
                if child_id:
                    break
            if proc.poll() is not None:
                break
            time.sleep(0.1)
        if not child_id:
            raise RuntimeError(f"G271 hold phase did not write marker\n{hold_log.read_text(errors='replace')[-12000:]}")
        # Deliberately kill, not quit: this simulates an editor crash while the
        # team task is running and its history row is still "running".
        proc.kill()
        proc.wait(timeout=15)
        print(f"G271_CRASH_CHILD={child_id}")
        print(f"G271_HOLD_LOG={hold_log}")

        completed = _run_editor(exe, project, "report", endpoint, report_log, timeout)
        output = report_log.read_text(encoding="utf-8", errors="replace")
        print(f"G271_REPORT_LOG={report_log}")
        for line in output.splitlines():
            if line.startswith(("G271_CHECK=", "G271_FAIL=", "G271_CHECKS=",
                                "G271_FAILURES=", "G271_RESULT=", "G271_CRASH_STATUS=")):
                print(line)
        if completed.returncode != 0 or "G271_RESULT=PASS" not in output or "G271_FAILURES=0" not in output:
            print(output[-20000:])
            raise RuntimeError("G271 crash report phase failed")
        if "G271_CRASH_STATUS=interrupted" not in output:
            raise RuntimeError("G271 crash history was not interrupted")
    finally:
        server.shutdown()
        server.server_close()
        thread.join(timeout=2)
        if keep:
            print(f"G271_TMP={tmp}")
        else:
            shutil.rmtree(_user_dir(), ignore_errors=True)
            shutil.rmtree(tmp, ignore_errors=True)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=180.0)
    parser.add_argument("--only", choices=("nested", "crash"), default=None)
    args = parser.parse_args()

    if not args.exe.exists():
        print(f"G271_ERROR=missing executable {args.exe}", flush=True)
        return 2
    if not FIXTURE.is_dir():
        print(f"G271_ERROR=missing fixture {FIXTURE}", flush=True)
        return 2

    try:
        if args.only in (None, "nested"):
            _run_nested(args.exe, args.timeout)
        if args.only in (None, "crash"):
            _run_crash(args.exe, args.timeout, args.keep)
    except Exception as exc:
        print(f"G271_ERROR={exc}", flush=True)
        return 1
    print("G271_RESULT=PASS", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
