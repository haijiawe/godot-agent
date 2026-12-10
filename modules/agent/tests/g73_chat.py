#!/usr/bin/env python3
"""G73 acceptance driver: durable, switchable chat history.

Two editor processes run against the same project. The first creates two
conversations, sends one mock-model turn in each, and switches between them.
The second process must reopen the same store, restore both conversations and
render them in the native Workbench session selector.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g73-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")

PHASE_ONE = (
    "initial_list",
    "initial_has_chat",
    "persist_new_chat",
    "persist_chat_id",
    "persist_ask",
    "persist_done",
    "persist_title",
    "trace_rounds",
    "trace_status",
    "trace_tokens",
    "cost_priced",
    "cost_value",
    "approval_tier",
    "approval_ask",
    "approval_waiting",
    "approval_approve",
    "approval_remember_allow",
    "approval_record",
    "approval_record_preference",
    "approval_again_ask",
    "approval_again_done",
    "deny_new_chat",
    "deny_waiting",
    "deny_approve",
    "deny_remember",
    "deny_done",
    "deny_again_ask",
    "deny_again_done",
    "deny_again_rejected",
    "second_new_chat",
    "second_ask",
    "second_done",
    "parallel_a_new",
    "parallel_a_ask",
    "parallel_b_while_busy",
    "parallel_b_ask",
    "parallel_two_busy",
    "parallel_switch_a_busy",
    "parallel_switch_b_busy",
    "parallel_b_done",
    "parallel_a_done",
    "parallel_a_history",
    "parallel_b_history",
    "parallel_b_isolated",
    "batch_a_new",
    "batch_b_new",
    "batch_pending_two",
    "batch_approve_all",
    "batch_a_done",
    "batch_b_done",
    "batch_pending_cleared",
    "tray_tabs",
    "tray_controls",
    "tray_list_three",
    "tray_list_status",
    "tray_allow_selected",
    "tray_allow_done",
    "tray_allow_keeps_active",
    "tray_list_two",
    "tray_reject_selected",
    "tray_reject_done",
    "tray_reject_keeps_active",
    "tray_open_selected",
    "tray_open_switch",
    "tray_open_tab",
    "tray_open_approval_row",
    "tray_open_approval_done",
    "chat_approve_waiting",
    "chat_approve_background",
    "chat_approve_done",
    "chat_approve_keeps_active",
    "chat_cancel_streaming",
    "chat_cancel_background",
    "chat_cancel_stopped",
    "chat_cancel_keeps_active",
    "switch_persist",
    "switch_persist_history",
    "switch_persist_approval",
    "switch_second",
    "switch_second_history",
    "chat_count",
    "store_file",
    "rename_persist",
    "temp_new_chat",
    "delete_persist",
    "delete_keeps_others",
)
PHASE_TWO = (
    "restored_list",
    "restored_count",
    "restored_persist_id",
    "restored_second_id",
    "restored_rename_title",
    "restored_deleted_absent",
    "restored_switch_persist",
    "restored_persist_history",
    "restored_persist_approval",
    "restored_persist_preferences",
    "restored_switch_second",
    "restored_second_history",
    "ui_sessions",
    "ui_persist_title",
    "ui_second_title",
)


def _sse(payload: dict | str) -> str:
    body = payload if isinstance(payload, str) else json.dumps(payload, ensure_ascii=False)
    return f"data: {body}\n\n"


def _final(text: str) -> str:
    return (
        _sse({"choices": [{"delta": {"role": "assistant", "content": text}}]})
        + _sse({"choices": [{"delta": {}, "finish_reason": "stop"}]})
        + _sse({"choices": [], "usage": {"prompt_tokens": 20, "completion_tokens": 5}})
        + _sse("[DONE]")
    )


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
        + _sse({"choices": [], "usage": {"prompt_tokens": 20, "completion_tokens": 5}})
        + _sse("[DONE]")
    )


APPROVAL_PATCH = (
    "diff --git a/g73_approval.txt b/g73_approval.txt\n"
    "new file mode 100644\n"
    "--- /dev/null\n"
    "+++ b/g73_approval.txt\n"
    "@@ -0,0 +1,1 @@\n"
    "+G73_APPROVAL\n"
)

BATCH_A_PATCH = (
    "diff --git a/g73_batch_a.txt b/g73_batch_a.txt\n"
    "new file mode 100644\n"
    "--- /dev/null\n"
    "+++ b/g73_batch_a.txt\n"
    "@@ -0,0 +1,1 @@\n"
    "+G73_BATCH_A\n"
)

BATCH_B_PATCH = (
    "diff --git a/g73_batch_b.txt b/g73_batch_b.txt\n"
    "new file mode 100644\n"
    "--- /dev/null\n"
    "+++ b/g73_batch_b.txt\n"
    "@@ -0,0 +1,1 @@\n"
    "+G73_BATCH_B\n"
)

SOLO_PATCH = (
    "diff --git a/g73_solo.txt b/g73_solo.txt\n"
    "new file mode 100644\n"
    "--- /dev/null\n"
    "+++ b/g73_solo.txt\n"
    "@@ -0,0 +1,1 @@\n"
    "+G73_SOLO\n"
)

TRAY_ALLOW_PATCH = (
    "diff --git a/g73_tray_allow.txt b/g73_tray_allow.txt\n"
    "new file mode 100644\n"
    "--- /dev/null\n"
    "+++ b/g73_tray_allow.txt\n"
    "@@ -0,0 +1,1 @@\n"
    "+G73_TRAY_ALLOW\n"
)

TRAY_REJECT_PATCH = (
    "diff --git a/g73_tray_reject.txt b/g73_tray_reject.txt\n"
    "new file mode 100644\n"
    "--- /dev/null\n"
    "+++ b/g73_tray_reject.txt\n"
    "@@ -0,0 +1,1 @@\n"
    "+G73_TRAY_REJECT\n"
)

TRAY_OPEN_PATCH = (
    "diff --git a/g73_tray_open.txt b/g73_tray_open.txt\n"
    "new file mode 100644\n"
    "--- /dev/null\n"
    "+++ b/g73_tray_open.txt\n"
    "@@ -0,0 +1,1 @@\n"
    "+G73_TRAY_OPEN\n"
)


def decide(body: dict) -> str:
    last_user = ""
    tool_count = 0
    for message in body.get("messages", []):
        if message.get("role") == "user":
            last_user = str(message.get("content", ""))
            tool_count = 0
        elif message.get("role") == "tool" and last_user:
            tool_count += 1
    if "persist me" in last_user:
        return _final("persist_ok")
    if "approval persist" in last_user:
        if tool_count == 0:
            return _tool_call("call_g73_approval", "workspace_apply_patch", {"patch": APPROVAL_PATCH})
        return _final("approval_ok")
    if "approval again" in last_user:
        if tool_count == 0:
            return _tool_call("call_g73_approval_again", "workspace_apply_patch", {"patch": APPROVAL_PATCH})
        return _final("approval_again_ok")
    if "batch A" in last_user:
        if tool_count == 0:
            return _tool_call("call_g73_batch_a", "workspace_apply_patch", {"patch": BATCH_A_PATCH})
        return _final("batch_a_ok")
    if "batch B" in last_user:
        if tool_count == 0:
            return _tool_call("call_g73_batch_b", "workspace_apply_patch", {"patch": BATCH_B_PATCH})
        return _final("batch_b_ok")
    if "solo approval" in last_user:
        if tool_count == 0:
            return _tool_call("call_g73_solo", "workspace_apply_patch", {"patch": SOLO_PATCH})
        return _final("solo_ok")
    if "tray allow" in last_user:
        if tool_count == 0:
            return _tool_call("call_g73_tray_allow", "workspace_apply_patch", {"patch": TRAY_ALLOW_PATCH})
        return _final("tray_allow_ok")
    if "tray reject" in last_user:
        if tool_count == 0:
            return _tool_call("call_g73_tray_reject", "workspace_apply_patch", {"patch": TRAY_REJECT_PATCH})
        return _final("tray_reject_ok")
    if "tray open" in last_user:
        if tool_count == 0:
            return _tool_call("call_g73_tray_open", "workspace_apply_patch", {"patch": TRAY_OPEN_PATCH})
        return _final("tray_open_ok")
    if "deny me" in last_user or "deny again" in last_user:
        if tool_count == 0:
            return _tool_call("call_g73_deny", "workspace_apply_patch", {"patch": APPROVAL_PATCH})
        return _final("deny_ok")
    if "slow chat" in last_user:
        return _final("slow_ok")
    if "second chat" in last_user:
        return _final("second_ok")
    return _final("noop")


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def do_POST(self) -> None:  # noqa: N802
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
        if "slow chat" in last_user:
            # Keep the request in flight so a second chat can run in parallel.
            time.sleep(0.8)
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


def run_phase(exe: Path, project: Path, endpoint: str, phase: str, log_path: Path, timeout: float) -> str:
    env = os.environ.copy()
    env["G73_PHASE"] = phase
    cmd = [
        str(exe),
        "--editor",
        "--headless",
        "--path",
        str(project),
        f"--g73-endpoint={endpoint}",
    ]
    completed = subprocess.run(
        cmd,
        cwd=project,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=timeout,
        env=env,
    )
    output = (completed.stdout or "") + "\n" + (completed.stderr or "")
    log_path.write_text(output, encoding="utf-8")
    if completed.returncode != 0:
        raise RuntimeError(f"editor phase {phase} exited {completed.returncode}\n{output[-6000:]}")
    if "G73_RESULT=PASS" not in output or "G73_FAILURES=0" not in output:
        raise RuntimeError(f"G73 phase {phase} did not pass\n{output[-9000:]}")
    expected = PHASE_ONE if phase == "one" else PHASE_TWO
    for name in expected:
        if f"G73_PASS={name}" not in output:
            raise RuntimeError(f"phase {phase} missing G73_PASS={name}\n{output[-9000:]}")
    return output


def run(exe: Path, keep: bool, timeout: float) -> None:
    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    port = int(server.server_address[1])
    endpoint = f"http://127.0.0.1:{port}/v1/chat/completions"
    tmp = Path(tempfile.mkdtemp(prefix="g73-chat-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid"))
    try:
        first_log = tmp / "g73-phase-one.log"
        second_log = tmp / "g73-phase-two.log"
        run_phase(exe, project, endpoint, "one", first_log, timeout)
        run_phase(exe, project, endpoint, "two", second_log, timeout)
        print(f"G73_LOG_PHASE_ONE={first_log}")
        print(f"G73_LOG_PHASE_TWO={second_log}")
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
        print(f"G73_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    try:
        run(args.exe, args.keep, args.timeout)
    except Exception as exc:  # noqa: BLE001
        print(f"G73_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    print("G73_RESULT=PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
