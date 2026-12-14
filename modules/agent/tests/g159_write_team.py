#!/usr/bin/env python3
"""G159 acceptance driver: bounded child writes with team-lead approval."""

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
FIXTURE = ROOT / "tests" / "fixtures" / "g159-write-team"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
REQUESTS: list[dict] = []
CALL_SEQ = 0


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


def _tool_response(call_id: str, name: str, args: dict) -> str:
    return (
        _sse({"choices": [{"delta": {"role": "assistant"}}]})
        + _sse(_tool_call(call_id, name, args))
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


def _last_tool_text(messages: list[dict]) -> str:
    text = ""
    for message in messages:
        if message.get("role") == "tool":
            text = str(message.get("content", ""))
    return text


def _write_file_op(path: str) -> dict:
    return {
        "path": path,
        "content": f"# mentions {MENTIONED_PATH} on purpose\nvalue = 1\n",
        "overwrite": True,
        "create_dirs": True,
    }


# G296: a real contract file names the project's own resources inside its body
# ("scene": "res://breakout/main.tscn"). The probe proves that a write_paths
# entry naming one file is enough to write that file even when its content
# mentions paths outside the scope.
MENTIONED_PATH = "res://forbidden/mention.txt"


def _write_op(path: str) -> dict:
    return {
        "operations": [
            {
                "action": "write",
                "to": path,
                "data_base64": "ZzE1OS1vaw==",
                "overwrite": True,
                "create_dirs": True,
            }
        ]
    }


class _Handler(BaseHTTPRequestHandler):
    def do_POST(self) -> None:  # noqa: N802
        global CALL_SEQ
        length = int(self.headers.get("Content-Length", "0"))
        body = json.loads(self.rfile.read(length) or b"{}")
        REQUESTS.append(body)
        messages = body.get("messages", [])
        prompt = _last_user(messages)
        has_tool_result = any(message.get("role") == "tool" for message in messages)
        tool_rounds = sum(1 for message in messages if message.get("role") == "tool")
        CALL_SEQ += 1

        if "G159_TEAM_BUDGET" in prompt:
            # A read-only member gets no step floor, so this one burns all 5 steps on
            # reads and can never produce a report. The harness must be able to tell
            # that ending apart from a finished task.
            payload = _tool_response(
                f"call_g159_budget_{CALL_SEQ}",
                "workspace_read",
                {"path": f"res://floor/f{min(tool_rounds + 1, 6)}.txt"},
            )
        elif "G159_TEAM_FLOOR" in prompt:
            # A member with a write grant but a tiny step budget: it needs six reads
            # plus a final report, i.e. more steps than the 5 the lead asked for.
            if tool_rounds < 6:
                payload = _tool_response(
                    f"call_g159_floor_{CALL_SEQ}", "workspace_read", {"path": f"res://floor/f{tool_rounds + 1}.txt"}
                )
            else:
                payload = _final("g159_floor_report")
        elif "G159_TEAM_FILE_ESCAPE" in prompt:
            # Scope grants one file; the member writes another one. The write
            # must still be denied, so the fix above cannot degrade into "any
            # path passes as long as some argument names a scoped file".
            payload = _final("g159_fileescape_report") if has_tool_result else _tool_response(
                f"call_g159_fileescape_{CALL_SEQ}", "workspace_write", _write_file_op("res://g159_out/other.txt")
            )
        elif "G159_TEAM_FILE_SCOPE" in prompt:
            if not has_tool_result:
                payload = _tool_response(
                    f"call_g159_filescope_{CALL_SEQ}", "workspace_write", _write_file_op("res://g159_out/only.txt")
                )
            elif "changes.keep" in _last_tool_text(messages):
                payload = _tool_response(f"call_g159_filescope_keep_{CALL_SEQ}", "changes_keep", {})
            else:
                payload = _final("g159_filescope_report")
        elif "G159_TEAM_HUMAN_REJECT" in prompt:
            payload = _final("g159_human_reject_report") if has_tool_result else _tool_response(
                f"call_g159_human_reject_{CALL_SEQ}", "workspace_batch", _write_op("res://g159_out/human_reject.txt")
            )
        elif "G159_TEAM_HUMAN" in prompt:
            payload = _final("g159_human_report") if has_tool_result else _tool_response(
                f"call_g159_human_{CALL_SEQ}", "workspace_batch", _write_op("res://g159_out/human.txt")
            )
        elif "G159_TEAM_WRITE" in prompt:
            payload = _final("g159_write_report") if has_tool_result else _tool_response(
                f"call_g159_write_{CALL_SEQ}", "workspace_batch", _write_op("res://g159_out/write.txt")
            )
        elif "G159_TEAM_REJECT" in prompt:
            payload = _final("g159_reject_report") if has_tool_result else _tool_response(
                f"call_g159_reject_{CALL_SEQ}", "workspace_batch", _write_op("res://g159_out/rejected.txt")
            )
        elif "G159_TEAM_SCOPE" in prompt:
            payload = _final("g159_scope_report") if has_tool_result else _tool_response(
                f"call_g159_scope_{CALL_SEQ}", "workspace_batch", _write_op("res://forbidden/scope.txt")
            )
        elif "G159_TEAM_READONLY" in prompt:
            payload = _final("g159_readonly_report") if has_tool_result else _tool_response(
                f"call_g159_readonly_{CALL_SEQ}", "workspace_batch", _write_op("res://g159_out/readonly.txt")
            )
        elif "G159_TEAM_TOOLSCOPE" in prompt:
            payload = _final("g159_toolscope_report") if has_tool_result else _tool_response(
                f"call_g159_toolscope_{CALL_SEQ}", "workspace_batch", _write_op("res://g159_out/toolscope.txt")
            )
        elif "G159_TEAM_TRAVERSE" in prompt:
            payload = _final("g159_traverse_report") if has_tool_result else _tool_response(
                f"call_g159_traverse_{CALL_SEQ}", "workspace_batch", _write_op("res://g159_out/../forbidden/traverse.txt")
            )
        else:
            payload = _final("g159_unknown")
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
    "policy_loaded",
    "policy_valid",
    "session_present",
    "chat_present",
    "set_orchestrator",
    "roster_ok",
    "roster_default_read_only_note",
    "roster_write_approval_note",
    "spawn_write_preview_ok",
    "spawn_write_preview_not_read_only",
    "spawn_write_preview_count",
    "write_scope_requires_write_true",
    "write_scope_invalid_params",
    "orchestrator_has_agent_team",
    "engine_core_has_write_tool",
    "mock_endpoint",
    "mock_llm_configured",
    "write_spawn_ok",
    "write_spawn_not_read_only",
    "write_spawn_write_count",
    "write_spawn_steps_floor",
    "write_spawn_steps_raised",
    "floor_spawn_ok",
    "floor_child_done",
    "floor_child_used_over_budget",
    "floor_child_max_steps",
    "floor_child_report",
    "budget_spawn_ok",
    "budget_child_done",
    "budget_child_steps",
    "budget_child_max_steps",
    "budget_child_flagged",
    "team_report_budget_member",
    "write_child_id",
    "write_child_reached_pending",
    "write_pending_present",
    "write_pending_tool",
    "write_pending_args_path",
    "write_not_applied_before_approval",
    "write_child_running_while_pending",
    "workbench_roster_pending_write",
    "workbench_status_pending_write",
    "workbench_card_pending_write",
    "approve_preview_ok",
    "approve_preview_child",
    "approve_write_ok",
    "approve_write_approved",
    "approve_write_actor",
    "write_child_done",
    "write_file_content",
    "write_child_report",
    "write_approved_count",
    "write_child_read_only_false",
    "human_spawn_ok",
    "human_pending_present",
    "human_bar_visible",
    "human_bar_text",
    "human_approve_button",
    "human_child_done",
    "human_file_content",
    "human_approved_count",
    "human_approval_actor",
    "human_reject_spawn_ok",
    "human_reject_pending",
    "human_reject_bar_visible",
    "human_reject_button",
    "human_reject_done",
    "human_reject_file_absent",
    "human_reject_count",
    "human_reject_actor",
    "reject_spawn_ok",
    "reject_pending_present",
    "reject_write_ok",
    "reject_write_not_approved",
    "reject_child_done",
    "reject_file_absent",
    "reject_child_report",
    "reject_count",
    "scope_spawn_ok",
    "scope_child_done",
    "scope_never_pending",
    "scope_child_report",
    "scope_file_absent",
    "readonly_spawn_ok",
    "readonly_child_done",
    "readonly_child_report",
    "readonly_scope_note",
    "readonly_prompt_scope_warning",
    "readonly_file_absent",
    "toolscope_spawn_ok",
    "toolscope_child_done",
    "toolscope_child_report",
    "toolscope_file_absent",
    "traverse_spawn_ok",
    "traverse_child_done",
    "traverse_never_pending",
    "traverse_child_report",
    "traverse_file_absent",
    "fileescape_spawn_ok",
    "fileescape_never_pending",
    "fileescape_child_done",
    "fileescape_file_absent",
    "fileescape_report",
    "filescope_spawn_ok",
    "filescope_pending_present",
    "filescope_pending_args_content",
    "filescope_child_done",
    "filescope_file_content",
    "filescope_report",
    "team_report_ok",
    "team_report_write_member",
    "team_report_rejected_member",
    "team_report_no_pending_write",
    "team_report_write_children",
    "team_never_becomes_chats",
    "workbench_team_status_after_write",
]


