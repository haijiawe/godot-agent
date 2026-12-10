#!/usr/bin/env python3
"""G149 acceptance driver: multi-role sessions and union/deny policy."""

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
FIXTURE = ROOT / "tests" / "fixtures" / "g149-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")

POLICY_PATCH = (
    "diff --git a/g149_policy.txt b/g149_policy.txt\n"
    "new file mode 100644\n"
    "--- /dev/null\n"
    "+++ b/g149_policy.txt\n"
    "@@ -0,0 +1,1 @@\n"
    "+G149_POLICY\n"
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
        return _tool_response("call_union", "workspace_apply_patch", {"patch": POLICY_PATCH})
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
    "policy_role_count",
    "session_present",
    "union_allows_read",
    "union_allows_editor_write",
    "union_deny_beats_allow",
    "union_two_roles_can_unlock",
    "unknown_role_ignored",
    "unknown_role_keeps_deny",
    "empty_roles_fall_back_to_default_read",
    "empty_roles_fall_back_to_default_write",
    "union_tool_list_has_read",
    "union_tool_list_has_editor_write",
    "union_tool_list_respects_deny",
    "admin_union_tool_list_has_patch",
    "admin_union_has_more_tools",
    "new_chat_ok",
    "new_chat_default_roles",
    "new_chat_legacy_role",
    "empty_roles_rejected",
    "unknown_role_rejected",
    "non_string_role_rejected",
    "too_many_roles_rejected",
    "set_union_ok",
    "set_union_dedup_order",
    "chat_meta_has_roles",
    "chat_team_roles_size",
    "chat_team_role_is_first",
    "llm_state_team_roles",
    "llm_state_legacy_role",
    "reorder_roles_ok",
    "reorder_first_role",
    "roles_persist_across_select",
    "set_role_resets_to_single",
    "union_call_denied",
    "deny_response_has_roles",
    "union_call_no_file",
    "admin_union_reaches_confirmation",
    "llm_endpoint",
    "llm_configured",
    "llm_ask_ok",
    "llm_union_done",
    "llm_union_text",
    "llm_union_no_file",
    "llm_union_tool_closed",
    "workbench_role_select_present",
    "workbench_roles_menu_present",
    "workbench_role_status_present",
    "workbench_role_select_count",
    "workbench_role_select_default",
    "workbench_roles_menu_count",
    "workbench_roles_menu_viewer",
    "workbench_roles_menu_editor",
    "workbench_roles_menu_checks_active",
    "workbench_menu_add_role",
    "workbench_status_union",
    "workbench_menu_shows_count",
    "workbench_menu_editor_checked",
    "workbench_menu_remove_role",
    "workbench_keep_last_checked",
    "workbench_keep_last_role",
    "workbench_keep_last_status",
    "workbench_single_select_resets",
    "workbench_single_select_size",
    "policy_file_writable",
    "invalid_policy_reload_not_ok",
    "workbench_roles_menu_disabled_on_invalid",
    "workbench_status_fail_closed",
    "policy_restore_ok",
    "workbench_roles_menu_reenabled",
)


def run(exe: Path, keep: bool, timeout: float) -> None:
    REQUESTS.clear()
    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    port = int(server.server_address[1])
    tmp = Path(tempfile.mkdtemp(prefix="g149-multi-role-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid"))
    log_path = tmp / "g149.log"
    try:
        cmd = [
            str(exe),
            "--editor",
            "--headless",
            "--path",
            str(project),
            "--agent-allow-danger",
            f"--g149-endpoint=http://127.0.0.1:{port}/v1/chat/completions",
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
        if "G149_RESULT=PASS" not in output or "G149_FAILURES=0" not in output:
            raise RuntimeError(f"G149 probe did not pass\n{output[-12000:]}")
        if not REQUESTS:
            raise RuntimeError("mock model received no request")
        tools = REQUESTS[0].get("tools", [])
        if "workspace_apply_patch" in tools:
            raise RuntimeError(f"union tool list leaked workspace_apply_patch: {tools}")
        if "scene_query" not in tools:
            raise RuntimeError(f"union tool list lost scene_query: {tools}")
        if "workspace_batch" not in tools:
            raise RuntimeError(f"union tool list lost workspace_batch: {tools}")
        for name in REQUIRED:
            if f"G149_PASS={name}" not in output:
                raise RuntimeError(f"missing G149_PASS={name}\n{output[-12000:]}")
        print(f"G149_LOG={log_path}")
        print(f"G149_REQUESTS={len(REQUESTS)} tools={tools}")
    finally:
        server.shutdown()
        server.server_close()
        if not keep:
            shutil.rmtree(tmp, ignore_errors=True)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=240.0)
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G149_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    try:
        run(args.exe, args.keep, args.timeout)
    except Exception as exc:  # noqa: BLE001
        print(f"G149_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    print("G149_RESULT=PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
