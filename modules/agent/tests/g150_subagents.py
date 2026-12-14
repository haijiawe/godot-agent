#!/usr/bin/env python3
"""G150 acceptance driver: read-only parent/child subagents.

Starts a deterministic OpenAI-compatible SSE endpoint, runs the editor probe,
then checks both the probe's G150_* evidence and the actual request tool lists.
Standard library only.
"""

from __future__ import annotations

import argparse
import json
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g150-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
REQUESTS: list[dict] = []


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


TASK_MARKERS = (
    "G150_PARENT_ORCHESTRATE",
    "G150_REC_CHILD",
    "G150_REC_GRAND",
    "G150_CHILD_READ",
    "G150_CHILD_WRITE",
    "G150_CHILD_TIMEOUT",
    "G150_CHILD_HOLD",
)


def _task_marker(messages: list[dict]) -> str:
    """The task the newest user turn is about.

    A turn that runs out of steps is closed by a framework user message ("tools
    are off, write the final answer"), so its last user turn no longer names a
    task. Reading only the last user turn turns a correct run into
    `unexpected_prompt`; walk back to the newest user turn that names one.
    """
    for message in reversed(messages):
        if message.get("role") != "user":
            continue
        text = str(message.get("content", ""))
        for marker in TASK_MARKERS:
            if marker in text:
                return marker
    return ""


def _last_user(messages: list[dict]) -> str:
    text = ""
    for message in messages:
        if message.get("role") == "user":
            text = str(message.get("content", ""))
    return text


def _tool_contents(messages: list[dict]) -> list[str]:
    return [str(m.get("content", "")) for m in messages if m.get("role") == "tool"]


def _find_key(value: object, wanted: str) -> object:
    if isinstance(value, dict):
        if wanted in value:
            return value[wanted]
        for item in value.values():
            found = _find_key(item, wanted)
            if found is not None:
                return found
    elif isinstance(value, list):
        for item in value:
            found = _find_key(item, wanted)
            if found is not None:
                return found
    return None


def _tool_payloads(messages: list[dict]) -> list[dict]:
    payloads: list[dict] = []
    for content in _tool_contents(messages):
        try:
            value = json.loads(content)
        except json.JSONDecodeError:
            continue
        if isinstance(value, dict):
            payloads.append(value)
    return payloads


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


def decide(body: dict) -> str:
    messages = body.get("messages", [])
    marker = _task_marker(messages)
    tool_count = sum(1 for m in messages if m.get("role") == "tool")

    if marker == "G150_CHILD_READ":
        if tool_count == 0:
            return _tool_response("child_read", "workspace_read", {"path": "project.godot"})
        return _final("child_read_ok")

    if marker == "G150_CHILD_WRITE":
        if tool_count == 0:
            patch = "diff --git a/g150_forbidden.txt b/g150_forbidden.txt\n--- /dev/null\n+++ b/g150_forbidden.txt\n@@ -0,0 +1,1 @@\n+G150\n"
            return _tool_response("child_write", "workspace_apply_patch", {"patch": patch})
        joined = "\n".join(_tool_contents(messages))
        return _final("child_write_denied_ok" if "policy_denied" in joined else "child_write_unexpected")

    if marker == "G150_CHILD_TIMEOUT":
        # Keep the request in flight past the 5000 ms child timeout, then send a
        # late response so the probe also exercises late-response draining.
        time.sleep(6.5)
        return _final("child_timeout_late")

    if marker == "G150_CHILD_HOLD":
        time.sleep(1.2)
        return _final("child_hold_done")

    if marker == "G150_REC_CHILD":
        if tool_count == 0:
            return _tool_response(
                "rec_child_spawn",
                "agent_spawn",
                {"task": "G150_REC_GRAND", "roles": [], "max_steps": 2, "timeout_ms": 30000},
            )
        child_id = _last_child_id(messages)
        if child_id and not _last_done(messages) and tool_count < 12:
            return _tool_response("rec_child_wait", "agent_wait", {"child_id": child_id})
        return _final("rec_child_ok")

    if marker == "G150_REC_GRAND":
        # This child is at the depth limit. Its tool schema must not contain
        # agent_spawn; calling it anyway must be rejected by the host gate.
        if tool_count == 0:
            return _tool_response(
                "rec_grand_spawn",
                "agent_spawn",
                {"task": "G150_REC_DEPTH3", "roles": [], "max_steps": 2, "timeout_ms": 30000},
            )
        joined = "\n".join(_tool_contents(messages))
        return _final("rec_grand_depth_denied_ok" if "policy_denied" in joined or "depth limit" in joined else "rec_grand_unexpected")

    if marker == "G150_PARENT_ORCHESTRATE":
        if tool_count == 0:
            return _tool_response(
                "parent_spawn",
                "agent_spawn",
                {
                    "task": "G150_CHILD_READ",
                    "roles": ["admin"],
                    "max_steps": 3,
                    "timeout_ms": 30000,
                },
            )
        child_id = _last_child_id(messages)
        if child_id and not _last_done(messages) and tool_count < 16:
            return _tool_response("parent_wait", "agent_wait", {"child_id": child_id})
        return _final("parent_done_ok")

    return _final("unexpected_prompt")


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def handle(self) -> None:
        try:
            super().handle()
        except (BrokenPipeError, ConnectionAbortedError, ConnectionResetError):
            # Cancelled children close their socket mid-request.
            pass

    def do_POST(self) -> None:  # noqa: N802 - BaseHTTPRequestHandler API
        length = int(self.headers.get("Content-Length", "0"))
        raw = self.rfile.read(length)
        try:
            body = json.loads(raw.decode("utf-8"))
        except (UnicodeDecodeError, json.JSONDecodeError):
            body = {}
        REQUESTS.append(body)
        payload = decide(body).encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream; charset=utf-8")
        self.send_header("Cache-Control", "no-cache")
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        try:
            self.wfile.write(payload)
            self.wfile.flush()
        except (BrokenPipeError, ConnectionAbortedError):
            # The timeout probe cancels the child while the mock is still
            # sleeping; the late response intentionally has no reader.
            pass

    def log_message(self, fmt: str, *args: object) -> None:
        return


