#!/usr/bin/env python3
"""G165 acceptance driver: durable team task queue, idle auto pickup and restart resume.

Two editor launches share one temp project and one user:// directory:
1. enqueue six tasks with a slow mock LLM: four run, two queue, then the idle
   slots pick up the last two; quit while those two are still running;
2. restart, verify the two running records were re-queued/resumed, all six
   finish, and the Chinese Workbench queue/history UI is visible.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g165-team-queue"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
REQUESTS: list[dict] = []
USER_DIR_NAME = "g165_team_queue_probe"
MOCK_DELAY_SEC = 1.2

PHASE_REQUIRED = {
    1: [
        "host_present", "session_present", "chat_present", "mock_llm_configured",
        "phase1_switch_engine", "phase1_mode_engine", "phase1_active_chat", "phase1_enqueue_ok",
        "phase1_enqueue_count", "phase1_started_four", "phase1_queued_two",
        "phase1_running_four", "phase1_auto_resume_on", "phase1_roster_queue",
        "phase1_summary_running", "phase1_summary_queued", "phase1_queue_status",
        "phase1_queue_task", "phase1_queue_fresh", "phase1_ui_auto_resume",
        "phase1_ui_queued", "phase1_auto_pickup", "phase1_pickup_done_four",
        "phase1_pickup_running_two", "phase1_pickup_queue_empty", "phase1_history_six",
    ],
    2: [
        "host_present", "session_present", "chat_present", "mock_llm_configured",
        "phase2_mode_restored", "phase2_active_chat", "phase2_auto_resume_default", "phase2_two_resumed",
        "phase2_resume_count_once", "phase2_resume_task", "phase2_summary_resumed",
        "phase2_ambient_queue_seen", "phase2_auto_resume_enable", "phase2_all_six_done",
        "phase2_summary_done_six", "phase2_summary_queue_empty",
        "phase2_summary_resumed_final", "phase2_summary_history_six",
        "phase2_history_six", "phase2_queue_empty", "phase2_history_all_done",
        "phase2_history_resumed_two", "phase2_ambient_history_six",
        "phase2_ui_history", "phase2_ui_last_line", "phase2_ui_history_tasks",
        "phase2_ui_card_done", "phase2_ui_auto_resume",
    ],
}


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
        time.sleep(MOCK_DELAY_SEC)
        payload = _final("g165_child_done").encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        try:
            self.wfile.write(payload)
        except (ConnectionAbortedError, ConnectionResetError, BrokenPipeError):
            # Phase 1 intentionally quits while two children still have requests
            # in flight; those sockets close without reading the mock response.
            pass

    def log_message(self, *args: object) -> None:
        pass


def _user_dir() -> Path:
    # project.godot sets use_custom_user_dir=true, so Godot places user://
    # directly under the platform data directory as custom_user_dir_name.
    # Do not add "Godot/app_userdata": deleting that path leaves stale
    # ChatStore/team task state across test runs.
    appdata = os.environ.get("APPDATA")
    if appdata:
        return Path(appdata) / USER_DIR_NAME
    xdg = os.environ.get("XDG_DATA_HOME")
    base = Path(xdg) if xdg else Path.home() / ".local" / "share"
    return base / USER_DIR_NAME


def _run_phase(exe: Path, project: Path, phase: int, timeout: float, headful: bool,
               shot: Path | None) -> str:
    server = ThreadingHTTPServer(("127.0.0.1", 0), _Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    REQUESTS.clear()
    endpoint = f"http://127.0.0.1:{server.server_address[1]}/v1/chat/completions"
    log_path = project / f"g165-phase{phase}.log"
    try:
        cmd = [
            str(exe),
            "--editor",
            *([] if headful else ["--headless"]),
            "--path",
            str(project),
            "--agent-allow-danger",
            f"--g165-endpoint={endpoint}",
            f"--g165-phase={phase}",
        ]
        if shot is not None:
            cmd.append(f"--g165-shot-{('queue' if phase == 1 else 'resume')}={shot.resolve()}")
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
                partial = log_path.read_text(encoding="utf-8", errors="replace")
                raise RuntimeError(
                    f"phase {phase} editor timed out after {timeout:.0f}s\n{partial[-20000:]}"
                ) from exc
        output = log_path.read_text(encoding="utf-8", errors="replace")
        if completed.returncode != 0:
            raise RuntimeError(f"phase {phase} editor exited {completed.returncode}\n{output[-16000:]}")
        if "G165_RESULT=PASS" not in output or "G165_FAILURES=0" not in output:
            raise RuntimeError(f"phase {phase} probe did not pass\n{output[-20000:]}")
        missing = [name for name in PHASE_REQUIRED[phase] if f"G165_PASS={name}" not in output]
        if shot is not None and f"phase{phase}_shot_saved" not in output:
            missing.append(f"phase{phase}_shot_saved")
        if missing:
            raise RuntimeError(f"phase {phase} missing G165_PASS entries: {missing}\n{output[-20000:]}")
        print(f"G165_PHASE{phase}_CHECKS={len(PHASE_REQUIRED[phase])}")
        print(f"G165_PHASE{phase}_REQUESTS={len(REQUESTS)}")
        print(f"G165_PHASE{phase}_LOG={log_path}")
        return output
    finally:
        server.shutdown()
        server.server_close()
        thread.join(timeout=2)


def run(exe: Path, keep: bool, timeout: float, headful: bool = False,
        shot_queue: Path | None = None, shot_resume: Path | None = None,
        evidence_dir: Path | None = None) -> None:
    tmp = Path(tempfile.mkdtemp(prefix="g165-team-queue-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid", "*.import"))
    shutil.rmtree(_user_dir(), ignore_errors=True)
    try:
        _run_phase(exe, project, 1, timeout, headful, shot_queue if headful else None)
        _run_phase(exe, project, 2, timeout, headful, shot_resume if headful else None)
        for shot_path in (shot_queue, shot_resume):
            if headful and shot_path is not None and not shot_path.exists():
                raise RuntimeError(f"screenshot was not written: {shot_path}")
        if evidence_dir is not None:
            evidence_dir.mkdir(parents=True, exist_ok=True)
            for phase in (1, 2):
                shutil.copy2(project / f"g165-phase{phase}.log", evidence_dir / f"phase{phase}.log")
        print(f"G165_TOTAL_CHECKS={sum(len(v) for v in PHASE_REQUIRED.values())}")
        if keep:
            print(f"G165_PROJECT={project}")
            print(f"G165_USER_DIR={_user_dir()}")
        else:
            shutil.rmtree(tmp, ignore_errors=True)
    except Exception:
        print(f"G165_TMP={tmp}")
        raise
    finally:
        if not keep:
            shutil.rmtree(_user_dir(), ignore_errors=True)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=180.0)
    parser.add_argument("--headful", action="store_true")
    parser.add_argument("--shot-queue", type=Path)
    parser.add_argument("--shot-resume", type=Path)
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    run(args.exe, args.keep, args.timeout, args.headful, args.shot_queue, args.shot_resume, args.evidence_dir)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
