#!/usr/bin/env python3
"""G7 external-bridge acceptance: real TCP JSON-RPC against a headless editor.

Checks token handshake, tool discovery, read/write through the same dispatcher,
confirmation path, snapshot, malformed input, and reconnect. Standard library
only.

The bridge is NDJSON JSON-RPC on 127.0.0.1, MCP-shaped but deliberately not
claiming an MCP transport (no stdio/SSE).
"""

from __future__ import annotations

import argparse
import json
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g7-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
TOKEN = "g7-token"


def _free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return int(sock.getsockname()[1])


def _connect(port: int, timeout: float = 30.0) -> socket.socket:
    deadline = time.time() + timeout
    last: Exception | None = None
    while time.time() < deadline:
        try:
            sock = socket.create_connection(("127.0.0.1", port), timeout=2.0)
            # The editor can still be importing when the first request lands; a 10 s
            # read window tripped on a busy machine and looked like a hung bridge.
            sock.settimeout(30.0)
            return sock
        except OSError as exc:  # noqa: PERF203 - retry loop
            last = exc
            time.sleep(0.25)
    raise RuntimeError(f"cannot connect to external bridge: {last}")


class Client:
    def __init__(self, sock: socket.socket) -> None:
        self.sock = sock
        self.file = sock.makefile("rwb")

    def call(self, method: str, params: dict | None = None, request_id: int | None = 1) -> dict:
        request: dict = {"jsonrpc": "2.0", "method": method}
        if request_id is not None:
            request["id"] = request_id
        if params is not None:
            request["params"] = params
        self.file.write((json.dumps(request, ensure_ascii=False) + "\n").encode("utf-8"))
        self.file.flush()
        line = self.file.readline()
        if not line:
            raise RuntimeError("bridge closed the connection")
        return json.loads(line.decode("utf-8"))

    def raw(self, text: str) -> dict:
        self.file.write((text + "\n").encode("utf-8"))
        self.file.flush()
        return json.loads(self.file.readline().decode("utf-8"))

    def close(self) -> None:
        try:
            self.file.close()
        finally:
            self.sock.close()


def _tool_text(reply: dict) -> str:
    result = reply.get("result", {})
    blocks = result.get("content", [])
    if not blocks:
        return ""
    return str(blocks[0].get("text", ""))


def _structured(reply: dict) -> dict:
    return reply.get("result", {}).get("structuredContent", {})


def _sse(payload: dict | str) -> str:
    body = payload if isinstance(payload, str) else json.dumps(payload, ensure_ascii=False)
    return f"data: {body}\n\n"


COMPRESSOR_PREFIX = "Conversation transcript:"
COMPRESSOR_MARKER = "上下文压缩器"


def _is_compressor_request(body: dict) -> bool:
    """True for the internal compaction request.

    It carries no tool surface, and its first message is either the fixed
    compressor system prompt or the transcript wrapper.
    """
    if body.get("tools"):
        return False
    messages = body.get("messages") or []
    if not messages:
        return False
    first = str(messages[0].get("content", ""))
    return COMPRESSOR_MARKER in first or first.startswith(COMPRESSOR_PREFIX)


