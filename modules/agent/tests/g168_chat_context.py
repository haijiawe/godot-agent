#!/usr/bin/env python3
"""G168 acceptance driver: real conversation context on the team page.

Starts a tiny SSE mock model, copies the G168 fixture, drives the real
Workbench input/button, then checks the cross-page context bar and takes
both docked and large-window screenshots. Standard library only.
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
EVIDENCE_ROOT = Path(os.environ.get("AGENT_EVIDENCE_DIR", str(ROOT.parents[2] / "agent-evidence")))
FIXTURE = ROOT / "tests" / "fixtures" / "g168-chat-context"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")


def _sse(payload: dict | str) -> str:
    body = payload if isinstance(payload, str) else json.dumps(payload, ensure_ascii=False)
    return f"data: {body}\n\n"


def _chunks() -> list[str]:
    return [
        _sse({"choices": [{"delta": {"role": "assistant", "content": "我先读玩家控制器和移动脚本。\n"}}]}),
        _sse({
            "choices": [
                {
                    "delta": {
                        "content": "结论：玩家控制器在 _physics_process 里每帧 new 一个节点，导致卡顿；把节点缓存到成员变量即可。"
                    }
                }
            ]
        }),
        _sse({"choices": [{"delta": {}, "finish_reason": "stop"}]}),
        _sse({"choices": [], "usage": {"prompt_tokens": 80, "completion_tokens": 40}}),
        _sse("[DONE]"),
    ]


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.0"

    def log_message(self, fmt: str, *args) -> None:  # noqa: A003 - base API
        pass

    def do_POST(self) -> None:  # noqa: N802 - base API
        length = int(self.headers.get("Content-Length", "0"))
        self.rfile.read(length)
        chunks = _chunks()
        payload = "".join(chunks).encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Content-Length", str(len(payload)))
        self.send_header("Connection", "close")
        self.end_headers()
        for chunk in chunks:
            self.wfile.write(chunk.encode("utf-8"))
            self.wfile.flush()
            time.sleep(0.08)


def copy_project() -> tuple[Path, Path]:
    tmp = Path(tempfile.mkdtemp(prefix="g168-chat-context-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project)
    # A fresh editor layout/user dir per run: the test asserts the dock stays in
    # the editor's right column and never opens a floating window.
    project_file = project / "project.godot"
    text = project_file.read_text(encoding="utf-8")
    text = text.replace(
        'config/custom_user_dir_name="g168_chat_context_probe"',
        f'config/custom_user_dir_name="g168_chat_context_probe_{tmp.name}"',
    )
    project_file.write_text(text, encoding="utf-8")
    return tmp, project


def run(exe: Path, timeout: float, headful: bool, evidence_dir: Path) -> int:
    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    port = int(server.server_address[1])
    tmp, project = copy_project()
    log_path = tmp / "g168.log"
    evidence_dir.mkdir(parents=True, exist_ok=True)
    shot_team = evidence_dir / "workbench-team-context.png"
    try:
        cmd = [
            str(exe),
            "--editor",
            "--path",
            str(project),
            f"--g168-endpoint=http://127.0.0.1:{port}/v1/chat/completions",
            f"--g168-shot-team={shot_team.as_posix()}",
        ]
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
            output = (exc.stdout or "") + (exc.stderr or "")
            log_path.write_text(output, encoding="utf-8")
            print(f"G168_TIMEOUT after {timeout}s")
            print(output[-4000:])
            return 2
        output = (completed.stdout or "") + (completed.stderr or "")
        log_path.write_text(output, encoding="utf-8")
        (evidence_dir / "chat-context.log").write_text(output, encoding="utf-8")
        print(f"G168_EXIT={completed.returncode}")
        for line in output.splitlines():
            if line.startswith("G168_"):
                print(line)
        if completed.returncode != 0 or "G168_RESULT=PASS" not in output:
            print(output[-4000:])
            return 1
        return 0
    finally:
        server.shutdown()
        shutil.rmtree(tmp, ignore_errors=True)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--timeout", type=float, default=300.0)
    parser.add_argument("--headful", action="store_true")
    parser.add_argument("--evidence-dir", type=Path, default=EVIDENCE_ROOT / "g168")
    args = parser.parse_args()
    return run(args.exe, args.timeout, args.headful, args.evidence_dir.resolve())


if __name__ == "__main__":
    sys.exit(main())
