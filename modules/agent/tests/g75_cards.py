#!/usr/bin/env python3
"""G75 acceptance: Workbench cards over the real LLM loop.

Phase A rejects a write through llm_approve(false), which must leave a rejected
tool card and an approval-history card without touching disk. Phase B runs the
G74 plan flow and checks message/tool/note/plan cards while ChatLog remains the
raw compatibility view.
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
FIXTURE = ROOT / "tests" / "fixtures" / "g75-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")

REJECT_PATCH = (
    "diff --git a/g75_rejected.txt b/g75_rejected.txt\n"
    "new file mode 100644\n"
    "--- /dev/null\n"
    "+++ b/g75_rejected.txt\n"
    "@@ -0,0 +1,1 @@\n"
    "+G75_REJECTED\n"
)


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


def _last_user(messages: list[dict]) -> str:
    for message in reversed(messages):
        if message.get("role") == "user":
            return str(message.get("content", ""))
    return ""


def decide(body: dict) -> str:
    messages = body.get("messages", [])
    prompt = _last_user(messages)
    tool_count = sum(1 for message in messages if message.get("role") == "tool")
    if "g75 approval" in prompt:
        if tool_count == 0:
            return _tool_call("call_reject", "workspace_apply_patch", {"patch": REJECT_PATCH})
        return _final("G75_APPROVAL_REJECTED")
    if "g75 plan" in prompt:
        if tool_count == 0:
            return _tool_call(
                "call_plan",
                "task_plan",
                {
                    "title": "G75 Cards Plan",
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
        return _final("G75_CARDS_OK")
    return _final("G75_UNEXPECTED")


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
    tmp = Path(tempfile.mkdtemp(prefix="g75-cards-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid"))
    log_path = tmp / "g75.log"
    try:
        cmd = [
            str(exe),
            "--editor",
            "--headless",
            "--path",
            str(project),
            "--agent-allow-danger",
            f"--g75-endpoint=http://127.0.0.1:{port}/v1/chat/completions",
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
        for marker in ("G75_RESULT=PASS", "G75_FAILURES=0"):
            if marker not in output:
                raise RuntimeError(f"missing {marker}\n{output[-6000:]}")
        for name in (
            "cards_box",
            "cards_scroll",
            "raw_toggle",
            "chat_log",
            "cards_api",
            "configured",
            "tier_write",
            "write_tool_visible",
            "approval_ask",
            "approval_waiting",
            "approval_pending_tool",
            "approval_pending_call",
            "pending_tool_card",
            "pending_tool_call_id",
            "approval_reject_call",
            "approval_done",
            "approval_history_one",
            "approval_history_rejected",
            "rejected_tool_card",
            "rejected_tool_chinese",
            "rejected_approval_card",
            "approval_card_args",
            "approval_card_hidden",
            "raw_log_approval",
            "raw_toggle_visible",
            "raw_toggle_hidden",
            "cards_visible_after_toggle",
            "plan_configured",
            "plan_ask",
            "plan_done",
            "plan_final",
            "message_card",
            "tool_card",
            "tool_card_name",
            "tool_card_call",
            "tool_card_args",
            "tool_card_chinese_summary",
            "plan_card",
            "plan_card_task",
            "note_card",
            "plan_card_ui",
            "cards_ui_count",
            "raw_log_plan",
        ):
            if f"G75_PASS={name}" not in output:
                raise RuntimeError(f"missing G75_PASS={name}\n{output[-6000:]}")
        print(f"G75_LOG={log_path}")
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
        print(f"G75_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    try:
        run(args.exe, args.keep, args.timeout)
    except Exception as exc:  # noqa: BLE001 - driver reports the failure
        print(f"G75_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    print("G75_RESULT=PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
