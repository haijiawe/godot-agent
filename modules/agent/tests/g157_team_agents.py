#!/usr/bin/env python3
"""G157 acceptance driver: parent orchestrator + read-only member team + Chinese Workbench."""

from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import tempfile
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

from harness import user_dir

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g157-team"
USER_DIR_NAME = "g157_team_agents_probe"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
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


def _last_user(messages: list[dict]) -> str:
    text = ""
    for message in messages:
        if message.get("role") == "user":
            text = str(message.get("content", ""))
    return text


class _Handler(BaseHTTPRequestHandler):
    def do_POST(self) -> None:  # noqa: N802
        length = int(self.headers.get("Content-Length", "0"))
        body = json.loads(self.rfile.read(length) or b"{}")
        REQUESTS.append(body)
        prompt = _last_user(body.get("messages", []))
        if "G157_TEAM_EC" in prompt:
            text = "engine_core_report"
        elif "G157_TEAM_RENDER" in prompt:
            text = "renderer_report"
        else:
            text = "team_ok"
        payload = _final(text).encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)

    def log_message(self, *args: object) -> None:
        pass

REQUIRED = [
    "host_present",
    "policy_loaded",
    "policy_valid",
    "policy_preset",
    "policy_chinese_labels",
    "session_present",
    "chat_present",
    "set_orchestrator",
    "orchestrator_has_agent_team",
    "viewer_hides_agent_team",
    "roster_ok",
    "roster_team_name",
    "roster_lead_role",
    "roster_member_count",
    "roster_member_labels",
    "roster_read_only_note",
    "team_tool_roster",
    "team_tool_member_count",
    "team_tool_spawn_preview_count",
    "team_tool_spawn_preview_read_only",
    "team_tool_spawn_preview_roles",
    "team_tool_cancel_preview",
    "team_spawn_rejects_five",
    "team_spawn_five_code",
    "team_spawn_rejects_admin",
    "team_spawn_no_model_fails",
    "team_spawn_no_model_no_started",
    "team_spawn_no_model_no_running",
    "mock_endpoint",
    "mock_llm_configured",
    "team_spawn_mock_ok",
    "team_spawn_mock_started",
    "team_spawn_mock_members_done",
    "team_spawn_mock_reports",
    "team_never_becomes_chats",
    "team_report_ok",
    "team_report_member_count",
    "team_report_contains_member_reports",
    "team_tool_report",
    "workbench_brand_chinese",
    "workbench_tabs_removed",
        "workbench_phase_chinese",
    "workbench_roster_team",
    "workbench_roster_lead_chinese",
    "workbench_roster_cards",
    "workbench_roster_live_status",
    "workbench_report_button",
    "workbench_report_rendered",
    "workbench_report_member_text",
    "workbench_role_select_present",
    "workbench_role_ids_hidden",
    "workbench_role_labels_chinese",
    "work_mode_prompt_locale",
    "role_standard_locale",
]


def run(exe: Path, keep: bool, timeout: float) -> None:
    tmp = Path(tempfile.mkdtemp(prefix="g157-team-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid", "*.import"))
    shutil.rmtree(user_dir(USER_DIR_NAME), ignore_errors=True)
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
            f"--g157-endpoint={endpoint}",
        ]
        log_path = tmp / "g157.log"
        appdata = tmp / "appdata"
        appdata.mkdir(parents=True, exist_ok=True)
        child_env = dict(os.environ)
        child_env["APPDATA"] = str(appdata)
        with log_path.open("w", encoding="utf-8", errors="replace") as log_file:
            try:
                completed = subprocess.run(
                    cmd,
                    cwd=project,
                    stdout=log_file,
                    stderr=subprocess.STDOUT,
                    timeout=timeout,
                    env=child_env,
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
        if "G157_RESULT=PASS" not in output or "G157_FAILURES=0" not in output:
            raise RuntimeError(f"G157 probe did not pass\n{output[-20000:]}")
        missing = [name for name in REQUIRED if f"G157_PASS={name}" not in output]
        if missing:
            raise RuntimeError(f"missing G157_PASS entries: {missing}\n{output[-20000:]}")
        if len(REQUESTS) < 2:
            raise RuntimeError(f"mock LLM saw only {len(REQUESTS)} requests\n{output[-20000:]}")
        print(f"G157_MOCK_REQUESTS={len(REQUESTS)}")
        print(f"G157_LOG={log_path}")
        print(f"G157_CHECKS={len(REQUIRED)}")
        if keep:
            print(f"G157_PROJECT={project}")
        else:
            shutil.rmtree(tmp, ignore_errors=True)
    except Exception:
        print(f"G157_TMP={tmp}")
        raise
    finally:
        server.shutdown()
        server.server_close()
        thread.join(timeout=2)
        shutil.rmtree(user_dir(USER_DIR_NAME), ignore_errors=True)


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
