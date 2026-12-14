#!/usr/bin/env python3
"""G329 acceptance driver: waiting for a child agent does not burn the step budget."""

from __future__ import annotations

import argparse
import json
import re
import shutil
import subprocess
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g329-wait-budget"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
REQUESTS: list[dict] = []
CALL_SEQ = 0
WAIT_LIMIT = 6
CHILD_STEPS = 6
CHILD_DELAY_SEC = 0.35
SEEN_WAIT_SCHEMA: dict = {}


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


def _tool_response_multi(specs: list[tuple[str, str, dict]]) -> str:
    """Two read-only calls in one round: that is what selects the parallel path."""
    calls = [
        {
            "index": index,
            "id": call_id,
            "type": "function",
            "function": {"name": name, "arguments": json.dumps(args)},
        }
        for index, (call_id, name, args) in enumerate(specs)
    ]
    return (
        _sse({"choices": [{"delta": {"role": "assistant"}}]})
        + _sse({"choices": [{"delta": {"tool_calls": calls}}]})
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


def _tool_texts(messages: list[dict]) -> list[str]:
    return [str(m.get("content", "")) for m in messages if m.get("role") == "tool"]


def _child_id(messages: list[dict]) -> str:
    found = ""
    for text in _tool_texts(messages):
        for match in re.findall(r"sub-\d+", text):
            found = match
    return found


def _remember_wait_schema(body: dict) -> None:
    for tool in body.get("tools") or []:
        if not isinstance(tool, dict):
            continue
        fn = tool.get("function") or {}
        if fn.get("name") != "agent_wait":
            continue
        props = (fn.get("parameters") or {}).get("properties") or {}
        timeout = props.get("timeout_ms") or {}
        if "maximum" in timeout:
            SEEN_WAIT_SCHEMA["maximum"] = timeout["maximum"]


class _Handler(BaseHTTPRequestHandler):
    def do_POST(self) -> None:  # noqa: N802
        global CALL_SEQ
        length = int(self.headers.get("Content-Length", "0"))
        body = json.loads(self.rfile.read(length) or b"{}")
        REQUESTS.append(body)
        _remember_wait_schema(body)
        messages = body.get("messages", [])
        prompt = _last_user(messages)
        tool_texts = _tool_texts(messages)
        CALL_SEQ += 1

        if "G329_CHILD" in prompt:
            # The member keeps working for a while so every lead wait answers
            # "still running" - exactly the case that used to cost a step each.
            # Every round asks for two different reads, which is what selects the
            # parallel batch path.
            time.sleep(CHILD_DELAY_SEC)
            round_index = len(tool_texts) // 2 + 1
            if round_index > CHILD_STEPS:
                payload = _final("g329_child_report 勘察完成")
            else:
                payload = _tool_response_multi([
                    (
                        f"call_g329_child_a_{CALL_SEQ}",
                        "workspace_read",
                        {"path": f"res://data/p{round_index}.txt"},
                    ),
                    (
                        f"call_g329_child_b_{CALL_SEQ}",
                        "workspace_read",
                        {"path": f"res://data/p{round_index + 6}.txt"},
                    ),
                ])
        elif "G329_MAIN" in prompt:
            child = _child_id(messages)
            waits_done = len(tool_texts)
            if waits_done == 0:
                payload = _tool_response(
                    f"call_g329_spawn_{CALL_SEQ}",
                    "agent_team",
                    {
                        "action": "spawn",
                        "tasks": [
                            {
                                "role": "engine-core",
                                "task": "G329_CHILD 勘察工程：读 project.godot，逐步汇报现状。",
                                "max_steps": CHILD_STEPS + 2,
                            }
                        ],
                        "max_steps": CHILD_STEPS + 2,
                        "timeout_ms": 120000,
                    },
                )
            elif waits_done <= WAIT_LIMIT and child:
                # Block briefly so the member really is mid-work when the answer
                # comes back: "still running" is the case that must stay free.
                payload = _tool_response(
                    f"call_g329_wait_{CALL_SEQ}",
                    "agent_wait",
                    {"child_id": child, "timeout_ms": 300},
                )
            else:
                payload = _final("G329_MAIN_REPORT 已派出成员并盯到收尾")
        else:
            payload = _final("g329_unknown")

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
    "session_present",
    "chat_present",
    "set_orchestrator",
    "mock_endpoint",
    "mock_llm_configured",
    "ask_ok",
    "lead_finished",
    "wait_does_not_burn_budget",
    "spawn_round_counted",
    "child_spawned",
    "child_did_work",
    "parallel_calls_counted",
    "parallel_calls_reported",
    "parallel_recent_is_read",
    "lead_replied",
]


def run(exe: Path, keep: bool, timeout: float) -> None:
    tmp = Path(tempfile.mkdtemp(prefix="g329-wait-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid", "*.import"))
    server = ThreadingHTTPServer(("127.0.0.1", 0), _Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    REQUESTS.clear()
    SEEN_WAIT_SCHEMA.clear()
    endpoint = f"http://127.0.0.1:{server.server_address[1]}/v1/chat/completions"
    try:
        cmd = [
            str(exe),
            "--editor",
            "--headless",
            "--path",
            str(project),
            "--agent-allow-danger",
            f"--g329-endpoint={endpoint}",
        ]
        log_path = tmp / "g329.log"
        with log_path.open("w", encoding="utf-8", errors="replace") as log_file:
            try:
                completed = subprocess.run(
                    cmd, cwd=project, stdout=log_file, stderr=subprocess.STDOUT, timeout=timeout
                )
            except subprocess.TimeoutExpired as exc:
                log_file.flush()
                partial = log_path.read_text(encoding="utf-8", errors="replace")
                raise RuntimeError(f"editor timed out after {timeout:.0f}s\n{partial[-20000:]}") from exc
        output = log_path.read_text(encoding="utf-8", errors="replace")
        if completed.returncode != 0:
            raise RuntimeError(f"editor exited {completed.returncode}\n{output[-16000:]}")
        if "G329_RESULT=PASS" not in output or "G329_FAILURES=0" not in output:
            raise RuntimeError(f"G329 probe did not pass\n{output[-20000:]}")
        missing = [name for name in REQUIRED if f"G329_PASS={name}" not in output]
        if missing:
            raise RuntimeError(f"missing G329_PASS entries: {missing}\n{output[-20000:]}")
        waits = 0
        for body in REQUESTS:
            for message in body.get("messages") or []:
                if message.get("role") != "tool":
                    continue
                if "G329_CHILD" in str(message.get("content", "")):
                    continue
                waits += 1
        print(f"G329_WAIT_CALLS={waits}")
        print(f"G329_WAIT_TIMEOUT_MAX={SEEN_WAIT_SCHEMA.get('maximum')}")
        if SEEN_WAIT_SCHEMA.get("maximum") != 60000:
            raise RuntimeError(f"agent.wait timeout_ms maximum is {SEEN_WAIT_SCHEMA.get('maximum')}, expected 60000")
        for line in output.splitlines():
            if line.startswith(("G329_MAIN_", "G329_CHILD_", "G329_REPLY_LEN")):
                print(line.strip())
        print(f"G329_LOG={log_path}")
        print(f"G329_MOCK_REQUESTS={len(REQUESTS)}")
        print(f"G329_CHECKS={len(REQUIRED)}")
        if keep:
            print(f"G329_PROJECT={project}")
        else:
            shutil.rmtree(tmp, ignore_errors=True)
    except Exception:
        print(f"G329_TMP={tmp}")
        raise
    finally:
        server.shutdown()
        server.server_close()
        thread.join(timeout=2)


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