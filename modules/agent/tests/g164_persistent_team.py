#!/usr/bin/env python3
"""G164 acceptance driver: durable team history and work-mode restore.

Three editor launches share one temp project and one user:// directory:
1. switch to engine mode, run a child to completion;
2. verify mode + history after restart, then quit while a child is running;
3. verify the running record became "interrupted" and is visible in the UI.
"""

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
FIXTURE = ROOT / "tests" / "fixtures" / "g164-persistent-team"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
REQUESTS: list[dict] = []
USER_DIR_NAME = "g164_persistent_team_probe"

PHASE_REQUIRED = {
    1: [
        "host_present", "session_present", "chat_present", "mock_llm_configured",
        "phase1_switch_engine", "phase1_mode_engine", "phase1_spawn_ok",
        "phase1_spawn_count", "phase1_child_done", "phase1_history_count",
        "phase1_history_done", "phase1_history_role", "phase1_history_text",
        "phase1_summary_history",
    ],
    2: [
        "host_present", "session_present", "chat_present", "mock_llm_configured",
        "phase2_mode_restored", "phase2_preset_restored", "phase2_label_restored",
        "phase2_history_restored", "phase2_history_done", "phase2_history_text",
        "phase2_history_task", "phase2_summary_history", "phase2_ambient_history",
        "phase2_ambient_task", "phase2_ui_status", "phase2_ui_last_line",
        "phase2_ui_last_result",
        "phase2_ui_history_task", "phase2_ui_card_done", "phase2_auto_resume_off",
        "phase2_spawn_interrupt",
    ],
    3: [
        "host_present", "session_present", "chat_present", "mock_llm_configured",
        "phase3_mode_restored", "phase3_history_count", "phase3_newest_interrupted",
        "phase3_interrupted_count", "phase3_summary_interrupted", "phase3_ambient_history",
        "phase3_error_reason",
        "phase3_interrupted_task", "phase3_ui_status", "phase3_ui_last_line",
        "phase3_ui_last_result", "phase3_ui_interrupted",
        "phase3_ui_card_interrupted",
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
        payload = _final("g164_child_done").encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)

    def log_message(self, *args: object) -> None:
        pass


def _user_dir() -> Path:
    appdata = os.environ.get("APPDATA")
    if appdata:
        return Path(appdata) / "Godot" / "app_userdata" / USER_DIR_NAME
    return Path.home() / ".local" / "share" / "godot" / "app_userdata" / USER_DIR_NAME


def _run_phase(exe: Path, project: Path, phase: int, timeout: float, headful: bool,
               shot: Path | None) -> str:
    server = ThreadingHTTPServer(("127.0.0.1", 0), _Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    REQUESTS.clear()
    endpoint = f"http://127.0.0.1:{server.server_address[1]}/v1/chat/completions"
    log_path = project / f"g164-phase{phase}.log"
    try:
        cmd = [
            str(exe),
            "--editor",
            *([] if headful else ["--headless"]),
            "--path",
            str(project),
            "--agent-allow-danger",
            f"--g164-endpoint={endpoint}",
            f"--g164-phase={phase}",
        ]
        if shot is not None:
            cmd.append(f"--g164-shot-team={shot}")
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
        if "G164_RESULT=PASS" not in output or "G164_FAILURES=0" not in output:
            raise RuntimeError(f"phase {phase} probe did not pass\n{output[-20000:]}")
        missing = [name for name in PHASE_REQUIRED[phase] if f"G164_PASS={name}" not in output]
        if shot is not None and f"phase{phase}_shot_saved" not in output:
            missing.append(f"phase{phase}_shot_saved")
        if missing:
            raise RuntimeError(f"phase {phase} missing G164_PASS entries: {missing}\n{output[-20000:]}")
        print(f"G164_PHASE{phase}_CHECKS={len(PHASE_REQUIRED[phase])}")
        print(f"G164_PHASE{phase}_LOG={log_path}")
        return output
    finally:
        server.shutdown()
        server.server_close()
        thread.join(timeout=2)


def run(exe: Path, keep: bool, timeout: float, headful: bool = False,
        shot_team: Path | None = None, shot_interrupted: Path | None = None,
        evidence_dir: Path | None = None) -> None:
    tmp = Path(tempfile.mkdtemp(prefix="g164-team-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid", "*.import"))
    shutil.rmtree(_user_dir(), ignore_errors=True)
    try:
        _run_phase(exe, project, 1, timeout, headful, None)
        _run_phase(exe, project, 2, timeout, headful, shot_team)
        _run_phase(exe, project, 3, timeout, headful, shot_interrupted)
        for shot_path in (shot_team, shot_interrupted):
            if shot_path is not None and not shot_path.exists():
                raise RuntimeError(f"screenshot was not written: {shot_path}")
        if evidence_dir is not None:
            evidence_dir.mkdir(parents=True, exist_ok=True)
            for phase in (1, 2, 3):
                shutil.copy2(project / f"g164-phase{phase}.log", evidence_dir / f"phase{phase}.log")
        print(f"G164_TOTAL_CHECKS={sum(len(v) for v in PHASE_REQUIRED.values())}")
        if keep:
            print(f"G164_PROJECT={project}")
            print(f"G164_USER_DIR={_user_dir()}")
        else:
            shutil.rmtree(tmp, ignore_errors=True)
    except Exception:
        print(f"G164_TMP={tmp}")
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
    parser.add_argument("--shot-team", type=Path)
    parser.add_argument("--shot-interrupted", type=Path)
    parser.add_argument("--evidence-dir", type=Path)
    args = parser.parse_args()
    run(args.exe, args.keep, args.timeout, args.headful, args.shot_team, args.shot_interrupted, args.evidence_dir)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
