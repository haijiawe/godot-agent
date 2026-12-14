#!/usr/bin/env python3
"""G408 schedule acceptance driver.

One fixture project, one editor run:

  registry   the RFC 5545 subset and the on-disk registry are asserted against a
             table of hand-computed UTC instants, so a failure means the walk
             disagrees with the calendar rather than with the clock of the
             machine running the suite.
  delivery   a due task opens a real turn against a mock provider; the tick
             reports one delivery, the occurrence is recorded, and the prompt
             shows up in the request the mock received.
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

FIXTURE = Path(__file__).resolve().parent / "fixtures" / "g408-schedule"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
REQUESTS: list[str] = []


def _sse(payload: dict | str) -> str:
    body = payload if isinstance(payload, str) else json.dumps(payload, ensure_ascii=False)
    return f"data: {body}\n\n"


def _reply(text: str) -> str:
    return (
        _sse({"choices": [{"delta": {"role": "assistant", "content": text}}]})
        + _sse({"choices": [{"delta": {}, "finish_reason": "stop"}]})
        + _sse({"choices": [], "usage": {"prompt_tokens": 60, "completion_tokens": 8}})
        + _sse("[DONE]")
    )


class _Handler(BaseHTTPRequestHandler):
    def do_POST(self) -> None:  # noqa: N802
        length = int(self.headers.get("Content-Length", "0"))
        REQUESTS.append(self.rfile.read(length).decode("utf-8", "replace"))
        data = _reply("g408_delivered_turn").encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream; charset=utf-8")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def log_message(self, fmt: str, *args) -> None:  # noqa: A003
        return


def _run(exe: Path, project: Path, log_path: Path, endpoint: str, timeout: float) -> str:
    cmd = [
        str(exe),
        "--editor",
        "--headless",
        "--path",
        str(project),
        "--agent-full",
        f"--g408-endpoint={endpoint}",
    ]
    with log_path.open("w", encoding="utf-8", errors="replace") as log_file:
        try:
            completed = subprocess.run(cmd, cwd=project, stdout=log_file, stderr=subprocess.STDOUT, timeout=timeout)
        except subprocess.TimeoutExpired as exc:
            partial = log_path.read_text(encoding="utf-8", errors="replace")
            raise RuntimeError(f"probe timed out after {timeout:.0f}s\n{partial[-20000:]}") from exc
    output = log_path.read_text(encoding="utf-8", errors="replace")
    if completed.returncode != 0:
        raise RuntimeError(f"probe exited {completed.returncode}\n{output[-20000:]}")
    if "G408_RESULT=PASS" not in output or "G408_FAILURES=0" not in output:
        raise RuntimeError(f"probe did not pass\n{output[-20000:]}")
    return output


def run(exe: Path, keep: bool, timeout: float) -> int:
    tmp = Path(tempfile.mkdtemp(prefix="g408-schedule-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid", "*.import"))
    server = ThreadingHTTPServer(("127.0.0.1", 0), _Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    REQUESTS.clear()
    endpoint = f"http://127.0.0.1:{server.server_address[1]}/v1/chat/completions"
    try:
        output = _run(exe, project, tmp / "g408.log", endpoint, timeout)
        passes = output.count("G408_PASS=")
        print(f"G408_CHECKS={passes}")
        # The delivery half is only real if the prompt reached the provider: the
        # probe can see its own transcript, the runner can see the request.
        delivered = [body for body in REQUESTS if "G408_DELIVER" in body]
        if len(delivered) != 1:
            raise RuntimeError(
                f"expected exactly one delivery request carrying the prompt, saw {len(delivered)} of {len(REQUESTS)}"
            )
        print("G408_PASS=prompt_reached_the_provider")
        print(f"G408_MOCK_REQUESTS={len(REQUESTS)}")
        print(f"G408_LOG={tmp / 'g408.log'}")
        if keep:
            print(f"G408_PROJECT={project}")
        else:
            shutil.rmtree(tmp, ignore_errors=True)
    except Exception:
        print(f"G408_TMP={tmp}")
        raise
    finally:
        server.shutdown()
        server.server_close()
        thread.join(timeout=2)
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="G408 schedule probe")
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=300.0)
    args = parser.parse_args()
    return run(args.exe, args.keep, args.timeout)


if __name__ == "__main__":
    raise SystemExit(main())