#!/usr/bin/env python3
"""G72 acceptance driver: human approval around a write tool.

The mock model asks for workspace_apply_patch. The engine must pause in
waiting_approval without touching disk, execute only after llm_approve(true),
and continue with a rejection tool message after llm_approve(false).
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
FIXTURE = ROOT / "tests" / "fixtures" / "g72-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")

APPROVE_PATCH = (
    "diff --git a/g72_approved.txt b/g72_approved.txt\n"
    "new file mode 100644\n"
    "--- /dev/null\n"
    "+++ b/g72_approved.txt\n"
    "@@ -0,0 +1,1 @@\n"
    "+G72_APPROVED\n"
)
REJECT_PATCH = (
    "diff --git a/g72_rejected.txt b/g72_rejected.txt\n"
    "new file mode 100644\n"
    "--- /dev/null\n"
    "+++ b/g72_rejected.txt\n"
    "@@ -0,0 +1,1 @@\n"
    "+G72_REJECTED\n"
)
CANCEL_PATCH = (
    "diff --git a/g72_cancelled.txt b/g72_cancelled.txt\n"
    "new file mode 100644\n"
    "--- /dev/null\n"
    "+++ b/g72_cancelled.txt\n"
    "@@ -0,0 +1,1 @@\n"
    "+G72_CANCELLED\n"
)
EXPIRE_PATCH = (
    "diff --git a/g72_expired.txt b/g72_expired.txt\n"
    "new file mode 100644\n"
    "--- /dev/null\n"
    "+++ b/g72_expired.txt\n"
    "@@ -0,0 +1,1 @@\n"
    "+G72_EXPIRED\n"
)
UI_APPROVE_PATCH = (
    "diff --git a/g72_ui_approved.txt b/g72_ui_approved.txt\n"
    "new file mode 100644\n"
    "--- /dev/null\n"
    "+++ b/g72_ui_approved.txt\n"
    "@@ -0,0 +1,1 @@\n"
    "+G72_UI_APPROVED\n"
)
UI_REJECT_PATCH = (
    "diff --git a/g72_ui_rejected.txt b/g72_ui_rejected.txt\n"
    "new file mode 100644\n"
    "--- /dev/null\n"
    "+++ b/g72_ui_rejected.txt\n"
    "@@ -0,0 +1,1 @@\n"
    "+G72_UI_REJECTED\n"
)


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


def _final(text: str) -> str:
    return (
        _sse({"choices": [{"delta": {"role": "assistant", "content": text}}]})
        + _sse({"choices": [{"delta": {}, "finish_reason": "stop"}]})
        + _sse({"choices": [], "usage": {"prompt_tokens": 30, "completion_tokens": 10}})
        + _sse("[DONE]")
    )


def _tool_response(call_id: str, name: str, args: dict) -> str:
    return (
        _sse({"choices": [{"delta": {"role": "assistant"}}]})
        + _sse(_tool_call(call_id, name, args))
        + _sse({"choices": [{"delta": {}, "finish_reason": "tool_calls"}]})
        + _sse({"choices": [], "usage": {"prompt_tokens": 30, "completion_tokens": 5}})
        + _sse("[DONE]")
    )


def decide(body: dict) -> str:
    messages = body.get("messages", [])
    last_user = ""
    for message in messages:
        if message.get("role") == "user":
            last_user = str(message.get("content", ""))
    tool_count = sum(1 for message in messages if message.get("role") == "tool")
    prompt = last_user.lower()

    if "ui approve write" in prompt:
        if tool_count == 0:
            return _tool_response("call_ui_approve", "workspace_apply_patch", {"patch": UI_APPROVE_PATCH})
        return _final("ui_approved_ok")
    if "ui reject write" in prompt:
        if tool_count == 0:
            return _tool_response("call_ui_reject", "workspace_apply_patch", {"patch": UI_REJECT_PATCH})
        return _final("ui_rejected_ok")
    if "approve write" in prompt:
        if tool_count == 0:
            return _tool_response("call_approve", "workspace_apply_patch", {"patch": APPROVE_PATCH})
        return _final("approved_ok")
    if "reject write" in prompt:
        if tool_count == 0:
            return _tool_response("call_reject", "workspace_apply_patch", {"patch": REJECT_PATCH})
        return _final("rejected_ok")
    if "cancel write" in prompt:
        if tool_count == 0:
            return _tool_response("call_cancel", "workspace_apply_patch", {"patch": CANCEL_PATCH})
        return _final("cancelled_ok")
    if "expire write" in prompt:
        if tool_count == 0:
            return _tool_response("call_expire", "workspace_apply_patch", {"patch": EXPIRE_PATCH})
        return _final("expired_ok")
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


def run(exe: Path, keep: bool, timeout: float, shot: Path | None = None) -> None:
    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    port = int(server.server_address[1])
    tmp = Path(tempfile.mkdtemp(prefix="g72-approval-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid"))
    log_path = tmp / "g72.log"
    try:
        cmd = [
            str(exe),
            "--editor",
            "--path",
            str(project),
            "--agent-allow-danger",
            f"--g72-endpoint=http://127.0.0.1:{port}/v1/chat/completions",
        ]
        if shot is None:
            cmd.insert(2, "--headless")
        else:
            shot.parent.mkdir(parents=True, exist_ok=True)
            cmd.append(f"--g72-shot={shot.resolve()}")
        try:
            completed = subprocess.run(
                cmd,
                cwd=project,
                capture_output=True,
                text=True,
                encoding="utf-8",
                errors="replace",
                timeout=timeout,
            )
        except subprocess.TimeoutExpired as exc:
            partial = exc.stdout or ""
            if isinstance(partial, bytes):
                partial = partial.decode("utf-8", "replace")
            log_path.write_text(partial, encoding="utf-8")
            raise RuntimeError(f"editor timed out\n{partial[-6000:]}")
        output = (completed.stdout or "") + "\n" + (completed.stderr or "")
        log_path.write_text(output, encoding="utf-8")
        if completed.returncode != 0:
            raise RuntimeError(f"editor exited {completed.returncode}\n{output[-5000:]}")
        if "G72_RESULT=PASS" not in output or "G72_FAILURES=0" not in output:
            raise RuntimeError(f"G72 probe did not pass\n{output[-8000:]}")
        for name in (
            "tier_read_only",
            "read_only_hides_patch",
            "tier_write",
            "write_shows_patch",
            "approve_waiting",
            "approve_pending_tool",
            "approve_no_write_before",
            "approve_done",
            "approve_file_content",
            "approve_editor_undo_available",
            "approve_editor_undo_named",
            "approve_editor_undo_removed",
            "approve_editor_redo_restored",
            "reject_waiting",
            "reject_no_write_before",
            "reject_done",
            "reject_no_file",
            "reject_text",
            "cancel_waiting",
            "cancel_no_write_before",
            "cancel_reported",
            "cancel_idle",
            "cancel_no_file",
            "cancel_tool_closed",
            "expire_config",
            "expire_config_state",
            "expire_waiting",
            "expire_pending_tool",
            "expire_pending_timeout",
            "expire_inbox_timeout",
            "expire_no_write_before",
            "expire_done",
            "expire_no_file",
            "expire_text",
            "expire_count",
            "expire_error",
            "expire_tool_closed",
            "expire_history",
            "expire_card",
            "expire_late_approve",
            "expire_late_no_file",
        ):
            if f"G72_PASS={name}" not in output:
                raise RuntimeError(f"missing G72_PASS={name}\n{output[-8000:]}")
        if shot is not None:
            if "G72_PASS=approval_shot_saved" not in output:
                raise RuntimeError(f"missing G72_PASS=approval_shot_saved\n{output[-8000:]}")
            if not shot.exists():
                raise RuntimeError(f"approval screenshot was not written: {shot}")
        print(f"G72_LOG={log_path}")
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
    parser.add_argument("--shot", type=Path)
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G72_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    try:
        run(args.exe, args.keep, args.timeout, args.shot)
    except Exception as exc:  # noqa: BLE001
        print(f"G72_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    print("G72_RESULT=PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
