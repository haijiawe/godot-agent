# -*- coding: utf-8 -*-
"""G236: user images, history fork, and batch retry through the real LLM loop.

The mock is a deterministic OpenAI-compatible SSE server; no external key or
network is used. The editor runs headless with the external bridge so the test
can drive `agent/ui_command` directly.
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

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
parser.add_argument("--headless", action="store_true")
args = parser.parse_args()

passed = 0
failed = 0
events: list[str] = []


def check(name: str, condition: bool, detail: object = "") -> None:
    global passed, failed
    if condition:
        passed += 1
        print(f"PASS {name}")
    else:
        failed += 1
        print(f"FAIL {name} {detail}")


def _sse(payload: dict | str) -> str:
    body = payload if isinstance(payload, str) else json.dumps(payload, ensure_ascii=False)
    return f"data: {body}\n\n"


def _final(text: str) -> str:
    return (
        _sse({"choices": [{"delta": {"role": "assistant", "content": text}}]})
        + _sse({"choices": [{"delta": {}, "finish_reason": "stop"}]})
        + _sse({"choices": [], "usage": {"prompt_tokens": 100, "completion_tokens": 10}})
        + _sse("[DONE]")
    )


def _tool_calls(calls: list[tuple[str, str, dict]]) -> str:
    payload = []
    for index, (call_id, name, call_args) in enumerate(calls):
        payload.append({
            "index": index,
            "id": call_id,
            "type": "function",
            "function": {"name": name, "arguments": json.dumps(call_args)},
        })
    return (
        _sse({"choices": [{"delta": {"role": "assistant"}}]})
        + _sse({"choices": [{"delta": {"tool_calls": payload}}]})
        + _sse({"choices": [{"delta": {}, "finish_reason": "tool_calls"}]})
        + _sse({"choices": [], "usage": {"prompt_tokens": 100, "completion_tokens": 10}})
        + _sse("[DONE]")
    )


def _user_text(message: dict) -> str:
    content = message.get("content", "")
    if isinstance(content, str):
        return content
    if isinstance(content, list):
        return "\n".join(str(part.get("text", "")) for part in content if isinstance(part, dict))
    return ""


def decide(body: dict) -> str:
    messages = body.get("messages", [])
    has_image = False
    has_pdf = False
    has_audio = False
    has_video = False
    user_texts: list[str] = []
    for message in messages:
        if not isinstance(message, dict):
            continue
        content = message.get("content", "")
        if isinstance(content, list):
            for part in content:
                if not isinstance(part, dict):
                    continue
                if part.get("type") == "image_url":
                    has_image = True
                elif part.get("type") == "file":
                    file_data = str(part.get("file", {}).get("file_data", ""))
                    if file_data.startswith("data:application/pdf;base64,"):
                        has_pdf = True
                elif part.get("type") == "input_audio":
                    audio = part.get("input_audio", {})
                    if audio.get("format") in {"wav", "mp3"} and audio.get("data"):
                        has_audio = True
                elif part.get("type") == "video_url":
                    if str(part.get("video_url", {}).get("url", "")).startswith("data:video/mp4;base64,"):
                        has_video = True
        if message.get("role") == "user":
            text = _user_text(message)
            if text:
                user_texts.append(text)
    user_text = "\n".join(user_texts)
    if "g236-attachments" in user_text:
        events.append(f"attachments={int(has_pdf)}/{int(has_audio)}/{int(has_video)}")
        return _final("ATTACH_OK")
    if has_image:
        events.append("image_seen")
        return _final("IMAGE_OK")
    if "g236-prune" in user_text:
        tool_messages = [
            message for message in messages
            if isinstance(message, dict) and message.get("role") == "tool"
        ]
        plan_done = any(
            isinstance(message, dict) and message.get("tool_call_id") == "call_plan"
            for message in tool_messages
        )
        if not plan_done:
            return _tool_calls([("call_plan", "task_plan", {
                "title": "g236 prune",
                "steps": [{"intent": "edit a node property", "tool": "scene.mutate"}],
            })])
        names = [
            str(item.get("function", {}).get("name", ""))
            for item in body.get("tools", [])
            if isinstance(item, dict)
        ]
        for message in tool_messages:
            if isinstance(message, dict) and message.get("tool_call_id") == "call_plan":
                events.append("plan_result=" + str(message.get("content", ""))[:300])
        events.append("prune_tools=" + json.dumps(sorted(names), ensure_ascii=False))
        return _final("PRUNE_OK")
    if "g236-retry-plan" in user_text:
        tool_messages = [
            message for message in messages
            if isinstance(message, dict) and message.get("role") == "tool"
        ]
        events.append(f"retry_tool_count={len(tool_messages)}")
        if not tool_messages:
            return _tool_calls([
                ("call_good", "workspace_read", {"path": "res://project.godot"}),
                ("call_bad", "workspace_read", {"path": "res://missing-g236.txt"}),
            ])
        return _final("RETRY_OK")
    if "g236-fork-edited" in user_text:
        # The editor runtime snapshot also arrives as role=user, wrapped in the
        # <system-reminder> block. It is request-time context, not a conversation
        # turn (AgentHost::history hides it for the same reason), and it quotes
        # the current request, so counting it as a surviving earlier turn makes
        # every fork look like it kept one extra turn.
        user_count = sum(
            1 for message in messages
            if isinstance(message, dict) and message.get("role") == "user"
            and not _user_text(message).lstrip().startswith("<system-reminder>")
            and "g236-" in _user_text(message)
        )
        events.append(f"fork_user_count={user_count}")
        return _final("FORK_OK")
    return _final("PLAIN_OK")


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def do_POST(self) -> None:  # noqa: N802 - BaseHTTPRequestHandler API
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


def wait_done(engine: V2Engine, timeout: float = 30.0) -> dict:
    deadline = time.monotonic() + timeout
    last: dict = {}
    while time.monotonic() < deadline:
        reply = engine.call("agent/ui_state", {})
        last = reply.get("result", reply) if isinstance(reply, dict) else {}
        llm = last.get("llm", {}) if isinstance(last, dict) else {}
        if isinstance(llm, dict) and llm.get("phase") in {"done", "failed"}:
            return llm
        time.sleep(0.1)
    return last.get("llm", last) if isinstance(last, dict) else last


def ui(engine: V2Engine, payload: dict) -> dict:
    reply = engine.call("agent/ui_command", payload)
    if "error" in reply:
        raise RuntimeError(f"ui_command: {reply['error']} payload={payload}")
    return reply["result"]


root = Path(tempfile.mkdtemp(prefix="g236-llm-"))
project = root / "project"
server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
threading.Thread(target=server.serve_forever, daemon=True).start()
endpoint = f"http://127.0.0.1:{server.server_address[1]}/v1/chat/completions"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g61-project", project,
                    ignore=shutil.ignore_patterns(".godot", "*.uid"))
    shutil.copyfile(REPO / "tests" / "fixtures" / "g126-project" / "g130_shot.png",
                    project / "g130_shot.png")
    (project / "g236_doc.pdf").write_bytes(b"%PDF-1.4\n1 0 obj<<>>endobj\ntrailer<<>>\n%%EOF\n")
    (project / "g236_voice.wav").write_bytes(
        b"RIFF" + (36).to_bytes(4, "little") + b"WAVEfmt " + (16).to_bytes(4, "little") +
        (1).to_bytes(2, "little") + (1).to_bytes(2, "little") + (16000).to_bytes(4, "little") +
        (32000).to_bytes(4, "little") + (2).to_bytes(2, "little") + (16).to_bytes(2, "little") +
        b"data" + (0).to_bytes(4, "little"))
    (project / "g236_clip.mp4").write_bytes(
        (24).to_bytes(4, "big") + b"ftypisom" + (0).to_bytes(4, "big") + b"isomiso2")
    with V2Engine(exe=args.exe, project=project, token="g236llm", headless=args.headless) as engine:
        print(f"EDITOR_LOG={engine.log_path} MOCK_ENDPOINT={endpoint}")
        configured = ui(engine, {
            "action": "configure",
            "options": {
                "endpoint": endpoint,
                "model": "g236-mock",
                "api_key": "test-key",
                "vision_mode": "always",
                "max_steps": 6,
                "auto_continue": True,
            },
        })
        check("configure succeeds", bool(configured.get("ok", False)), configured)

        image_ask = ui(engine, {
            "action": "ask",
            "prompt": "g236-image please inspect the attachment",
            "images": [{"path": "res://g130_shot.png"}],
        })
        check("ask accepts a user image", bool(image_ask.get("ok", False)), image_ask)
        image_state = wait_done(engine)
        check("image ask reaches done", image_state.get("phase") == "done", image_state)
        check("model saw an image_url content block", "image_seen" in events, events)

        attachment_ask = ui(engine, {
            "action": "ask",
            "prompt": "g236-attachments please inspect the files",
            "attachments": [
                {"path": "res://g236_doc.pdf"},
                {"path": "res://g236_voice.wav"},
                {"path": "res://g236_clip.mp4"},
            ],
        })
        check("ask accepts pdf/audio/video attachments", bool(attachment_ask.get("ok", False)), attachment_ask)
        attachment_state = wait_done(engine)
        check("attachment ask reaches done", attachment_state.get("phase") == "done", attachment_state)
        check("model saw pdf/audio/video content blocks", "attachments=1/1/1" in events, events)
        check("attachment counters report three files",
              int(attachment_state.get("attachments_sent", 0)) == 3 and
              int(attachment_state.get("images_sent", 0)) == 0, attachment_state)

        fork = ui(engine, {"action": "fork", "message_index": 1, "prompt": "g236-fork-edited"})
        check("fork starts from a user message", bool(fork.get("ok", False)), fork)
        fork_state = wait_done(engine)
        check("fork reaches done", fork_state.get("phase") == "done", fork_state)
        check("fork truncates earlier user turns", "fork_user_count=1" in events, events)

        retry = ui(engine, {"action": "ask", "prompt": "g236-retry-plan"})
        check("retry-plan task starts", bool(retry.get("ok", False)), retry)
        retry_state = wait_done(engine)
        check("retry-plan first pass done", retry_state.get("phase") == "done", retry_state)

        retried = ui(engine, {"action": "retry_plan"})
        check("retry_plan accepts the failed step", bool(retried.get("ok", False)), retried)
        check("retry_plan reports one retried call", int(retried.get("retried", 0)) == 1, retried)
        retried_state = wait_done(engine)
        check("retry_plan reaches done", retried_state.get("phase") == "done", retried_state)
        counts = [int(item.split("=", 1)[1]) for item in events if item.startswith("retry_tool_count=")]
        check("retry replaces the failed tool result in place", counts and max(counts) <= 2, counts)

        defs = engine.call("tools/list", {})["result"]["tools"]
        prune_ask = ui(engine, {"action": "ask", "prompt": "g236-prune"})
        check("prune ask starts", bool(prune_ask.get("ok", False)), prune_ask)
        prune_state = wait_done(engine)
        check("prune ask reaches done", prune_state.get("phase") == "done", prune_state)
        plan_results = [item.split("=", 1)[1] for item in events if item.startswith("plan_result=")]
        check("task.plan ran in the chat session",
              bool(plan_results) and '"ok":true' in plan_results[-1], plan_results)
        prune_events = [item.split("=", 1)[1] for item in events if item.startswith("prune_tools=")]
        actual = json.loads(prune_events[-1]) if prune_events else []
        scene_expected = sorted(
            str(item["name"]).replace(".", "_")
            for item in defs
            if str(item.get("name", "")).startswith("scene.")
        )
        check("task plan narrows the tool schema",
              20 <= len(actual) < len(defs), {"defs": len(defs), "actual": len(actual)})
        check("planned family survives pruning",
              set(scene_expected).issubset(actual) and "scene_mutate" in actual,
              {"missing": sorted(set(scene_expected) - set(actual))[:8]})
        check("unplanned write family is hidden",
              "resource_mutate" not in actual and "animation_mutate" not in actual,
              [name for name in actual if name.endswith("_mutate")])
        check("read tools survive pruning",
              "resource_query" in actual and "workspace_read" in actual, actual[:12])
        check("orchestration tools survive pruning",
              "task_plan" in actual and "agent_spawn" in actual, actual[:12])
finally:
    server.shutdown()
    server.server_close()
    shutil.rmtree(root, ignore_errors=True)

print(f"G236_LLM_RESULT={'PASS' if failed == 0 else 'FAIL'} checks={passed + failed} failed={failed} events={events}")
sys.exit(0 if failed == 0 else 1)
