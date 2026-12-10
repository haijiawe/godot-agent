#!/usr/bin/env python3
"""G99 acceptance: screenshots become LLM image content blocks.

A real windowed editor runs the G99 probe. A local mock OpenAI endpoint drives
four phases:

1. two screenshots in one tool round, without `include_image` in the tool
   arguments: the engine must opt the screenshot into image mode and send both
   images in the next request;
2. `vision_mode=never`: a screenshot must not attach an image;
3. `max_images_per_step=1` with two screenshots: only one image may be sent and
   the other must be counted as dropped;
4. `max_images_per_turn=1` with two screenshots in separate tool rounds: the
   first is sent, the second is dropped by the turn budget.

The probe checks AgentHost state and files on disk, not the model's self-report.
This requires a real window because headless has no screenshot output.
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
FIXTURE = ROOT / "tests" / "fixtures" / "g99-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")

IMAGE_SEEN = 0
MAX_IMAGES_SEEN = 0
PNG_DATA_URL = True
TOOL_SEEN = 0
REQUESTS = 0
PHASES_SEEN: set[str] = set()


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


def _tool_calls_response(calls: list[tuple[str, str, dict]]) -> str:
    tool_calls = []
    for index, (call_id, name, args) in enumerate(calls):
        tool_calls.append(
            {
                "index": index,
                "id": call_id,
                "type": "function",
                "function": {"name": name, "arguments": json.dumps(args)},
            }
        )
    return (
        _sse({"choices": [{"delta": {"role": "assistant", "tool_calls": tool_calls}}]})
        + _sse({"choices": [{"delta": {}, "finish_reason": "tool_calls"}]})
        + _sse({"choices": [], "usage": {"prompt_tokens": 100, "completion_tokens": 10}})
        + _sse("[DONE]")
    )


def _image_parts(messages: list) -> list[dict]:
    parts: list[dict] = []
    for message in messages:
        if not isinstance(message, dict) or message.get("role") != "user":
            continue
        content = message.get("content")
        if not isinstance(content, list):
            continue
        for part in content:
            if isinstance(part, dict) and part.get("type") == "image_url":
                parts.append(part)
    return parts


def _image_ok(part: dict) -> bool:
    image_url = part.get("image_url", {})
    url = image_url.get("url", "") if isinstance(image_url, dict) else ""
    return isinstance(url, str) and url.startswith("data:image/png;base64,") and len(url) > 256


def _has_marker(messages: list, marker: str) -> bool:
    for message in messages:
        if not isinstance(message, dict) or message.get("role") != "user":
            continue
        content = message.get("content")
        if isinstance(content, str) and marker in content:
            return True
        if isinstance(content, list):
            for part in content:
                if isinstance(part, dict) and part.get("type") == "text" and marker in part.get("text", ""):
                    return True
    return False


def _record_images(images: list[dict]) -> None:
    global IMAGE_SEEN, MAX_IMAGES_SEEN, PNG_DATA_URL
    IMAGE_SEEN = len(images)
    MAX_IMAGES_SEEN = max(MAX_IMAGES_SEEN, len(images))
    if images and not all(_image_ok(part) for part in images):
        PNG_DATA_URL = False


def _shot(call_id: str, name: str) -> tuple[str, str, dict]:
    return (
        call_id,
        "editor_view",
        {
            "action": "screenshot",
            "space": "3d",
            "view": "current",
            "save_to": f"user://agent/shots/{name}",
            "max_width": 640,
        },
    )


def decide(body: dict) -> str:
    global TOOL_SEEN
    messages = body.get("messages", [])
    images = _image_parts(messages)
    _record_images(images)
    TOOL_SEEN = sum(1 for message in messages if isinstance(message, dict) and message.get("role") == "tool")

    if _has_marker(messages, "G99_PHASE_NEVER"):
        PHASES_SEEN.add("never")
        if TOOL_SEEN == 0:
            return _tool_calls_response([_shot("call_never", "g99-never.png")])
        if not images:
            return _final("vision_ok_never")
        return _final("vision_bad_never")

    if _has_marker(messages, "G99_PHASE_TURN"):
        PHASES_SEEN.add("turn")
        if TOOL_SEEN == 0:
            return _tool_calls_response([_shot("call_turn_a", "g99-turn-a.png")])
        if TOOL_SEEN == 1:
            return _tool_calls_response([_shot("call_turn_b", "g99-turn-b.png")])
        if not images:
            return _final("vision_ok_turn")
        return _final("vision_bad_turn")

    if _has_marker(messages, "G99_PHASE_BUDGET"):
        PHASES_SEEN.add("budget")
        if TOOL_SEEN == 0:
            return _tool_calls_response(
                [
                    _shot("call_budget_a", "g99-budget-a.png"),
                    _shot("call_budget_b", "g99-budget-b.png"),
                ]
            )
        if len(images) == 1 and _image_ok(images[0]):
            return _final("vision_ok_budget")
        return _final("vision_bad_budget")

    PHASES_SEEN.add("multi")
    if TOOL_SEEN == 0:
        return _tool_calls_response(
            [
                _shot("call_multi_a", "g99-multi-a.png"),
                _shot("call_multi_b", "g99-multi-b.png"),
            ]
        )
    if len(images) == 2 and all(_image_ok(part) for part in images):
        return _final("vision_ok_multi")
    if images:
        return _final("vision_bad_multi")
    return _final("vision_missing_multi")


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def do_POST(self) -> None:  # noqa: N802 - BaseHTTPRequestHandler API
        global REQUESTS
        REQUESTS += 1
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


def _kill_tree(proc: subprocess.Popen) -> None:
    if proc.poll() is not None:
        return
    subprocess.run(["taskkill", "/PID", str(proc.pid), "/T", "/F"], capture_output=True, check=False)


def run(exe: Path, keep: bool, timeout: float) -> None:
    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    port = int(server.server_address[1])
    tmp = Path(tempfile.mkdtemp(prefix="g99-vision-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid"))
    log_path = tmp / "g99.log"
    log = log_path.open("w", encoding="utf-8")
    proc: subprocess.Popen | None = None
    try:
        cmd = [
            str(exe),
            "--editor",
            "--path",
            str(project),
            "--agent-write",
            f"--g99-endpoint=http://127.0.0.1:{port}/v1/chat/completions",
        ]
        proc = subprocess.Popen(
            cmd,
            cwd=project,
            stdout=log,
            stderr=subprocess.STDOUT,
            text=True,
            encoding="utf-8",
            errors="replace",
        )
        try:
            code = proc.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            _kill_tree(proc)
            raise RuntimeError(f"editor timed out after {timeout:.0f}s") from None
        log.flush()
        output = log_path.read_text(encoding="utf-8", errors="replace")
        if code != 0:
            raise RuntimeError(f"editor exited {code}\n{output[-6000:]}")
        if "G99_RESULT=PASS" not in output or "G99_FAILURES=0" not in output:
            raise RuntimeError(f"probe did not pass\n{output[-6000:]}")
        if MAX_IMAGES_SEEN < 2:
            raise RuntimeError(f"mock endpoint never saw two image_url blocks (max={MAX_IMAGES_SEEN})")
        if not PNG_DATA_URL:
            raise RuntimeError("at least one image_url was not a PNG data URL")
        if PHASES_SEEN != {"multi", "never", "budget", "turn"}:
            raise RuntimeError(f"mock endpoint missed phases: {sorted(PHASES_SEEN)}")
        if REQUESTS < 9:
            raise RuntimeError(f"expected at least nine requests, got {REQUESTS}")
        print(f"G99_LOG={log_path}")
        print(
            f"G99_REQUESTS={REQUESTS} MAX_IMAGES={MAX_IMAGES_SEEN} "
            f"PHASES={','.join(sorted(PHASES_SEEN))} PNG_DATA_URL=yes"
        )
    finally:
        if proc is not None:
            _kill_tree(proc)
        log.close()
        server.shutdown()
        server.server_close()
        if keep:
            print(f"G99_PROJECT={project}")
        else:
            shutil.rmtree(tmp, ignore_errors=True)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=240.0)
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G99_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    try:
        run(args.exe, args.keep, args.timeout)
    except Exception as exc:  # noqa: BLE001 - driver reports the failure
        print(f"G99_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    print("G99_RESULT=PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
