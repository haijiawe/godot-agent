#!/usr/bin/env python3
"""G163 acceptance driver: Workbench work modes (game / engine / project)."""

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

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g163-work-modes"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
REQUESTS: list[dict] = []
USER_DIR_NAME = "g163_work_mode_probe"


def _user_dir() -> Path:
    appdata = os.environ.get("APPDATA")
    if appdata:
        return Path(appdata) / "Godot" / "app_userdata" / USER_DIR_NAME
    return Path.home() / ".local" / "share" / "godot" / "app_userdata" / USER_DIR_NAME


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


class _Handler(BaseHTTPRequestHandler):
    def do_POST(self) -> None:  # noqa: N802
        length = int(self.headers.get("Content-Length", "0"))
        body = json.loads(self.rfile.read(length) or b"{}")
        REQUESTS.append(body)
        payload = _final("g163_parent_done").encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)

    def log_message(self, *args: object) -> None:
        pass


REQUIRED = [
    "host_present",
    "session_present",
    "chat_present",
    "initial_mode_game",
    "initial_mode_label",
    "initial_mode_preset",
    "initial_default_role",
    "initial_policy_loaded",
    "initial_policy_valid",
    "game_prompt_chinese",
    "game_prompt_direction",
    "game_roster_ok",
    "game_roster_team",
    "game_roster_members",
    "game_roster_lead",
    "engine_switch_ok",
    "engine_mode_value",
    "engine_mode_label",
    "engine_mode_preset",
    "engine_role_count",
    "engine_prompt_chinese",
    "engine_prompt_direction",
    "engine_roster_ok",
    "engine_roster_team",
    "engine_roster_members",
    "engine_roster_lead",
    "engine_chat_role_reset",
    "engine_core_has_patch",
    "engine_core_has_build",
    "engine_core_hides_audio",
    "game_designer_has_batch",
    "game_designer_hides_build",
    "workbench_mode_badge_present",
    "workbench_mode_badge_engine",
    "workbench_mode_select_present",
    "workbench_mode_select_count",
    "workbench_mode_game_label",
    "workbench_mode_engine_label",
    "workbench_mode_project_label",
    "workbench_mode_ids_hidden",
    "workbench_roster_engine",
    "workbench_roster_engine_lead",
    "workbench_status_engine",
    "workbench_team_standby_lead",
    "workbench_engine_role_count",
    "project_switch_ok",
    "project_mode_value",
    "project_mode_label",
    "project_mode_preset",
    "project_roster_team",
    "workbench_mode_badge_project",
    "workbench_status_project",
    "workbench_settings_button",
    "workbench_dialog_mode_present",
    "workbench_settings_dialog_present",
    "workbench_settings_ok",
    "workbench_mode_save_applied",
    "mock_endpoint",
    "mock_llm_configured",
    "parent_ask_ok",
    "parent_ask_finished",
]


def run(exe: Path, keep: bool, timeout: float, headful: bool = False,
        shot: Path | None = None, shot_team: Path | None = None) -> None:
    tmp = Path(tempfile.mkdtemp(prefix="g163-modes-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid", "*.import"))
    server = ThreadingHTTPServer(("127.0.0.1", 0), _Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    REQUESTS.clear()
    shutil.rmtree(_user_dir(), ignore_errors=True)
    endpoint = f"http://127.0.0.1:{server.server_address[1]}/v1/chat/completions"
    try:
        cmd = [
            str(exe),
            "--editor",
            *( [] if headful else ["--headless"] ),
            "--path",
            str(project),
            "--agent-allow-danger",
            f"--g163-endpoint={endpoint}",
        ]
        if shot is not None:
            cmd.append(f"--g163-shot={shot}")
        if shot_team is not None:
            cmd.append(f"--g163-shot-team={shot_team}")
        log_path = tmp / "g163.log"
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
                raise RuntimeError(f"editor timed out after {timeout:.0f}s\n{partial[-20000:]}") from exc
        output = log_path.read_text(encoding="utf-8", errors="replace")
        if completed.returncode != 0:
            raise RuntimeError(f"editor exited {completed.returncode}\n{output[-16000:]}")
        if "G163_RESULT=PASS" not in output or "G163_FAILURES=0" not in output:
            raise RuntimeError(f"G163 probe did not pass\n{output[-20000:]}")
        missing = [name for name in REQUIRED if f"G163_PASS={name}" not in output]
        if shot is not None and "G163_PASS=workbench_shot_saved" not in output:
            missing.append("workbench_shot_saved")
        if shot_team is not None and "G163_PASS=workbench_team_shot_saved" not in output:
            missing.append("workbench_team_shot_saved")
        if missing:
            raise RuntimeError(f"missing G163_PASS entries: {missing}\n{output[-20000:]}")
        if len(REQUESTS) < 1:
            raise RuntimeError(f"mock LLM saw no request\n{output[-20000:]}")
        messages = REQUESTS[-1].get("messages", [])
        if not messages or messages[0].get("role") != "system":
            raise RuntimeError("parent request has no system message")
        prompt = str(messages[0].get("content", ""))
        if "当前工作模式：引擎开发" not in prompt:
            raise RuntimeError(f"engine mode missing from parent system prompt:\n{prompt[:2000]}")
        if "补丁" not in prompt:
            raise RuntimeError(f"engine mode direction missing from parent system prompt:\n{prompt[:2000]}")
        for shot_path in (shot, shot_team):
            if shot_path is not None and not shot_path.exists():
                raise RuntimeError(f"screenshot was not written: {shot_path}")
        print(f"G163_MOCK_REQUESTS={len(REQUESTS)}")
        print(f"G163_LOG={log_path}")
        print(f"G163_CHECKS={len(REQUIRED)}")
        if keep:
            print(f"G163_PROJECT={project}")
        else:
            shutil.rmtree(tmp, ignore_errors=True)
    except Exception:
        print(f"G163_TMP={tmp}")
        raise
    finally:
        server.shutdown()
        server.server_close()
        thread.join(timeout=2)
        shutil.rmtree(_user_dir(), ignore_errors=True)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=240.0)
    parser.add_argument("--headful", action="store_true")
    parser.add_argument("--shot", type=Path)
    parser.add_argument("--shot-team", type=Path)
    args = parser.parse_args()
    run(args.exe, args.keep, args.timeout, args.headful, args.shot, args.shot_team)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