def run(
    exe: Path,
    keep: bool,
    timeout: float,
    headful: bool = False,
    shot_team: Path | None = None,
    shot_report: Path | None = None,
) -> None:
    tmp = Path(tempfile.mkdtemp(prefix="g159-team-"))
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
            "--path",
            str(project),
            "--agent-allow-danger",
            f"--g159-endpoint={endpoint}",
        ]
        if not headful:
            cmd.insert(2, "--headless")
        if shot_team is not None:
            shot_team.parent.mkdir(parents=True, exist_ok=True)
            cmd.append(f"--g159-shot-team={shot_team}")
        if shot_report is not None:
            shot_report.parent.mkdir(parents=True, exist_ok=True)
            cmd.append(f"--g159-shot-report={shot_report}")
        log_path = tmp / "g159.log"
        with log_path.open("w", encoding="utf-8", errors="replace") as log_file:
            try:
                completed = subprocess.run(
                    cmd,
                    cwd=project,
                    stdout=log_file,
                    stderr=subprocess.STDOUT,
                    timeout=timeout,
                )
            except subprocess.TimeoutExpired as exc:
                log_file.flush()
                partial = log_path.read_text(encoding="utf-8", errors="replace")
                raise RuntimeError(
                    f"editor timed out after {timeout:.0f}s\n{partial[-20000:]}"
                ) from exc
        output = log_path.read_text(encoding="utf-8", errors="replace")
        if completed.returncode != 0:
            raise RuntimeError(f"editor exited {completed.returncode}\n{output[-16000:]}")
        if "G159_RESULT=PASS" not in output or "G159_FAILURES=0" not in output:
            raise RuntimeError(f"G159 probe did not pass\n{output[-20000:]}")
        missing = [name for name in REQUIRED if f"G159_PASS={name}" not in output]
        if missing:
            raise RuntimeError(f"missing G159_PASS entries: {missing}\n{output[-20000:]}")
        if len(REQUESTS) < 10:
            raise RuntimeError(f"mock LLM saw only {len(REQUESTS)} requests\n{output[-20000:]}")
        print(f"G159_MOCK_REQUESTS={len(REQUESTS)}")
        print(f"G159_LOG={log_path}")
        print(f"G159_CHECKS={len(REQUIRED)}")
        if keep:
            print(f"G159_PROJECT={project}")
        else:
            shutil.rmtree(tmp, ignore_errors=True)
    except Exception:
        print(f"G159_TMP={tmp}")
        raise
    finally:
        server.shutdown()
        server.server_close()
        thread.join(timeout=2)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=240.0)
    parser.add_argument("--headful", action="store_true")
    parser.add_argument("--shot-team", type=Path)
    parser.add_argument("--shot-report", type=Path)
    args = parser.parse_args()
    run(args.exe, args.keep, args.timeout, args.headful, args.shot_team, args.shot_report)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
