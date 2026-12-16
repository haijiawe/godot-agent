#!/usr/bin/env python3
"""G6 acceptance driver: the current single-surface Workbench shell.

The eight legacy TabContainer pages remain a hidden node contract, but the
user-facing shell has no visible tab bar: chat is the default surface, history
is a drawer, and the workbench is a context view over chat. This probe drives
the real composer through the slow mock SSE endpoint, then opens/closes the
history drawer and the workbench. Script/Problems/Diff/approval detail coverage
lives in G72/G166/G200/G201/G207/G211, which target the current surfaces.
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
FIXTURE = ROOT / "tests" / "fixtures" / "g6-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")


def _sse(payload: dict | str) -> str:
    body = payload if isinstance(payload, str) else json.dumps(payload, ensure_ascii=False)
    return f"data: {body}\n\n"


def _first_response() -> list[str]:
    return [
        _sse({"choices": [{"delta": {"role": "assistant", "content": "G6 streaming "}}]}),
        _sse(
            {
                "choices": [
                    {
                        "delta": {
                            "tool_calls": [
                                {
                                    "index": 0,
                                    "id": "call_g6",
                                    "type": "function",
                                    "function": {
                                        "name": "workspace_read",
                                        "arguments": json.dumps({"path": "project.godot"}),
                                    },
                                }
                            ]
                        }
                    }
                ]
            }
        ),
        _sse({"choices": [{"delta": {}, "finish_reason": "tool_calls"}]}),
        _sse({"choices": [], "usage": {"prompt_tokens": 50, "completion_tokens": 10}}),
        _sse("[DONE]"),
    ]


def _write_first_response() -> list[str]:
    return [
        _sse({"choices": [{"delta": {"role": "assistant", "content": "Writing g6_written.txt "}}]}),
        _sse(
            {
                "choices": [
                    {
                        "delta": {
                            "tool_calls": [
                                {
                                    "index": 0,
                                    "id": "call_g6_write",
                                    "type": "function",
                                    "function": {
                                        "name": "workspace_write",
                                        "arguments": json.dumps({
                                            "path": "g6_written.txt",
                                            "content": "G6 written file\n",
                                        }),
                                    },
                                }
                            ]
                        }
                    }
                ]
            }
        ),
        _sse({"choices": [{"delta": {}, "finish_reason": "tool_calls"}]}),
        _sse({"choices": [], "usage": {"prompt_tokens": 55, "completion_tokens": 12}}),
        _sse("[DONE]"),
    ]


def _write_keep_response() -> list[str]:
    return [
        _sse({"choices": [{"delta": {"role": "assistant", "content": "Applying staged write "}}]}),
        _sse(
            {
                "choices": [
                    {
                        "delta": {
                            "tool_calls": [
                                {
                                    "index": 0,
                                    "id": "call_g6_keep",
                                    "type": "function",
                                    "function": {
                                        "name": "changes_keep",
                                        "arguments": "{}",
                                    },
                                }
                            ]
                        }
                    }
                ]
            }
        ),
        _sse({"choices": [{"delta": {}, "finish_reason": "tool_calls"}]}),
        _sse({"choices": [], "usage": {"prompt_tokens": 65, "completion_tokens": 10}}),
        _sse("[DONE]"),
    ]


def _write_final_response() -> list[str]:
    return [
        _sse({"choices": [{"delta": {"role": "assistant", "content": "G6_WRITE_"}}]}),
        _sse({"choices": [{"delta": {"content": "OK"}}]}),
        _sse({"choices": [{"delta": {}, "finish_reason": "stop"}]}),
        _sse({"choices": [], "usage": {"prompt_tokens": 75, "completion_tokens": 5}}),
        _sse("[DONE]"),
    ]


def _script_write_response(saw_unsaved: bool) -> list[str]:
    body = (
        'extends Node\n\n'
        'var marker := "G6_SCENE"\n'
        'var g6_unsaved := "G6_UNSAVED_EDIT"\n'
        'var g6_agent := "G6_SCRIPT_AGENT_OK"\n'
        if saw_unsaved
        else 'extends Node\n\nvar marker := "G6_SCENE"\nvar g6_agent := "G6_SCRIPT_READ_MISS"\n'
    )
    return [
        _sse({"choices": [{"delta": {"role": "assistant", "content": "Writing g6_scene.gd "}}]}),
        _sse(
            {
                "choices": [
                    {
                        "delta": {
                            "tool_calls": [
                                {
                                    "index": 0,
                                    "id": "call_g6_script_write",
                                    "type": "function",
                                    "function": {
                                        "name": "workspace_write",
                                        "arguments": json.dumps(
                                            {
                                                "path": "res://g6_scene.gd",
                                                "content": body,
                                                "overwrite": True,
                                            }
                                        ),
                                    },
                                }
                            ]
                        }
                    }
                ]
            }
        ),
        _sse({"choices": [{"delta": {}, "finish_reason": "tool_calls"}]}),
        _sse({"choices": [], "usage": {"prompt_tokens": 65, "completion_tokens": 10}}),
        _sse("[DONE]"),
    ]


def _script_read_response() -> list[str]:
    return [
        _sse({"choices": [{"delta": {"role": "assistant", "content": "Reading g6_scene.gd "}}]}),
        _sse(
            {
                "choices": [
                    {
                        "delta": {
                            "tool_calls": [
                                {
                                    "index": 0,
                                    "id": "call_g6_script_read",
                                    "type": "function",
                                    "function": {
                                        "name": "workspace_read",
                                        "arguments": json.dumps({"path": "res://g6_scene.gd"}),
                                    },
                                }
                            ]
                        }
                    }
                ]
            }
        ),
        _sse({"choices": [{"delta": {}, "finish_reason": "tool_calls"}]}),
        _sse({"choices": [], "usage": {"prompt_tokens": 65, "completion_tokens": 10}}),
        _sse("[DONE]"),
    ]


def _auto_script_write_response() -> list[str]:
    body = 'extends Node\n\nvar marker := "G6_AUTO_OPEN"\n'
    return [
        _sse({"choices": [{"delta": {"role": "assistant", "content": "Writing g6_auto.gd "}}]}),
        _sse(
            {
                "choices": [
                    {
                        "delta": {
                            "tool_calls": [
                                {
                                    "index": 0,
                                    "id": "call_g6_auto_script_write",
                                    "type": "function",
                                    "function": {
                                        "name": "workspace_write",
                                        "arguments": json.dumps(
                                            {
                                                "path": "res://g6_auto.gd",
                                                "content": body,
                                                "overwrite": True,
                                            }
                                        ),
                                    },
                                }
                            ]
                        }
                    }
                ]
            }
        ),
        _sse({"choices": [{"delta": {}, "finish_reason": "tool_calls"}]}),
        _sse({"choices": [], "usage": {"prompt_tokens": 65, "completion_tokens": 10}}),
        _sse("[DONE]"),
    ]


def _auto_script_final_response() -> list[str]:
    return [
        _sse({"choices": [{"delta": {"role": "assistant", "content": "G6_AUTO_"}}]}),
        _sse({"choices": [{"delta": {"content": "DONE"}}]}),
        _sse({"choices": [{"delta": {}, "finish_reason": "stop"}]}),
        _sse({"choices": [], "usage": {"prompt_tokens": 75, "completion_tokens": 5}}),
        _sse("[DONE]"),
    ]


def _script_final_response() -> list[str]:
    return [
        _sse({"choices": [{"delta": {"role": "assistant", "content": "G6_SCRIPT_"}}]}),
        _sse({"choices": [{"delta": {"content": "DONE"}}]}),
        _sse({"choices": [{"delta": {}, "finish_reason": "stop"}]}),
        _sse({"choices": [], "usage": {"prompt_tokens": 75, "completion_tokens": 5}}),
        _sse("[DONE]"),
    ]


def _final_response() -> list[str]:
    return [
        _sse({"choices": [{"delta": {"role": "assistant", "content": "G6_CHAT_"}}]}),
        _sse({"choices": [{"delta": {"content": "OK"}}]}),
        _sse({"choices": [{"delta": {}, "finish_reason": "stop"}]}),
        _sse({"choices": [], "usage": {"prompt_tokens": 70, "completion_tokens": 5}}),
        _sse("[DONE]"),
    ]


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.0"

    def log_message(self, fmt: str, *args) -> None:  # noqa: A003 - base API
        pass

    def do_POST(self) -> None:  # noqa: N802 - base API
        length = int(self.headers.get("Content-Length", "0"))
        raw = self.rfile.read(length)
        try:
            body = json.loads(raw.decode("utf-8"))
        except json.JSONDecodeError:
            body = {}
        messages = body.get("messages", [])
        last_user_index = 0
        last_user_text = ""
        for index, message in enumerate(messages):
            if message.get("role") == "user":
                last_user_index = index
                last_user_text = str(message.get("content", ""))
        recent_tool_count = sum(
            1 for message in messages[last_user_index + 1:] if message.get("role") == "tool"
        )
        if "g6 write changes" in last_user_text:
            if recent_tool_count == 0:
                chunks = _write_first_response()
            elif recent_tool_count == 1:
                chunks = _write_keep_response()
            else:
                chunks = _write_final_response()
        elif "g6 auto script" in last_user_text:
            if recent_tool_count == 0:
                chunks = _auto_script_write_response()
            else:
                chunks = _auto_script_final_response()
        elif "g6 script write" in last_user_text:
            if recent_tool_count == 0:
                chunks = _script_read_response()
            elif recent_tool_count == 1:
                tool_text = " ".join(
                    str(message.get("content", ""))
                    for message in messages[last_user_index + 1 :]
                    if message.get("role") == "tool"
                )
                chunks = _script_write_response("G6_UNSAVED_EDIT" in tool_text)
            else:
                chunks = _script_final_response()
        else:
            tool_count = sum(1 for m in messages if m.get("role") == "tool")
            chunks = _first_response() if tool_count == 0 else _final_response()
        payload = "".join(chunks).encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Content-Length", str(len(payload)))
        self.send_header("Connection", "close")
        self.end_headers()
        for chunk in chunks:
            self.wfile.write(chunk.encode("utf-8"))
            self.wfile.flush()
            time.sleep(0.12)


def copy_project() -> tuple[Path, Path]:
    tmp = Path(tempfile.mkdtemp(prefix="g6-workbench-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project)
    return tmp, project


def run(exe: Path, keep: bool, timeout: float, headful: bool = False, shot: str = "") -> None:
    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    port = int(server.server_address[1])
    tmp, project = copy_project()
    log_path = tmp / "g6.log"
    try:
        cmd = [
            str(exe),
            "--editor",
            "--path",
            str(project),
            "--agent-allow-danger",
            f"--g6-endpoint=http://127.0.0.1:{port}/v1/chat/completions",
        ]
        if shot:
            cmd.append(f"--g6-shot={shot}")
        if not headful:
            cmd.insert(2, "--headless")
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
            raw = (exc.stdout or "") + "\n" + (exc.stderr or "")
            if isinstance(raw, bytes):
                raw = raw.decode("utf-8", "replace")
            log_path.write_text(raw, encoding="utf-8")
            progress = project / "g6_progress.txt"
            if progress.exists():
                log_path.write_text(raw + "\n--- probe progress ---\n" + progress.read_text(encoding="utf-8"), encoding="utf-8")
            raise RuntimeError(f"editor timed out after {timeout}s\n{raw[-5000:]}") from exc
        output = (completed.stdout or "") + "\n" + (completed.stderr or "")
        log_path.write_text(output, encoding="utf-8")
        if completed.returncode != 0:
            raise RuntimeError(f"editor exited {completed.returncode}\n{output[-5000:]}")
        if "G6_RESULT=PASS" not in output:
            raise RuntimeError(f"G6 probe did not pass\n{output[-6000:]}")
        if "G6_FAILURES=0" not in output:
            raise RuntimeError(f"G6 probe reported failures\n{output[-6000:]}")
        required = [
            "host_present",
            "tabs_present",
            "tabs_eight",
            "tabs_hidden",
            "chat_controls",
            "chat_shell",
            "history_controls",
            "workbench_controls",
            "session_title_real",
            "llm_configured",
            "chat_streamed",
            "chat_frames_not_blocked",
            "chat_live_text",
            "chat_done",
            "chat_one_tool",
            "chat_final_text",
            "chat_tool_row",
            "chat_card_view_output",
            "chat_write_done",
            "chat_write_kept",
            "chat_write_final_text",
            "chat_card_view_changes",
            "chat_card_view_changes_opens",
            "script_dirty_tab_ready",
            "script_agent_done",
            "script_write_keeps_unsaved_and_agent_edit",
            "script_write_updates_editor_buffer",
            "script_write_highlights_change",
            "script_write_no_external_modal",
            "script_auto_closed_before",
            "script_auto_agent_done",
            "script_auto_opened_in_editor",
            "script_auto_disk_written",
            "script_auto_no_external_modal",
            "script_format_uses_editor",
            "batch_script_write_uses_editor",
            "batch_script_move_uses_editor",
            "mixed_patch_script_direct_txt_staged",
            "history_drawer_open",
            "history_drawer_closed",
            "workbench_open",
            "workbench_badge",
            "workbench_clean_surface",
            "workbench_closed",
        ]
        for name in required:
            if f"G6_PASS={name}" not in output:
                raise RuntimeError(f"missing G6_PASS={name}\n{output[-6000:]}")
        print(f"G6_LOG={log_path}")
    finally:
        server.shutdown()
        server.server_close()
        if not keep:
            shutil.rmtree(tmp, ignore_errors=True)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--headful", action="store_true", help="run with a real editor window")
    parser.add_argument("--timeout", type=float, default=180.0)
    parser.add_argument("--shot", default="", help="save a headful screenshot after the dirty-script focus-in check")
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G6_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    try:
        run(args.exe, args.keep, args.timeout, args.headful, args.shot)
    except Exception as exc:  # noqa: BLE001 - driver reports the failure
        print(f"G6_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    print("G6_RESULT=PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