class _MockLlmHandler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.0"
    requests: list[dict] = []
    compressor_requests: list[dict] = []
    fail_models: set[str] = set()

    def log_message(self, fmt: str, *args) -> None:  # noqa: A003 - base API
        pass

    def do_POST(self) -> None:  # noqa: N802 - base API
        length = int(self.headers.get("Content-Length", "0"))
        raw = self.rfile.read(length)
        body: dict = {}
        try:
            body = json.loads(raw.decode("utf-8"))
            # The context compressor is an internal single-turn request that runs
            # beside the conversation once the transcript outgrows the budget.
            # It has no tool surface and a fixed transcript wrapper, so it never
            # belongs in a model-sequence assertion: keep it in its own bucket
            # instead of letting it pollute `requests`.
            if _is_compressor_request(body):
                self.compressor_requests.append(body)
            else:
                self.requests.append(body)
        except (UnicodeDecodeError, json.JSONDecodeError):
            pass
        if str(body.get("model", "")) in self.fail_models:
            payload = b'{"error":{"message":"model unavailable","type":"server_error"}}'
            self.send_response(503)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(payload)))
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(payload)
            return
        chunks = [
            _sse({"choices": [{"delta": {"role": "assistant", "content": "G7_UI_"}}]}),
            _sse({"choices": [{"delta": {"content": "OK"}}]}),
            _sse({"choices": [{"delta": {}, "finish_reason": "stop"}]}),
            _sse({"choices": [], "usage": {"prompt_tokens": 12, "completion_tokens": 3}}),
            _sse("[DONE]"),
        ]
        messages = body.get("messages", []) if isinstance(body, dict) else []
        last_role = str(messages[-1].get("role", "")) if messages and isinstance(messages[-1], dict) else ""
        last_content = str(messages[-1].get("content", "")) if messages and isinstance(messages[-1], dict) else ""
        if "G77_TOOL" in last_content and last_role != "tool":
            # One read-only tool call, then a normal answer on the follow-up
            # request. This exercises route=execute and turn budgets without
            # writing to the fixture.
            chunks = [
                _sse(
                    {
                        "choices": [
                            {
                                "delta": {
                                    "role": "assistant",
                                    "tool_calls": [
                                        {
                                            "index": 0,
                                            "id": "call_g77_read",
                                            "type": "function",
                                            "function": {
                                                "name": "workspace_read",
                                                "arguments": '{"path":"project.godot"}',
                                            },
                                        }
                                    ],
                                }
                            }
                        ]
                    }
                ),
                _sse({"choices": [{"delta": {}, "finish_reason": "tool_calls"}]}),
                _sse({"choices": [], "usage": {"prompt_tokens": 12, "completion_tokens": 3}}),
                _sse("[DONE]"),
            ]
        payload = "".join(chunks).encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Content-Length", str(len(payload)))
        self.send_header("Connection", "close")
        self.end_headers()
        for chunk in chunks:
            self.wfile.write(chunk.encode("utf-8"))
            self.wfile.flush()
            time.sleep(0.01)


