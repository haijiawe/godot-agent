#!/usr/bin/env python3
"""G294: a truncated model turn must not end the session.

Found in the G294 art re-run: `auto/deepseek-v4.1-flash` spent all 16384 output
tokens on hidden reasoning after `agent.team` answered "unsupported", produced
no text and no tool call, and the loop recorded `done:length` with an empty
assistant message. The task ended after 2 steps with nothing written.

The fake provider below reproduces that exactly (finish_reason=length, empty
content) and then recovers, so the assertions are about the loop, not a model:

1. a `length` turn is retried with a short Chinese nudge, not treated as an answer
2. the nudge goes out as a user message (providers reject empty assistant turns)
3. after the retry budget the session ends with a readable notice, not silence
"""

from __future__ import annotations

import argparse
import json
import shutil
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402


class FakeProvider:
    """OpenAI-compatible SSE endpoint with a scripted finish_reason sequence."""

    def __init__(self, script: list[str]) -> None:
        self.script = list(script)
        self.requests: list[dict] = []
        self._index = 0
        self._lock = threading.Lock()
        provider = self

        class Handler(BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.1"

            def log_message(self, *args):  # quiet
                pass

            def do_POST(self):
                length = int(self.headers.get("Content-Length", "0"))
                body = self.rfile.read(length)
                try:
                    payload = json.loads(body)
                except json.JSONDecodeError:
                    payload = {}
                with provider._lock:
                    provider.requests.append(payload)
                    index = provider._index
                    provider._index += 1
                finish = provider.script[index] if index < len(provider.script) else "stop"
                if finish == "length":
                    events = [
                        {"choices": [{"index": 0, "delta": {"role": "assistant", "content": ""}}]},
                        {"choices": [{"index": 0, "delta": {}, "finish_reason": "length"}],
                         "usage": {"prompt_tokens": 10, "completion_tokens": 64, "total_tokens": 74}},
                    ]
                else:
                    events = [
                        {"choices": [{"index": 0, "delta": {"role": "assistant", "content": "已完成：没有更多改动。"}}]},
                        {"choices": [{"index": 0, "delta": {}, "finish_reason": "stop"}],
                         "usage": {"prompt_tokens": 10, "completion_tokens": 8, "total_tokens": 18}},
                    ]
                blob = "".join(f"data: {json.dumps(ev, ensure_ascii=False)}\n\n" for ev in events)
                blob += "data: [DONE]\n\n"
                raw = blob.encode("utf-8")
                self.send_response(200)
                self.send_header("Content-Type", "text/event-stream")
                self.send_header("Cache-Control", "no-cache")
                self.send_header("Content-Length", str(len(raw)))
                self.end_headers()
                self.wfile.write(raw)
                self.wfile.flush()

        self.server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.port = self.server.server_address[1]
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.thread.start()

    def close(self) -> None:
        self.server.shutdown()
        self.server.server_close()

    @property
    def endpoint(self) -> str:
        return f"http://127.0.0.1:{self.port}/v1/chat/completions"


def ui(engine: V2Engine, payload: dict) -> dict:
    reply = engine.call("agent/ui_command", payload)
    if "error" in reply:
        raise RuntimeError(f"ui_command failed: {reply['error']} payload={payload}")
    return reply["result"]


def state(engine: V2Engine) -> dict:
    reply = engine.call("agent/ui_state", {})
    if "error" in reply:
        raise RuntimeError(f"ui_state failed: {reply['error']}")
    return reply["result"]


def wait_done(engine: V2Engine, timeout: float) -> dict:
    deadline = time.monotonic() + timeout
    last: dict = {}
    while time.monotonic() < deadline:
        current = state(engine)
        last = current.get("llm", {}) if isinstance(current, dict) else {}
        if not isinstance(last, dict):
            last = {}
        if str(last.get("phase", "")) in {"done", "failed"}:
            return last
        time.sleep(0.3)
    last["_timeout"] = True
    return last


def run_case(name: str, exe: Path, script: list[str], *, expected_requests: int) -> tuple[list[str], dict, FakeProvider]:
    failures: list[str] = []
    root = Path(tempfile.mkdtemp(prefix=f"g294-trunc-{name}-"))
    project = root / "project"
    shutil.copytree(REPO / "tests" / "fixtures" / "g291-breakout-start", project,
                    ignore=shutil.ignore_patterns(".godot", "*.uid"))
    provider = FakeProvider(script)
    final: dict = {}
    try:
        with V2Engine(exe=exe, project=project, token=f"g294tr{name}", timeout=90.0) as engine:
            print(f"EDITOR_LOG[{name}]={engine.log_path}")
            configured = ui(engine, {
                "action": "configure",
                "options": {
                    "endpoint": provider.endpoint,
                    "model": "fake/truncation",
                    "api_key": "test",
                    "api_style": "openai",
                    "vision_mode": "never",
                    "max_steps": 4,
                    "max_tokens": 4096,
                    "context_tokens": 8192,
                    "auto_continue": True,
                    "summary_turn": False,
                    "timeout_sec": 30,
                },
            })
            if not configured.get("ok", False):
                failures.append(f"{name}: configure failed {configured}")
            started = ui(engine, {"action": "ask", "prompt": "随便做一个小改动"})
            if not started.get("ok", False):
                failures.append(f"{name}: ask failed {started}")
            final = wait_done(engine, 90.0)
            print(f"FINAL[{name}] status={final.get('status')} steps={final.get('step_count')} "
                  f"streak={final.get('truncation_streak')} text={str(final.get('assistant_text'))[:80]}")
            if final.get("_timeout"):
                failures.append(f"{name}: session timed out")
            if len(provider.requests) != expected_requests:
                failures.append(f"{name}: expected {expected_requests} requests, got {len(provider.requests)}")
    finally:
        provider.close()
    return failures, final, provider


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    args = parser.parse_args()

    failures: list[str] = []
    checks = 0

    def check(name: str, condition: bool, detail: object = "") -> None:
        nonlocal checks
        checks += 1
        if not condition:
            failures.append(f"{name}: {detail}")
        print(("PASS " if condition else "FAIL ") + name + ("" if condition else f" -> {detail}"))

    # Case A: two truncated turns, then a normal answer. The nudge must reach
    # the provider as a user message, and the session must end with real text.
    case_failures, final, provider = run_case("recover", args.exe, ["length", "length", "stop"],
                                              expected_requests=3)
    failures.extend(case_failures)
    check("recover_requests", len(provider.requests) == 3, len(provider.requests))
    check("recover_status", str(final.get("status", "")).startswith("done"), final.get("status"))
    check("recover_text", bool(str(final.get("assistant_text", "")).strip()), final.get("assistant_text"))

    nudges: list[str] = []
    for request in provider.requests[1:]:
        messages = request.get("messages") or []
        tail = messages[-1] if messages else {}
        if str(tail.get("role", "")) == "user":
            nudges.append(str(tail.get("content", "")))
    check("nudge_is_user_message", len(nudges) >= 2, nudges)
    check("nudge_mentions_budget", all("输出上限" in text or "额度" in text for text in nudges[:2]), nudges[:2])
    check("no_empty_assistant_turns",
          all(not (msg.get("role") == "assistant" and not str(msg.get("content") or "").strip()
                   and not msg.get("tool_calls"))
              for request in provider.requests for msg in (request.get("messages") or [])),
          "an empty assistant message reached a request")

    # Case B: always truncated. The retry budget is 2, so the provider sees
    # exactly 3 requests (original + 2 retries) and the user gets a notice.
    case_failures_b, final_b, provider_b = run_case("giveup", args.exe, ["length"] * 8,
                                                    expected_requests=3)
    failures.extend(case_failures_b)
    check("giveup_requests", len(provider_b.requests) == 3, len(provider_b.requests))
    check("giveup_status", final_b.get("status") == "done:length", final_b.get("status"))
    check("giveup_notice", "输出上限" in str(final_b.get("assistant_text", "")),
          final_b.get("assistant_text"))

    print(f"G294_TRUNCATION passed={checks - len(failures)} total={checks}")
    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main())
