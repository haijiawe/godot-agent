#!/usr/bin/env python3
"""G407 goal acceptance driver.

Two phases against one fixture project:

  main    a goal is started, a real turn runs against a mock provider, and the
          loop is expected to open the next round on its own until the turn
          budget is spent; the goal rows are then asserted in the journal.
  resume  the editor is restarted with nothing configured and no turn running,
          so whatever `goal.status` reports was folded from the log on disk.
"""

from __future__ import annotations

import argparse
import json
import shutil
import subprocess
import tempfile
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

FIXTURE = Path(__file__).resolve().parent / "fixtures" / "g407-goal"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
REQUESTS: list[dict] = []


def _sse(payload: dict | str) -> str:
    body = payload if isinstance(payload, str) else json.dumps(payload, ensure_ascii=False)
    return f"data: {body}\n\n"


def _final(text: str) -> str:
    return (
        _sse({"choices": [{"delta": {"role": "assistant", "content": text}}]})
        + _sse({"choices": [{"delta": {}, "finish_reason": "stop"}]})
        + _sse({"choices": [], "usage": {"prompt_tokens": 80, "completion_tokens": 12}})
        + _sse("[DONE]")
    )


class _Handler(BaseHTTPRequestHandler):
    def do_POST(self) -> None:  # noqa: N802
        length = int(self.headers.get("Content-Length", "0"))
        body = json.loads(self.rfile.read(length) or b"{}")
        REQUESTS.append(body)
        payload = _final(f"g407_round_{len(REQUESTS)}")
        data = payload.encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream; charset=utf-8")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def log_message(self, fmt: str, *args) -> None:  # noqa: A003
        return


def _run_phase(
    exe: Path,
    project: Path,
    log_path: Path,
    endpoint: str,
    phase: str,
    timeout: float,
    expected: str,
) -> str:
    cmd = [
        str(exe),
        "--editor",
        "--headless",
        "--path",
        str(project),
        "--agent-full",
        f"--g407-endpoint={endpoint}",
        f"--g407-phase={phase}",
    ]
    with log_path.open("w", encoding="utf-8", errors="replace") as log_file:
        try:
            completed = subprocess.run(cmd, cwd=project, stdout=log_file, stderr=subprocess.STDOUT, timeout=timeout)
        except subprocess.TimeoutExpired as exc:
            log_file.flush()
            partial = log_path.read_text(encoding="utf-8", errors="replace")
            raise RuntimeError(f"{phase} phase timed out after {timeout:.0f}s\n{partial[-20000:]}") from exc
    output = log_path.read_text(encoding="utf-8", errors="replace")
    if completed.returncode != 0:
        raise RuntimeError(f"{phase} phase exited {completed.returncode}\n{output[-20000:]}")
    if "G407_RESULT=PASS" not in output or "G407_FAILURES=0" not in output:
        raise RuntimeError(f"{phase} probe did not pass\n{output[-20000:]}")
    return output


def run(exe: Path, keep: bool, timeout: float) -> int:
    tmp = Path(tempfile.mkdtemp(prefix="g407-goal-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid", "*.import"))
    (project / "project.godot").write_text(
        (project / "project.godot").read_text(encoding="utf-8"), encoding="utf-8"
    )
    server = ThreadingHTTPServer(("127.0.0.1", 0), _Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    REQUESTS.clear()
    endpoint = f"http://127.0.0.1:{server.server_address[1]}/v1/chat/completions"
    try:
        main_output = _run_phase(exe, project, tmp / "g407-main.log", endpoint, "main", timeout, "main")
        requests = len(REQUESTS)
        if requests != 3:
            raise RuntimeError(f"expected 3 model requests (one per budgeted turn), saw {requests}\n{main_output[-12000:]}")
        print(f"G407_MOCK_REQUESTS={requests}")
        # The same project, a fresh process: the goal must come back from disk.
        _run_phase(exe, project, tmp / "g407-resume.log", endpoint, "resume", timeout, "resume")
        print("G407_PHASES=main,resume")
        print(f"G407_LOG={tmp / 'g407-main.log'}")
        if keep:
            print(f"G407_PROJECT={project}")
        else:
            shutil.rmtree(tmp, ignore_errors=True)
    except Exception:
        print(f"G407_TMP={tmp}")
        raise
    finally:
        server.shutdown()
        server.server_close()
        thread.join(timeout=2)
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="G407 goal probe")
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=240.0)
    args = parser.parse_args()
    return run(args.exe, args.keep, args.timeout)


if __name__ == "__main__":
    raise SystemExit(main())