def _start_mock_llm() -> tuple[ThreadingHTTPServer, threading.Thread, str]:
    _MockLlmHandler.requests = []
    _MockLlmHandler.compressor_requests = []
    _MockLlmHandler.fail_models = set()
    server = ThreadingHTTPServer(("127.0.0.1", 0), _MockLlmHandler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    endpoint = f"http://127.0.0.1:{server.server_address[1]}/v1/chat/completions"
    return server, thread, endpoint


def run_once(exe: Path, keep: bool, timeout: float) -> None:
    port = _free_port()
    mock_server, mock_thread, mock_endpoint = _start_mock_llm()
    tmp = Path(tempfile.mkdtemp(prefix="g7-external-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project)
    log_path = tmp / "g7.log"
    log = log_path.open("w", encoding="utf-8")
    proc = subprocess.Popen(
        [
            str(exe),
            "--editor",
            "--headless",
            "--path",
            str(project),
            "--agent-allow-danger",
            f"--agent-external-port={port}",
            f"--agent-external-token={TOKEN}",
        ],
        cwd=project,
        stdout=log,
        stderr=subprocess.STDOUT,
        text=True,
    )
    client: Client | None = None
    try:
        sock = _connect(port)
        client = Client(sock)

        unauthorized = client.call("initialize", {"protocolVersion": "2025-06-18"}, 1)
        assert "error" in unauthorized and unauthorized["error"]["code"] == -32001, unauthorized

        init = client.call("initialize", {"protocolVersion": "2025-06-18", "token": TOKEN}, 2)
        assert init["result"]["serverInfo"]["name"] == "godot-agent-v2", init
        assert init["result"]["capabilities"]["tools"]["listChanged"] is False, init

        listed = client.call("tools/list", {}, 3)
        tools = listed["result"]["tools"]
        names = {tool["name"] for tool in tools}
        assert len(tools) >= 22, f"expected >=22 tools, got {len(tools)}"
        for name in ("workspace.read", "workspace.apply_patch", "scene.mutate", "runtime.command"):
            assert name in names, f"missing tool {name}"
        sample = next(tool for tool in tools if tool["name"] == "workspace.read")
        assert sample["inputSchema"]["type"] == "object", sample
        assert "path" in sample["inputSchema"]["properties"], sample

        read = client.call("tools/call", {"name": "workspace.read", "arguments": {"path": "project.godot"}}, 4)
        assert read["result"]["isError"] is False, read
        assert "G7 External" in _tool_text(read), _tool_text(read)

        missing = client.call("tools/call", {"name": "does.not_exist", "arguments": {}}, 5)
        assert missing["result"]["isError"] is True, missing
        assert _structured(missing).get("code") in {"not_found", "not_visible"}, missing

        patch = (
            "diff --git a/g7_created.txt b/g7_created.txt\n"
            "new file mode 100644\n"
            "--- /dev/null\n"
            "+++ b/g7_created.txt\n"
            "@@ -0,0 +1,1 @@\n"
            "+G7_WRITE_OK\n"
        )
        written = client.call(
            "tools/call",
            {"name": "workspace.apply_patch", "arguments": {"patch": patch}, "confirm": True},
            6,
        )
        assert written["result"]["isError"] is False, written
        assert (project / "g7_created.txt").read_text(encoding="utf-8").strip() == "G7_WRITE_OK"

        read_back = client.call(
            "tools/call",
            {"name": "workspace.read", "arguments": {"path": "g7_created.txt"}},
            7,
        )
        assert "G7_WRITE_OK" in _tool_text(read_back), read_back

        batch = client.call(
            "tools/batch",
            {
                "calls": [
                    {"id": "a", "name": "workspace.read", "arguments": {"path": "project.godot"}},
                    {"id": "b", "name": "workspace.read", "arguments": {"path": "g7_created.txt"}},
                    {"id": "bad", "name": "does.not_exist", "arguments": {}},
                ]
            },
            71,
        )
        assert batch["result"]["count"] == 3, batch
        batch_results = batch["result"]["results"]
        assert batch_results[0]["id"] == "a", batch
        assert batch_results[0]["result"]["isError"] is False, batch
        assert "G7_WRITE_OK" in batch_results[1]["result"]["content"][0]["text"], batch
        assert batch_results[2]["result"]["isError"] is True, batch
        too_many = client.call("tools/batch", {"calls": [{}] * 33}, 72)
        assert too_many["error"]["code"] == -32602, too_many

        bad = client.raw("{not json")
        assert bad["error"]["code"] == -32700, bad

        snapshot = client.call("agent/snapshot", {}, 8)
        assert snapshot["result"]["project_root"].endswith("project"), snapshot
        assert int(snapshot["result"]["call_count"]) >= 3, snapshot
        # A repeated snapshot with no intervening request may come from the IO
        # thread cache and must still carry the same host state.
        snapshot_cached = client.call("agent/snapshot", {}, 81)
        assert snapshot_cached["result"] == snapshot["result"], snapshot_cached
        # Any main-thread tool call invalidates that cache: the next snapshot
        # must observe the new call_count rather than the cached value.
        client.call("tools/call", {"name": "workspace.read", "arguments": {"path": "project.godot"}}, 82)
        snapshot_after = client.call("agent/snapshot", {}, 83)
        assert int(snapshot_after["result"]["call_count"]) > int(snapshot["result"]["call_count"]), snapshot_after

        ui = client.call("agent/ui_state", {}, 84)
        assert ui["result"]["ok"] is True and int(ui["result"]["version"]) == 1, ui
        ui_chats = ui["result"]["chats"]["chats"]
        assert len(ui_chats) >= 1, ui
        initial_active = ui["result"]["active_chat_id"]
        assert initial_active, ui

        new_chat = client.call("agent/ui_command", {"action": "new_chat", "title": "外部 UI 会话"}, 85)
        assert new_chat["result"]["ok"] is True, new_chat
        new_chat_id = new_chat["result"]["chat_id"]
        assert new_chat_id and new_chat_id != initial_active, new_chat
        ui_new = client.call("agent/ui_state", {}, 86)
        assert ui_new["result"]["active_chat_id"] == new_chat_id, ui_new
        assert ui_new["result"]["active_chat_title"] == "外部 UI 会话", ui_new

        renamed = client.call(
            "agent/ui_command",
            {"action": "rename_chat", "chat_id": new_chat_id, "title": "外部 UI 改名"},
            87,
        )
        assert renamed["result"]["ok"] is True, renamed
        assert renamed["result"]["title"] == "外部 UI 改名", renamed

        selected = client.call("agent/ui_command", {"action": "select_chat", "chat_id": initial_active}, 88)
        assert selected["result"]["ok"] is True, selected
        ui_selected = client.call("agent/ui_state", {}, 89)
        assert ui_selected["result"]["active_chat_id"] == initial_active, ui_selected

        deleted = client.call("agent/ui_command", {"action": "delete_chat", "chat_id": new_chat_id}, 90)
        assert deleted["result"]["ok"] is True, deleted
        ui_deleted = client.call("agent/ui_state", {}, 91)
        remaining_ids = {str(chat["id"]) for chat in ui_deleted["result"]["chats"]["chats"]}
        assert new_chat_id not in remaining_ids, ui_deleted
        assert initial_active in remaining_ids, ui_deleted

        bad_action = client.call("agent/ui_command", {"action": "does_not_exist"}, 92)
        assert bad_action["result"]["ok"] is False, bad_action
        assert bad_action["result"]["code"] == "invalid_params", bad_action
        bad_ask = client.call("agent/ui_command", {"action": "ask", "prompt": " "}, 93)
        assert bad_ask["result"]["ok"] is False, bad_ask
        assert bad_ask["result"]["code"] == "invalid_params", bad_ask
        bad_params = client.call("agent/ui_command", [], 94)
        assert bad_params["error"]["code"] == -32602, bad_params

        configured = client.call(
            "agent/ui_command",
            {
                "action": "configure",
                "options": {
                    "endpoint": mock_endpoint,
                    "model": "g7-mock",
                    "api_key": "g7-mock-key",
                    "max_steps": 4,
                    "vision_mode": "never",
                },
            },
            95,
        )
        assert configured["result"]["ok"] is True, configured
        assert configured["result"]["status"] == "configured", configured
        asked = client.call("agent/ui_command", {"action": "ask", "prompt": "G7 UI ping"}, 96)
        assert asked["result"]["ok"] is True, asked

        deadline = time.time() + 20.0
        ui_done: dict = {}
        while time.time() < deadline:
            ui_done = client.call("agent/ui_state", {}, 97)["result"]
            if ui_done["llm"]["phase"] in {"done", "failed", "idle"}:
                break
            time.sleep(0.1)
        assert ui_done["llm"]["phase"] == "done", ui_done
        assert "G7_UI_OK" in ui_done["llm"]["assistant_text"], ui_done
        assert int(ui_done["llm"]["prompt_tokens"]) > 0, ui_done
        assert _MockLlmHandler.requests, "mock endpoint saw no request"
        assert _MockLlmHandler.requests[-1].get("tools"), "tool-capable model lost tools"
        cancelled = client.call("agent/ui_command", {"action": "cancel"}, 98)
        assert cancelled["result"]["ok"] is True, cancelled

        stats = client.call("agent/stats", {}, 99)
        stats_result = stats["result"]
        assert stats_result["ok"] is True and int(stats_result["version"]) == 1, stats
        assert int(stats_result["tool_count"]) >= 100, stats
        assert int(stats_result["agent"]["call_count"]) >= 1, stats
        assert int(stats_result["external"]["requests"]) >= 1, stats
        assert int(stats_result["chats"]["count"]) >= 1, stats
        assert stats_result["llm"]["phase"] in {"idle", "done"}, stats
        assert "assistant_text" not in stats_result, stats
        assert "cards" not in stats_result, stats
        assert "approvals" not in stats_result["llm"], stats
        assert "capabilities" in stats_result["llm"], stats

        # G109: capability presets are descriptive, and auto vision respects a
        # known non-vision model. Explicit always still forces the image path.
        mock_caps = ui_done["llm"]["capabilities"]
        assert mock_caps["source"] == "assumed", mock_caps
        assert mock_caps["tools"] is True and mock_caps["vision"] is True, mock_caps
        assert int(mock_caps["context_window"]) == 0, mock_caps
        assert ui_done["llm"]["vision_mode"] == "never", ui_done["llm"]
        assert ui_done["llm"]["vision_enabled"] is False, ui_done["llm"]

        def configure_caps(payload: dict) -> dict:
            response = client.call("agent/ui_command", {"action": "configure", "options": payload}, 100)
            assert response["result"]["ok"] is True, response
            return client.call("agent/ui_state", {}, 101)["result"]["llm"]

        mock_auto = configure_caps({"model": "g7-mock", "vision_mode": "auto"})
        assert mock_auto["capabilities"]["source"] == "assumed", mock_auto
        assert mock_auto["capabilities"]["vision"] is True, mock_auto
        assert mock_auto["vision_enabled"] is True, mock_auto

        gpt = configure_caps({"model": "gpt-4o", "vision_mode": "auto"})
        assert gpt["capabilities"]["source"] == "builtin", gpt
        assert gpt["capabilities"]["matched"] == "gpt-4o", gpt
        assert gpt["capabilities"]["tools"] is True and gpt["capabilities"]["vision"] is True, gpt
        assert int(gpt["capabilities"]["context_window"]) == 128000, gpt
        assert gpt["vision_enabled"] is True, gpt

        deepseek = configure_caps({"model": "deepseek-v4.1-flash", "vision_mode": "auto"})
        assert deepseek["capabilities"]["source"] == "builtin", deepseek
        assert deepseek["capabilities"]["vision"] is False, deepseek
        assert deepseek["vision_enabled"] is False, deepseek

        forced = configure_caps({"model": "deepseek-v4.1-flash", "vision_mode": "always"})
        assert forced["capabilities"]["vision"] is False, forced
        assert forced["vision_enabled"] is True, forced

        override = configure_caps(
            {
                "model": "gpt-4o",
                "vision_mode": "auto",
                "capabilities": {"tools": False, "vision": False, "context_window": 64000},
            }
        )
        assert override["capabilities"]["source"] == "override", override
        assert override["capabilities"]["tools"] is False, override
        assert override["capabilities"]["vision"] is False, override
        assert int(override["capabilities"]["context_window"]) == 64000, override
        assert override["vision_enabled"] is False, override

        # G136: a model without tool support must receive a plain chat request
        # (no `tools`/`tool_choice`), not an API error or a silent empty call.
        no_tools_ask = client.call("agent/ui_command", {"action": "ask", "prompt": "G7 no tools"}, 102)
        assert no_tools_ask["result"]["ok"] is True, no_tools_ask
        deadline = time.time() + 20.0
        no_tools_state: dict = {}
        while time.time() < deadline:
            no_tools_state = client.call("agent/ui_state", {}, 103)["result"]
            if no_tools_state["llm"]["phase"] in {"done", "failed", "idle"}:
                break
            time.sleep(0.1)
        assert no_tools_state["llm"]["phase"] == "done", no_tools_state["llm"]
        assert "tools" not in _MockLlmHandler.requests[-1], _MockLlmHandler.requests[-1]
        assert "tool_choice" not in _MockLlmHandler.requests[-1], _MockLlmHandler.requests[-1]

        cleared = configure_caps({"model": "gpt-4o", "vision_mode": "auto", "capabilities": {}})
        assert cleared["capabilities"]["source"] == "builtin", cleared
        assert cleared["capabilities"]["vision"] is True, cleared
        assert cleared["vision_enabled"] is True, cleared
        tools_back = client.call("agent/ui_command", {"action": "ask", "prompt": "G7 tools back"}, 104)
        assert tools_back["result"]["ok"] is True, tools_back
        deadline = time.time() + 20.0
        tools_back_state: dict = {}
        while time.time() < deadline:
            tools_back_state = client.call("agent/ui_state", {}, 105)["result"]
            if tools_back_state["llm"]["phase"] in {"done", "failed", "idle"}:
                break
            time.sleep(0.1)
        assert tools_back_state["llm"]["phase"] == "done", tools_back_state["llm"]
        assert _MockLlmHandler.requests[-1].get("tools"), "tools did not return after clearing override"

        # G137: a transient failure on the primary model is retried once with
        # the configured fallback model, on the same endpoint.
        _MockLlmHandler.requests = []
        _MockLlmHandler.fail_models = {"g7-primary-fail"}
        fallback = configure_caps(
            {
                "model": "g7-primary-fail",
                "fallback_model": "g7-mock",
                "vision_mode": "never",
            }
        )
        assert fallback["fallback_model"] == "g7-mock", fallback
        fallback_ask = client.call("agent/ui_command", {"action": "ask", "prompt": "G7 fallback"}, 106)
        assert fallback_ask["result"]["ok"] is True, fallback_ask
        deadline = time.time() + 20.0
        fallback_state: dict = {}
        while time.time() < deadline:
            fallback_state = client.call("agent/ui_state", {}, 107)["result"]
            if fallback_state["llm"]["phase"] in {"done", "failed", "idle"}:
                break
            time.sleep(0.1)
        assert fallback_state["llm"]["phase"] == "done", fallback_state["llm"]
        assert "G7_UI_OK" in fallback_state["llm"]["assistant_text"], fallback_state["llm"]
        assert fallback_state["llm"]["fallback_used"] is True, fallback_state["llm"]
        assert fallback_state["llm"]["request_model"] == "g7-mock", fallback_state["llm"]
        models = [str(request.get("model", "")) for request in _MockLlmHandler.requests]
        assert models == ["g7-primary-fail", "g7-mock"], models
        _MockLlmHandler.fail_models = set()

        # G138: per-chat request rate limit rejects before the HTTP request.
        _MockLlmHandler.requests = []
        rate = configure_caps({"model": "g7-mock", "fallback_model": "", "max_requests_per_minute": 2})
        assert int(rate["max_requests_per_minute"]) == 2, rate
        for i in range(2):
            allowed = client.call("agent/ui_command", {"action": "ask", "prompt": f"G7 rate {i}"}, 108 + i)
            assert allowed["result"]["ok"] is True, allowed
            deadline = time.time() + 20.0
            while time.time() < deadline:
                rate_state = client.call("agent/ui_state", {}, 110 + i)["result"]
                if rate_state["llm"]["phase"] in {"done", "failed", "idle"}:
                    break
                time.sleep(0.1)
            assert rate_state["llm"]["phase"] == "done", rate_state["llm"]
        blocked = client.call("agent/ui_command", {"action": "ask", "prompt": "G7 rate blocked"}, 112)
        assert blocked["result"]["ok"] is False, blocked
        blocked_state = client.call("agent/ui_state", {}, 113)["result"]["llm"]
        assert blocked_state["phase"] == "failed", blocked_state
        assert blocked_state["status"] == "rate_limited", blocked_state
        assert "rate limit" in blocked_state["last_error"], blocked_state
        assert int(blocked_state["rate_limit_remaining"]) == 0, blocked_state
        assert len(_MockLlmHandler.requests) == 2, _MockLlmHandler.requests
        configure_caps({"model": "g7-mock", "fallback_model": "", "max_requests_per_minute": 0})

        # G77: plan/execute routes choose different models for the first and
        # follow-up request of one turn. The follow-up is driven by a real
        # read-only tool call so route=execute is observable end to end.
        print("G77_STAGE=routing", flush=True)
        _MockLlmHandler.requests = []
        routed = configure_caps(
            {
                "model": "g7-mock",
                "fallback_model": "",
                "fallback_models": [],
                "model_routes": {"plan": "g7-plan", "execute": "g7-exec"},
            }
        )
        assert routed["model_routes"] == {"plan": "g7-plan", "execute": "g7-exec"}, routed
        routed_ask = client.call(
            "agent/ui_command", {"action": "ask", "prompt": "G77_TOOL route"}, 120
        )
        assert routed_ask["result"]["ok"] is True, routed_ask
        routed_state: dict = {}
        deadline = time.time() + 20.0
        while time.time() < deadline:
            routed_state = client.call("agent/ui_state", {}, 121)["result"]
            if routed_state["llm"]["phase"] in {"done", "failed", "idle"}:
                break
            time.sleep(0.1)
        assert routed_state["llm"]["phase"] == "done", routed_state["llm"]
        assert "G7_UI_OK" in routed_state["llm"]["assistant_text"], routed_state["llm"]
        assert routed_state["llm"]["request_model"] == "g7-exec", routed_state["llm"]
        routed_models = [str(request.get("model", "")) for request in _MockLlmHandler.requests]
        assert routed_models == ["g7-plan", "g7-exec"], routed_models
        routed_trace = routed_state["llm"]["trace"]
        assert [str(entry.get("model", "")) for entry in routed_trace] == ["g7-plan", "g7-exec"], routed_trace
        assert [str(entry.get("route", "")) for entry in routed_trace] == ["plan", "execute"], routed_trace

        # G77: the ordered fallback chain walks every configured model before
        # giving up, instead of the single fallback from G137.
        print("G77_STAGE=chain", flush=True)
        _MockLlmHandler.requests = []
        _MockLlmHandler.fail_models = {"g7-chain-1", "g7-chain-2"}
        chained = configure_caps(
            {
                "model": "g7-chain-1",
                "fallback_model": "",
                "fallback_models": ["g7-chain-2", "g7-mock"],
                "model_routes": {},
            }
        )
        assert chained["fallback_models"] == ["g7-chain-2", "g7-mock"], chained
        chain_ask = client.call(
            "agent/ui_command", {"action": "ask", "prompt": "G77 fallback chain"}, 122
        )
        assert chain_ask["result"]["ok"] is True, chain_ask
        chain_state: dict = {}
        deadline = time.time() + 20.0
        while time.time() < deadline:
            chain_state = client.call("agent/ui_state", {}, 123)["result"]
            if chain_state["llm"]["phase"] in {"done", "failed", "idle"}:
                break
            time.sleep(0.1)
        assert chain_state["llm"]["phase"] == "done", chain_state["llm"]
        assert chain_state["llm"]["fallback_used"] is True, chain_state["llm"]
        assert chain_state["llm"]["request_model"] == "g7-mock", chain_state["llm"]
        chain_models = [str(request.get("model", "")) for request in _MockLlmHandler.requests]
        assert chain_models == ["g7-chain-1", "g7-chain-2", "g7-mock"], chain_models
        chain_trace = chain_state["llm"]["trace"]
        assert str(chain_trace[-1].get("model", "")) == "g7-mock", chain_trace
        assert str(chain_trace[-1].get("route", "")) == "fallback", chain_trace
        _MockLlmHandler.fail_models = set()

        # G77: a turn budget stops the next request after a tool round. The
        # tool itself already ran; the model never sees a second request.
        print("G77_STAGE=turn_budget", flush=True)
        _MockLlmHandler.requests = []
        budget_chat = client.call(
            "agent/ui_command", {"action": "new_chat", "title": "G77 turn budget"}, 124
        )["result"]["chat_id"]
        turn_budget = configure_caps(
            {
                "model": "g7-mock",
                "fallback_model": "",
                "fallback_models": [],
                "model_routes": {},
                "input_usd_per_mtok": 0,
                "output_usd_per_mtok": 0,
                "max_turn_cost_usd": 0,
                "max_session_cost_usd": 0,
                "max_turn_tokens": 10,
                "max_session_tokens": 0,
            }
        )
        assert int(turn_budget["max_turn_tokens"]) == 10, turn_budget
        turn_ask = client.call(
            "agent/ui_command", {"action": "ask", "prompt": "G77_TOOL turn budget"}, 125
        )
        assert turn_ask["result"]["ok"] is True, turn_ask
        turn_state: dict = {}
        deadline = time.time() + 20.0
        while time.time() < deadline:
            turn_state = client.call("agent/ui_state", {}, 126)["result"]["llm"]
            if turn_state["phase"] in {"failed", "done", "idle"}:
                break
            time.sleep(0.1)
        assert turn_state["phase"] == "failed", turn_state
        assert turn_state["status"] == "budget_exceeded", turn_state
        assert int(turn_state["cost"]["total_tokens"]) == 15, turn_state["cost"]
        assert len(_MockLlmHandler.requests) == 1, _MockLlmHandler.requests

        # The same chat now has 15 tokens of session history. A session budget
        # blocks the next ask before any HTTP request is made.
        print("G77_STAGE=session_tokens", flush=True)
        configure_caps({"max_turn_tokens": 0, "max_session_tokens": 10})
        session_ask = client.call(
            "agent/ui_command", {"action": "ask", "prompt": "G77 session tokens"}, 127
        )
        assert session_ask["result"]["ok"] is False, session_ask
        assert session_ask["result"]["code"] == "budget_exceeded", session_ask
        session_state = client.call("agent/ui_state", {}, 128)["result"]["llm"]
        assert session_state["status"] == "budget_exceeded", session_state
        assert int(session_state["cost"]["session_total_tokens"]) == 15, session_state["cost"]
        assert len(_MockLlmHandler.requests) == 1, _MockLlmHandler.requests
        client.call(
            "agent/ui_command", {"action": "delete_chat", "chat_id": budget_chat}, 129
        )

        # G77: monetary session budget uses the configured per-million prices.
        print("G77_STAGE=cost_budget", flush=True)
        cost_chat = client.call(
            "agent/ui_command", {"action": "new_chat", "title": "G77 cost budget"}, 130
        )["result"]["chat_id"]
        configure_caps(
            {
                "model": "g7-mock",
                "fallback_model": "",
                "fallback_models": [],
                "model_routes": {},
                "input_usd_per_mtok": 1.0,
                "output_usd_per_mtok": 0.0,
                "max_turn_tokens": 0,
                "max_session_tokens": 0,
                "max_turn_cost_usd": 0,
                "max_session_cost_usd": 0.00001,
            }
        )
        cost_first = client.call(
            "agent/ui_command", {"action": "ask", "prompt": "G77 cost first"}, 131
        )
        assert cost_first["result"]["ok"] is True, cost_first
        cost_state: dict = {}
        deadline = time.time() + 20.0
        while time.time() < deadline:
            cost_state = client.call("agent/ui_state", {}, 132)["result"]["llm"]
            if cost_state["phase"] in {"done", "failed", "idle"}:
                break
            time.sleep(0.1)
        assert cost_state["phase"] == "done", cost_state
        assert float(cost_state["cost"]["session_cost_usd"]) >= 0.00001, cost_state["cost"]
        cost_second = client.call(
            "agent/ui_command", {"action": "ask", "prompt": "G77 cost second"}, 133
        )
        assert cost_second["result"]["ok"] is False, cost_second
        assert cost_second["result"]["code"] == "budget_exceeded", cost_second
        cost_blocked = client.call("agent/ui_state", {}, 134)["result"]["llm"]
        assert cost_blocked["status"] == "budget_exceeded", cost_blocked
        assert bool(cost_blocked["cost"]["budget_exceeded"]) is True, cost_blocked["cost"]
        client.call(
            "agent/ui_command", {"action": "delete_chat", "chat_id": cost_chat}, 135
        )
        configure_caps(
            {
                "model": "g7-mock",
                "fallback_model": "",
                "fallback_models": [],
                "model_routes": {},
                "input_usd_per_mtok": 0,
                "output_usd_per_mtok": 0,
                "max_turn_tokens": 0,
                "max_session_tokens": 0,
                "max_turn_cost_usd": 0,
                "max_session_cost_usd": 0,
            }
        )


        # Reconnect and repeat the handshake: a dropped client must not poison
        # the listener or the authorization state.
        client.close()
        client = Client(_connect(port))
        # The tools/list fast path must not inherit the previous connection's
        # authorization just because the main-thread cache is already warm.
        stale = client.call("tools/list", {}, 9)
        assert stale["error"]["code"] == -32001, stale
        again = client.call("initialize", {"token": TOKEN}, 10)
        assert again["result"]["serverInfo"]["name"] == "godot-agent-v2", again
        ping = client.call("ping", {}, 11)
        assert ping["result"].get("protocol_version") == 1, ping
        assert ping["result"].get("state_schema") == "agent-state/1", ping

        print(f"G7_LOG={log_path}")
        print(f"G7_COMPRESSOR_REQUESTS={len(_MockLlmHandler.compressor_requests)}")
        print("G136_TOOL_GATE=PASS")
        print("G137_MODEL_FALLBACK=PASS")
        print("G138_RATE_LIMIT=PASS")
        print("G77_MODEL_ROUTING=PASS")
        print("G77_BUDGET_POLICY=PASS")
        print("G7_EXTERNAL=PASS")
    finally:
        if client is not None:
            client.close()
        proc.terminate()
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            subprocess.run(["taskkill", "/PID", str(proc.pid), "/T", "/F"], capture_output=True)
        log.close()
        mock_server.shutdown()
        mock_server.server_close()
        mock_thread.join(timeout=5)
        if not keep:
            shutil.rmtree(tmp, ignore_errors=True)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=120.0)
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G7_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    try:
        run_once(args.exe, args.keep, args.timeout)
    except Exception as exc:  # noqa: BLE001 - driver reports the failure
        print(f"G7_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    print("G7_RESULT=PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
