#!/usr/bin/env python3
"""G148 acceptance driver: project-scoped team roles and tool policy."""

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
FIXTURE = ROOT / "tests" / "fixtures" / "g148-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")

POLICY_PATCH = (
    "diff --git a/g148_policy.txt b/g148_policy.txt\n"
    "new file mode 100644\n"
    "--- /dev/null\n"
    "+++ b/g148_policy.txt\n"
    "@@ -0,0 +1,1 @@\n"
    "+G148_POLICY\n"
)

REQUESTS: list[dict] = []


def _sse(payload: dict | str) -> str:
    body = payload if isinstance(payload, str) else json.dumps(payload, ensure_ascii=False)
    return f"data: {body}\n\n"


def _tool_response(call_id: str, name: str, args: dict) -> str:
    return (
        _sse({"choices": [{"delta": {"role": "assistant"}}]})
        + _sse({
            "choices": [{
                "delta": {
                    "tool_calls": [{
                        "index": 0,
                        "id": call_id,
                        "type": "function",
                        "function": {"name": name, "arguments": json.dumps(args)},
                    }]
                }
            }]
        })
        + _sse({"choices": [{"delta": {}, "finish_reason": "tool_calls"}]})
        + _sse({"choices": [], "usage": {"prompt_tokens": 30, "completion_tokens": 5}})
        + _sse("[DONE]")
    )


def _final(text: str) -> str:
    return (
        _sse({"choices": [{"delta": {"role": "assistant", "content": text}}]})
        + _sse({"choices": [{"delta": {}, "finish_reason": "stop"}]})
        + _sse({"choices": [], "usage": {"prompt_tokens": 30, "completion_tokens": 10}})
        + _sse("[DONE]")
    )


def decide(body: dict) -> str:
    tools = []
    for item in body.get("tools", []):
        if isinstance(item, dict) and isinstance(item.get("function"), dict):
            tools.append(str(item["function"].get("name", "")))
    REQUESTS.append({"tools": tools})
    tool_count = sum(1 for message in body.get("messages", []) if message.get("role") == "tool")
    if tool_count == 0:
        return _tool_response("call_policy", "workspace_apply_patch", {"patch": POLICY_PATCH})
    return _final("policy_denied_ok")


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def do_POST(self) -> None:  # noqa: N802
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

REQUIRED = (
    "host_present",
    "policy_loaded",
    "policy_valid",
    "policy_default_viewer",
    "policy_role_count",
    "policy_path",
    "session_present",
    "chat_present",
    "new_chat_uses_default_role",
    "llm_state_role",
    "llm_state_policy_loaded",
    "viewer_allows_read",
    "viewer_denies_write",
    "deny_beats_allow",
    "editor_allows_other_write",
    "admin_allows_write",
    "unknown_role_falls_back_to_default",
    "viewer_tool_list_has_read",
    "viewer_tool_list_hides_write",
    "admin_tool_list_has_write",
    "editor_tool_list_respects_deny",
    "editor_tool_list_has_other_write",
    "admin_has_more_tools",
    "llm_endpoint",
    "llm_configured",
    "llm_ask_ok",
    "llm_policy_done",
    "llm_policy_text",
    "llm_policy_no_file",
    "llm_policy_tool_closed",
    "viewer_call_denied",
    "viewer_call_no_file",
    "set_editor_ok",
    "set_editor_role",
    "editor_deny_call",
    "set_admin_ok",
    "admin_call_reaches_confirmation",
    "admin_no_confirmation_no_file",
    "invalid_role_rejected",
    "new_chat_ok",
    "new_chat_state_role",
    "new_chat_default_role",
    "chat_role_persists",
    "selected_chat_state_role",
    "default_role_hides_write_fast_path",
    "default_role_keeps_read_fast_path",
    "default_session_denied",
    "policy_file_writable",
    "invalid_policy_reload_not_ok",
    "invalid_policy_code",
    "invalid_policy_not_valid",
    "invalid_policy_fails_closed",
    "invalid_policy_blocks_read",
    "policy_restore_ok",
    "policy_restore_valid",
    "policy_restore_allows_read",
    "ui_reload_ok",
    "ui_reload_code",
    "workbench_role_select_present",
    "workbench_role_select_count",
    "workbench_role_viewer_item",
    "workbench_role_editor_item",
    "workbench_role_selected_active",
    "workbench_role_switch",
    "workbench_role_status_present",
)


def run(exe: Path, keep: bool, timeout: float) -> None:
    REQUESTS.clear()
    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    port = int(server.server_address[1])
    tmp = Path(tempfile.mkdtemp(prefix="g148-team-policy-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid"))
    log_path = tmp / "g148.log"
    try:
        cmd = [
            str(exe),
            "--editor",
            "--headless",
            "--path",
            str(project),
            "--agent-allow-danger",
            f"--g148-endpoint=http://127.0.0.1:{port}/v1/chat/completions",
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
            raise RuntimeError(f"editor exited {completed.returncode}\n{output[-6000:]}")
        if "G148_RESULT=PASS" not in output or "G148_FAILURES=0" not in output:
            raise RuntimeError(f"G148 probe did not pass\n{output[-10000:]}")
        if not REQUESTS:
            raise RuntimeError("mock model received no request")
        for index, request in enumerate(REQUESTS):
            tools = request.get("tools", [])
            if "workspace_apply_patch" in tools:
                raise RuntimeError(f"viewer request {index} leaked workspace_apply_patch: {tools}")
            if "scene_query" not in tools:
                raise RuntimeError(f"viewer request {index} lost scene_query: {tools}")
        for name in REQUIRED:
            if f"G148_PASS={name}" not in output:
                raise RuntimeError(f"missing G148_PASS={name}\n{output[-10000:]}")
        print(f"G148_LOG={log_path}")
        print(f"G148_REQUESTS={len(REQUESTS)} tools={REQUESTS[0]['tools']}")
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
        print(f"G148_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    try:
        run(args.exe, args.keep, args.timeout)
    except Exception as exc:  # noqa: BLE001
        print(f"G148_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    print("G148_RESULT=PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