def _request_for(prompt: str) -> dict:
    for body in REQUESTS:
        if prompt in _last_user(body.get("messages", [])):
            return body
    return {}


def _tool_names(body: dict) -> list[str]:
    names: list[str] = []
    for item in body.get("tools", []):
        function = item.get("function", {}) if isinstance(item, dict) else {}
        name = function.get("name", "")
        if isinstance(name, str):
            names.append(name)
    return names


def run(exe: Path, keep: bool, timeout: float) -> None:
    REQUESTS.clear()
    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    port = int(server.server_address[1])
    tmp = Path(tempfile.mkdtemp(prefix="g150-subagents-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid"))
    log_path = tmp / "g150.log"
    try:
        cmd = [
            str(exe),
            "--editor",
            "--headless",
            "--path",
            str(project),
            "--agent-allow-danger",
            f"--g150-endpoint=http://127.0.0.1:{port}/v1/chat/completions",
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
            raise RuntimeError(f"editor exited {completed.returncode}\n{output[-8000:]}")
        if "G150_RESULT=PASS" not in output or "G150_FAILURES=0" not in output:
            raise RuntimeError(f"G150 probe did not pass\n{output[-16000:]}")
        if not REQUESTS:
            raise RuntimeError("mock model received no request")

        parent = _request_for("G150_PARENT_ORCHESTRATE")
        parent_tools = _tool_names(parent)
        if "agent_spawn" not in parent_tools or "agent_wait" not in parent_tools:
            raise RuntimeError(f"parent tool list lacks orchestration tools: {parent_tools}")
        if "agent_team" not in parent_tools:
            raise RuntimeError(f"parent tool list lacks agent_team status: {parent_tools}")

        child_read = _request_for("G150_CHILD_READ")
        child_tools = _tool_names(child_read)
        if "workspace_read" not in child_tools:
            raise RuntimeError(f"child lost workspace_read: {child_tools}")
        if "workspace_apply_patch" in child_tools or "agent_spawn" in child_tools:
            raise RuntimeError(f"child tool list leaked a write/orchestration tool: {child_tools}")
        # Compare against the live admin read-only list instead of a hardcoded
        # count: the tool registry grows over time, and a stale number turns a
        # correct child into a false failure.
        expected_tools = None
        for line in output.splitlines():
            if line.startswith("G150_ADMIN_READONLY_TOOL_NAMES="):
                expected_tools = json.loads(line.split("=", 1)[1])
                break
        if not isinstance(expected_tools, list):
            raise RuntimeError("probe did not report the admin read-only tool list")
        # The host registry uses dotted names; the OpenAI request schema uses
        # underscore names. Normalize before comparing the two surfaces.
        expected_tools = [name.replace(".", "_") for name in expected_tools]
        # Children get a curated router surface, not the admin list: they reach the
        # rest on demand through tool_search. The invariant is containment plus
        # discovery, not equality — any tool a child sees must still be something
        # the admin read-only tier could hand it, the child surface must stay
        # strictly smaller, and tool_search must be there to open the rest.
        allowed = set(expected_tools) | {"tool_search"}
        unknown = sorted(set(child_tools) - allowed)
        if unknown:
            raise RuntimeError(
                f"child tool list exposes tools outside the admin read-only tier: {unknown}"
            )
        if "tool_search" not in child_tools:
            raise RuntimeError(
                f"child lost tool_search, so the curated surface cannot be widened: {child_tools}"
            )
        if len(child_tools) >= len(expected_tools):
            raise RuntimeError(
                f"child tool list is not narrower than admin's: "
                f"child={len(child_tools)} admin={len(expected_tools)}"
            )

        child_write = _request_for("G150_CHILD_WRITE")
        write_tools = _tool_names(child_write)
        if "workspace_apply_patch" in write_tools:
            raise RuntimeError(f"child write request leaked workspace_apply_patch: {write_tools}")

        rec_child = _request_for("G150_REC_CHILD")
        rec_child_tools = _tool_names(rec_child)
        if "agent_spawn" not in rec_child_tools:
            raise RuntimeError(f"orchestrator child lacks agent_spawn: {rec_child_tools}")
        rec_grand = _request_for("G150_REC_GRAND")
        rec_grand_tools = _tool_names(rec_grand)
        if "agent_spawn" in rec_grand_tools:
            raise RuntimeError(f"depth-2 grandchild leaked agent_spawn: {rec_grand_tools}")
        if _request_for("G150_REC_DEPTH3"):
            raise RuntimeError("depth-3 child was spawned despite the depth limit")

        print(f"G150_LOG={log_path}")
        print(f"G150_REQUESTS={len(REQUESTS)}")
        print(f"G150_PARENT_TOOLS={len(parent_tools)}")
        print(f"G150_CHILD_READ_TOOLS={len(child_tools)}")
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
        print(f"G150_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    try:
        run(args.exe, args.keep, args.timeout)
    except Exception as exc:  # noqa: BLE001
        print(f"G150_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    print("G150_RESULT=PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
