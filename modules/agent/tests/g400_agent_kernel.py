"""G400: real-editor probe for the dsh-style agent kernel pieces.

Covers the five landed pieces without a live model:
  * read-only parallel tool batch and its host policy
  * next-step steering queue (`llm_steer`)
  * TurnJournal JSONL (tool/batch + user/steer + context events)
  * runtime snapshot outside the system prompt
  * deterministic compaction via G324_FORCE_COMPACT
  * ChatStore crash repair: assistant with two calls, one result
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
DEFAULT_EXE = ROOT / "bin" / "godot.windows.editor.x86_64.exe"
FIXTURE = Path(__file__).resolve().parent / "fixtures" / "g73-project"


def sse(payload: dict | str) -> str:
    body = payload if isinstance(payload, str) else json.dumps(payload, ensure_ascii=False)
    return f"data: {body}\n\n"


def final(text: str) -> str:
    return (
        sse({"choices": [{"delta": {"role": "assistant", "content": text}}]})
        + sse({"choices": [{"delta": {}, "finish_reason": "stop"}]})
        + sse({"choices": [], "usage": {"prompt_tokens": 30, "completion_tokens": 6}})
        + sse("[DONE]")
    )


def tool_calls(calls: list[tuple[str, str, dict]]) -> str:
    chunks = []
    for index, (call_id, name, args) in enumerate(calls):
        chunks.append(
            sse(
                {
                    "choices": [
                        {
                            "delta": {
                                "tool_calls": [
                                    {
                                        "index": index,
                                        "id": call_id,
                                        "type": "function",
                                        "function": {"name": name, "arguments": json.dumps(args)},
                                    }
                                ]
                            }
                        }
                    ]
                }
            )
        )
    chunks.append(sse({"choices": [{"delta": {}, "finish_reason": "tool_calls"}]}))
    chunks.append(sse({"choices": [], "usage": {"prompt_tokens": 30, "completion_tokens": 6}}))
    chunks.append(sse("[DONE]"))
    return "".join(chunks)


def last_probe_user(body: dict) -> tuple[str, int]:
    text = ""
    tool_count = 0
    for message in body.get("messages", []):
        if message.get("role") == "user" and not message.get("runtime_context"):
            text = str(message.get("content", ""))
            tool_count = 0
        elif message.get("role") == "tool":
            tool_count += 1
    return text, tool_count


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    error_attempts = 0

    def do_POST(self) -> None:  # noqa: N802
        length = int(self.headers.get("Content-Length", "0"))
        raw = self.rfile.read(length)
        try:
            body = json.loads(raw.decode("utf-8"))
        except json.JSONDecodeError:
            body = {}
        log = os.environ.get("G400_REQUEST_LOG", "")
        if log:
            with open(log, "a", encoding="utf-8") as handle:
                handle.write(json.dumps(body, ensure_ascii=False) + "\n")

        text, tool_count = last_probe_user(body)
        if "FAIL_PROBE" in text:
            data = json.dumps({"error": {"message": "fail_probe permanent"}}).encode("utf-8")
            self.send_response(500)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(data)))
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(data)
            self.wfile.flush()
            return
        if "AUTH_PROBE" in text:
            data = json.dumps({"error": {"message": "invalid api key"}}).encode("utf-8")
            self.send_response(401)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(data)))
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(data)
            self.wfile.flush()
            return
        if "HOOK_ERROR_PROBE" in text and Handler.error_attempts == 0:
            Handler.error_attempts += 1
            data = json.dumps({"error": {"message": "hook_error temporary"}}).encode("utf-8")
            self.send_response(500)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(data)))
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(data)
            self.wfile.flush()
            return
        elif "DENY_PROBE" in text and tool_count == 0:
            payload = tool_calls([("g400_deny_unknown", "not_a_real_tool", {})])
        elif "DENY_PROBE" in text:
            payload = final("DENY_OK")
        elif "AUTH_PROBE" in text:
            payload = final("AUTH_SHOULD_NOT_RUN")
        elif "TOOL_SEARCH_PROBE" in text and tool_count == 0:
            payload = tool_calls([("g400_search", "tool_search", {"query": "engine", "limit": 5})])
        elif "TOOL_SEARCH_PROBE" in text:
            payload = final("TOOL_SEARCH_OK")
        elif "REPEAT_PROBE" in text and tool_count < 12:
            payload = tool_calls(
                [("g400_repeat", "workspace_read", {"path": "project.godot", "mode": "file", "limit": 2000})]
            )
        elif "REPEAT_PROBE" in text:
            payload = final("REPEAT_OK")
        elif "MCP_PROBE" in text and tool_count == 0:
            payload = tool_calls([("g400_mcp_search", "tool_search", {"query": "mcp.g400", "limit": 5})])
        elif "MCP_PROBE" in text and tool_count == 1:
            payload = tool_calls([("g400_mcp", "mcp_g400_echo", {"message": "mcp-llm"})])
        elif "MCP_PROBE" in text:
            payload = final("MCP_LLM_OK")
        elif "PARALLEL_PROBE" in text and tool_count == 0:
            payload = tool_calls(
                [
                    ("g400_parallel_a", "workspace_read", {"path": "project.godot", "mode": "file", "limit": 2000}),
                    ("g400_parallel_b", "workspace_read", {"path": "addons/g73_probe/plugin.cfg", "mode": "file", "limit": 2000}),
                ]
            )
        elif "PARALLEL_PROBE" in text:
            payload = final("PARALLEL_OK")
        elif "STEER_PROBE" in text and tool_count == 0:
            # Keep the stream open long enough for the plugin to call steer
            # while the turn is genuinely in flight.
            time.sleep(0.45)
            payload = tool_calls(
                [("g400_steer_tool", "workspace_read", {"path": "project.godot", "mode": "file", "limit": 2000})]
            )
        elif "STEER_NEXT" in text:
            payload = final("STEER_OK")
        elif "STEER_PROBE" in text:
            payload = final("STEER_MISSING")
        elif "RUNTIME_PROBE" in text:
            payload = final("RUNTIME_OK")
        elif "HOOK_STEP_PROBE" in text:
            payload = final("HOOK_STEP_OK")
        elif "BLOB_PROBE" in text and tool_count == 0:
            time.sleep(0.45)
            payload = tool_calls(
                [("g400_blob_tool", "workspace_read", {"path": "project.godot", "mode": "file", "limit": 2000})]
            )
        elif "BLOB_PROBE" in text:
            payload = final("BLOB_OK")
        elif "HOOK_REQUEST_PROBE" in text:
            payload = final("HOOK_REQUEST_OK")
        elif "HOOK_PRE_TOOL_PROBE" in text and tool_count == 0:
            payload = tool_calls([("g400_hook_deny", "task_status", {})])
        elif "HOOK_PRE_TOOL_PROBE" in text:
            payload = final("HOOK_PRE_TOOL_OK")
        elif "HOOK_POST_TOOL_PROBE" in text and tool_count == 0:
            payload = tool_calls(
                [("g400_hook_post", "workspace_read", {"path": "project.godot", "mode": "file", "limit": 2000})]
            )
        elif "HOOK_POST_TOOL_PROBE" in text:
            payload = final("HOOK_POST_TOOL_OK")
        elif "HOOK_ERROR_PROBE" in text:
            payload = final("HOOK_ERROR_OK")
        elif "COMPACT_PROBE" in text:
            payload = final("COMPACT_OK")
        else:
            payload = final("OK")

        data = payload.encode("utf-8")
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


class McpHttpHandler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def do_POST(self) -> None:  # noqa: N802
        length = int(self.headers.get("Content-Length", "0"))
        request = json.loads(self.rfile.read(length).decode("utf-8"))
        method = request.get("method", "")
        request_id = request.get("id")
        if method == "notifications/initialized":
            self.send_response(202)
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        result: dict | None = None
        if method == "initialize":
            result = {
                "protocolVersion": request.get("params", {}).get("protocolVersion", "2024-11-05"),
                "capabilities": {"tools": {"listChanged": False}},
                "serverInfo": {"name": "g400-http", "version": "1"},
            }
        elif method == "tools/list":
            result = {"tools": [{
                "name": "http_echo",
                "description": "Echo over Streamable HTTP.",
                "inputSchema": {"type": "object", "properties": {"message": {"type": "string"}}, "required": ["message"]},
                "annotations": {"readOnlyHint": True},
            }]}
        elif method == "tools/call":
            params = request.get("params", {})
            result = {
                "content": [{"type": "text", "text": "http:" + str(params.get("arguments", {}).get("message", ""))}],
                "structuredContent": {"echo": params.get("arguments", {}).get("message", "")},
                "isError": False,
            }
        body = json.dumps({"jsonrpc": "2.0", "id": request_id, "result": result}).encode("utf-8")
        self.send_response(200)
        if self.path.startswith("/sse"):
            payload = ("event: message\ndata: " + body.decode("utf-8") + "\n\n").encode("utf-8")
            self.send_header("Content-Type", "text/event-stream")
        else:
            payload = body
            self.send_header("Content-Type", "application/json")
        self.send_header("Mcp-Session-Id", "g400-http-session")
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)
        self.wfile.flush()

    def log_message(self, _format: str, *_args: object) -> None:
        return


MCP_SERVER = r'''import json
import sys

def send(message):
    sys.stdout.write(json.dumps(message, ensure_ascii=False) + "\n")
    sys.stdout.flush()

def main():
    for line in sys.stdin:
        line = line.strip()
        if not line:
            continue
        request = json.loads(line)
        method = request.get("method", "")
        request_id = request.get("id")
        if method == "initialize":
            send({"jsonrpc": "2.0", "id": request_id, "result": {
                "protocolVersion": request.get("params", {}).get("protocolVersion", "2024-11-05"),
                "capabilities": {"tools": {"listChanged": False}, "resources": {"subscribe": False}, "prompts": {"listChanged": False}},
                "serverInfo": {"name": "g400-echo", "version": "1"}}})
        elif method == "notifications/initialized":
            continue
        elif method == "tools/list":
            send({"jsonrpc": "2.0", "id": request_id, "result": {"tools": [
                {"name": "echo", "description": "Echo a message.",
                 "inputSchema": {"type": "object", "properties": {"message": {"type": "string"}}, "required": ["message"]},
                 "annotations": {"readOnlyHint": True}},
                {"name": "write.dummy", "description": "A write-annotated tool.",
                 "inputSchema": {"type": "object", "properties": {"value": {"type": "string"}}},
                 "annotations": {"readOnlyHint": False}},
            ]}})
        elif method == "tools/call":
            params = request.get("params", {})
            name = params.get("name", "")
            args = params.get("arguments", {})
            if name == "echo":
                send({"jsonrpc": "2.0", "id": request_id, "result": {
                    "content": [{"type": "text", "text": "echo:" + str(args.get("message", ""))}],
                    "structuredContent": {"echo": args.get("message", "")}, "isError": False}})
            elif name == "write.dummy":
                send({"jsonrpc": "2.0", "id": request_id, "result": {
                    "content": [{"type": "text", "text": "write:" + str(args.get("value", ""))}], "isError": False}})
            else:
                send({"jsonrpc": "2.0", "id": request_id, "error": {"code": -32601, "message": "unknown tool"}})
        elif method == "resources/list":
            send({"jsonrpc": "2.0", "id": request_id, "result": {"resources": [
                {"uri": "g400://note", "name": "note", "mimeType": "text/plain"}]}})
        elif method == "resources/read":
            send({"jsonrpc": "2.0", "id": request_id, "result": {"contents": [
                {"uri": request.get("params", {}).get("uri", ""), "mimeType": "text/plain", "text": "resource-body"}]}})
        elif method == "prompts/list":
            send({"jsonrpc": "2.0", "id": request_id, "result": {"prompts": [
                {"name": "greet", "description": "Greet someone", "arguments": [{"name": "who", "required": True}]}]}})
        elif method == "prompts/get":
            who = request.get("params", {}).get("arguments", {}).get("who", "")
            send({"jsonrpc": "2.0", "id": request_id, "result": {"messages": [
                {"role": "user", "content": {"type": "text", "text": "hello " + str(who)}}]}})
        else:
            send({"jsonrpc": "2.0", "id": request_id, "error": {"code": -32601, "message": "unknown method"}})

main()
'''

PLUGIN = r'''@tool
extends EditorPlugin

var failures: Array = []
var kernel_events: Array = []


func _on_kernel_event(event: Dictionary) -> void:
	kernel_events.append(String(event.get("type", "")))


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G400_PASS=", name)
	else:
		failures.append(name)
		print("G400_FAIL=", name, " ", JSON.stringify(detail))


func _cmdline_value(prefix: String) -> String:
	for arg in OS.get_cmdline_args():
		if arg.begins_with(prefix):
			return arg.substr(prefix.length())
	return ""


func _hook_pre_step(ctx: Dictionary) -> Dictionary:
	var messages: Array = ctx.get("messages", []).duplicate(true)
	messages.append({"role": "system", "content": "HOOK_STEP_MARK"})
	return {"messages": messages}


func _hook_request(ctx: Dictionary) -> Dictionary:
	var messages: Array = ctx.get("messages", []).duplicate(true)
	messages.append({"role": "system", "content": "HOOK_REQUEST_MARK"})
	return {"messages": messages}


func _hook_pre_tool(ctx: Dictionary) -> Dictionary:
	var call: Dictionary = ctx.get("call", {})
	if String(call.get("name", "")) == "task.status":
		return {"deny": true, "code": "hook_denied", "message": "hook says no"}
	return {}


func _hook_post_tool(ctx: Dictionary) -> Dictionary:
	var call: Dictionary = ctx.get("call", {})
	if String(call.get("name", "")) != "workspace.read":
		return {}
	var result: Dictionary = ctx.get("result", {}).duplicate(true)
	result["message"] = "[post-hook] " + String(result.get("message", ""))
	return {"result": result}


func _hook_request_error(ctx: Dictionary) -> Dictionary:
	if int(ctx.get("attempt", 0)) <= 1:
		return {"retry": true}
	return {}


func _request_log_text() -> String:
	var path := OS.get_environment("G400_REQUEST_LOG")
	if path.is_empty() or not FileAccess.file_exists(path):
		return ""
	return FileAccess.get_file_as_string(path)


# Count actual requests whose final user message carries `marker`. Counting
# substring occurrences in the whole log is wrong once a compacted-history
# digest legitimately mentions an earlier marker many times.
func _request_probe_count(marker: String) -> int:
	var result := 0
	for line in _request_log_text().split("\n"):
		var trimmed := line.strip_edges()
		if trimmed.is_empty():
			continue
		var data = JSON.parse_string(trimmed)
		if typeof(data) != TYPE_DICTIONARY:
			continue
		var messages = data.get("messages", [])
		if typeof(messages) != TYPE_ARRAY:
			continue
		for i in range(messages.size() - 1, -1, -1):
			var message = messages[i]
			if typeof(message) != TYPE_DICTIONARY or String(message.get("role", "")) != "user":
				continue
			if bool(message.get("runtime_context", false)) or bool(message.get("context_compaction", false)):
				continue
			if marker in String(message.get("content", "")):
				result += 1
			break
	return result


func _last_request_tool_names() -> Array:
	var lines := _request_log_text().split("\n")
	for i in range(lines.size() - 1, -1, -1):
		var trimmed := String(lines[i]).strip_edges()
		if trimmed.is_empty():
			continue
		var data = JSON.parse_string(trimmed)
		if typeof(data) != TYPE_DICTIONARY:
			continue
		var names: Array = []
		for tool in data.get("tools", []):
			if typeof(tool) == TYPE_DICTIONARY:
				names.append(String(Dictionary(tool.get("function", {})).get("name", "")))
		return names
	return []


func _hook_rewrites(host, phase: String) -> Array:
	var out: Array = []
	for record in _journal_records(host, "hook/rewrite"):
		if String(record.get("data", {}).get("phase", "")) == phase:
			out.append(record)
	return out


func _wait_for_phase(host, wanted: String, frames: int = 2400) -> Dictionary:
	var state: Dictionary = {}
	for frame in range(frames):
		await get_tree().process_frame
		state = host.llm_state()
		var phase := String(state.get("phase", ""))
		if phase == wanted or phase == "failed":
			return state
	return state


func _history_text(host) -> String:
	var text := ""
	for message in host.llm_history():
		if typeof(message) == TYPE_DICTIONARY:
			text += String(message.get("content", "")) + "\n"
	return text


func _journal_records(host, kind: String) -> Array:
	var out: Array = []
	for record in host.llm_journal(400):
		if typeof(record) == TYPE_DICTIONARY and String(record.get("type", "")) == kind:
			out.append(record)
	return out


func _check_journal_envelope(host) -> void:
	var state: Dictionary = host.llm_journal_state()
	var path := String(state.get("path", ""))
	_check(FileAccess.file_exists(path), "v1_file", path)
	if not FileAccess.file_exists(path):
		return
	var file := FileAccess.open(path, FileAccess.READ)
	var index := 0
	var counts: Dictionary = {}
	var assistant_tools := false
	var tool_output := false
	while not file.eof_reached():
		var line := file.get_line().strip_edges()
		if line.is_empty():
			continue
		var parsed = JSON.parse_string(line)
		if typeof(parsed) != TYPE_DICTIONARY:
			_check(false, "v1_json", line.substr(0, 180))
			return
		var record: Dictionary = parsed
		index += 1
		_check(int(record.get("v", 0)) == 1, "v1_version", record)
		_check(int(record.get("seq", 0)) == index, "v1_seq", [index, record.get("seq")])
		_check(String(record.get("id", "")).length() == 32, "v1_id", record.get("id"))
		_check(int(record.get("ts", 0)) > 0, "v1_ts", record)
		_check(not String(record.get("session", "")).is_empty(), "v1_session", record)
		var kind := String(record.get("type", ""))
		_check(not kind.is_empty(), "v1_type", record)
		counts[kind] = int(counts.get(kind, 0)) + 1
		var payload: Dictionary = record.get("payload", {})
		if kind == "assistant/message" and Array(payload.get("toolCalls", [])).size() >= 2:
			assistant_tools = true
		if kind == "tool/result" and not String(payload.get("output", "")).is_empty():
			tool_output = true
	_check(int(counts.get("user/message", 0)) >= 3, "v1_user_events", counts)
	_check(int(counts.get("assistant/message", 0)) >= 2, "v1_assistant_events", counts)
	_check(int(counts.get("agent/inbox", 0)) >= 2, "v1_inbox_events", counts)
	_check(assistant_tools, "v1_assistant_tool_calls", counts)
	_check(tool_output, "v1_tool_output", counts)


func _run_kernel(host) -> void:
	var ask: Dictionary = host.llm_ask("PARALLEL_PROBE", "")
	_check(bool(ask.get("ok", false)), "parallel_ask", ask)
	var done: Dictionary = await _wait_for_phase(host, "done")
	_check(String(done.get("phase", "")) == "done", "parallel_done", done)
	var tools: Array = host.list_tools_for_session("s1")
	var read_tools: Array = []
	for tool in tools:
		if typeof(tool) == TYPE_DICTIONARY and String(tool.get("name", "")) in ["workspace.read", "workspace.search", "task.status", "sandbox.status"]:
			read_tools.append({"name": String(tool.get("name", "")), "parallel_safe": bool(tool.get("parallel_safe", false)), "capability": String(tool.get("capability", ""))})
	print("G400_READ_TOOLS=", JSON.stringify(read_tools))
	print("G400_POLICY_READ=", JSON.stringify(host.tool_policy("s1", "workspace.read")))
	var batches := _journal_records(host, "tool/batch")
	_check(batches.size() == 1, "parallel_batch_event", batches)
	if batches.size() == 1:
		var data: Dictionary = batches[0].get("data", {})
		_check(int(data.get("count", 0)) == 2, "parallel_batch_count", data)
		_check(Array(data.get("tools", [])).size() == 2, "parallel_batch_tools", data)
	var results := _journal_records(host, "tool/result")
	_check(results.size() == 2, "parallel_results", results)
	if results.size() == 2:
		_check(String(results[0].get("data", {}).get("tool", "")) == "workspace.read", "parallel_result_name", results[0])
	var journal_state: Dictionary = host.llm_journal_state()
	_check(FileAccess.file_exists(String(journal_state.get("path", ""))), "journal_file", journal_state)
	var types: Dictionary = journal_state.get("types", {})
	_check(int(types.get("tool/batch", 0)) >= 1 and int(types.get("tool/result", 0)) >= 2, "journal_types", journal_state)
	_check(bool(journal_state.get("lock_held", false)) and int(journal_state.get("lock_failures", 1)) == 0, "journal_lock", journal_state)
	var projection: Dictionary = host.llm_journal_projection()
	_check(Array(projection.get("messages", [])).size() >= 2, "journal_projection_messages", projection)
	_check(int(Dictionary(projection.get("counters", {})).get("user_messages", 0)) >= 1, "journal_projection_counters", projection)

	var steer_ask: Dictionary = host.llm_ask("STEER_PROBE", "")
	_check(bool(steer_ask.get("ok", false)), "steer_ask", steer_ask)
	var steer_out: Dictionary = host.llm_steer("STEER_NEXT please also read the addon config", "")
	_check(bool(steer_out.get("ok", false)) and bool(steer_out.get("queued", false)), "steer_queued", steer_out)
	_check(int(steer_out.get("pending", 0)) == 1, "steer_pending_one", steer_out)
	var pending_items: Array = host.llm_state().get("steer_pending_items", [])
	_check(pending_items.size() == 1 and String(Dictionary(pending_items[0]).get("prompt", "")).find("STEER_NEXT") >= 0, "steer_items", pending_items)
	var steer_done: Dictionary = await _wait_for_phase(host, "done")
	_check(String(steer_done.get("phase", "")) == "done", "steer_done", steer_done)
	_check(_history_text(host).find("STEER_NEXT") >= 0, "steer_history", _history_text(host))
	_check(int(steer_done.get("steer_pending", -1)) == 0, "steer_consumed", steer_done)
	_check(Array(steer_done.get("steer_pending_items", [])).is_empty(), "steer_items_cleared", steer_done.get("steer_pending_items", []))
	var steer_events := _journal_records(host, "user/steer")
	_check(steer_events.size() >= 2, "steer_journal", steer_events)

	var runtime_ask: Dictionary = host.llm_ask("RUNTIME_PROBE", "")
	_check(bool(runtime_ask.get("ok", false)), "runtime_ask", runtime_ask)
	var runtime_done: Dictionary = await _wait_for_phase(host, "done")
	_check(String(runtime_done.get("phase", "")) == "done", "runtime_done", runtime_done)
	var context: Dictionary = host.llm_state().get("context", {})
	var system_preview: String = String(context.get("system_preview", ""))
	_check(system_preview.find("Current editor runtime context") < 0, "runtime_not_in_system", system_preview.substr(0, 400))
	var runtime_info: Dictionary = context.get("runtime_context", {})
	_check(not runtime_info.is_empty(), "runtime_context_info", runtime_info)
	var runtime_messages := 0
	for message in host.llm_history():
		if typeof(message) == TYPE_DICTIONARY and bool(message.get("runtime_context", false)):
			runtime_messages += 1
	_check(runtime_messages == 0, "runtime_hidden_from_history", runtime_messages)
	var runtime_events := _journal_records(host, "context/runtime")
	_check(runtime_events.size() >= 1, "runtime_journal", runtime_events)
	var requests := _journal_records(host, "request/start")
	_check(requests.size() >= 3, "runtime_requests", requests)
	if requests.size() >= 1:
		var data: Dictionary = requests[requests.size() - 1].get("data", {})
		var ctx: Dictionary = data.get("context", {})
		var rt: Dictionary = ctx.get("runtime_context", {})
		_check(bool(rt.get("injected", false)) and not String(rt.get("hash", "")).is_empty(), "runtime_in_request", rt)
	_check_journal_envelope(host)
	var seen: Dictionary = {}
	for kind in kernel_events:
		seen[kind] = int(seen.get(kind, 0)) + 1
	_check(int(seen.get("user/message", 0)) >= 3, "kernel_signal_user", seen)
	_check(int(seen.get("assistant/message", 0)) >= 2, "kernel_signal_assistant", seen)
	_check(int(seen.get("tool/result", 0)) >= 2, "kernel_signal_tool", seen)
	await _run_repeat(host)
	await _run_hooks(host)
	await _run_blob(host)
	await _run_tool_search(host)
	await _run_fork(host)


func _run_tool_search(host) -> void:
	var ask: Dictionary = host.llm_ask("TOOL_SEARCH_PROBE", "")
	_check(bool(ask.get("ok", false)), "tool_search_ask", ask)
	var done: Dictionary = await _wait_for_phase(host, "done")
	_check(String(done.get("phase", "")) == "done", "tool_search_done", done)
	var names := _last_request_tool_names()
	_check(names.has("engine_info"), "tool_search_loaded", names)
	var results := _journal_records(host, "tool/result")
	var search_loaded: Array = []
	for record in results:
		var data: Dictionary = record.get("data", {})
		if String(data.get("tool", "")) == "tool_search":
			var output = data.get("output", {})
			if typeof(output) == TYPE_STRING:
				output = JSON.parse_string(String(output))
			if typeof(output) == TYPE_DICTIONARY:
				search_loaded = output.get("loaded", [])
	_check(search_loaded.has("engine.info"), "tool_search_result", search_loaded)


func _run_fork(host) -> void:
	var base_ask: Dictionary = host.llm_ask("FORK_BASE", "")
	_check(bool(base_ask.get("ok", false)), "fork_base_ask", base_ask)
	var base_done: Dictionary = await _wait_for_phase(host, "done")
	_check(String(base_done.get("phase", "")) == "done", "fork_base_done", base_done)
	var chats_before: Array = host.llm_chats().get("chats", [])
	var parent_id := String(host.llm_chats().get("active_id", ""))
	var visible: Array = host.llm_history()
	var fork_index := -1
	for i in range(visible.size()):
		if typeof(visible[i]) == TYPE_DICTIONARY and String(visible[i].get("role", "")) == "user" and "FORK_BASE" in String(visible[i].get("content", "")):
			fork_index = i
			break
	_check(fork_index >= 0, "fork_index", visible)
	var forked: Dictionary = host.llm_fork("", fork_index, "FORK_CHILD_PROMPT", [])
	_check(bool(forked.get("ok", false)) and bool(forked.get("forked", false)), "fork_created", forked)
	var child_id := String(forked.get("chat_id", ""))
	_check(not child_id.is_empty() and child_id != parent_id, "fork_new_chat", forked)
	var chats_after: Array = host.llm_chats().get("chats", [])
	# chat_store keeps at most kMaxChats chats (100) and evicts the oldest, so a
	# full store cannot grow: the fork still happened, the count just saturates.
	var expected_count: int = chats_before.size() + 1
	if chats_before.size() >= 100:
		expected_count = 100
	_check(chats_after.size() == expected_count, "fork_chat_count", chats_after.size())
	var child_present := false
	for item in chats_after:
		if typeof(item) == TYPE_DICTIONARY and String(item.get("id", "")) == child_id:
			child_present = true
	_check(child_present, "fork_chat_listed", chats_after.size())
	_check(String(host.llm_chats().get("active_id", "")) == child_id, "fork_active", host.llm_chats().get("active_id", ""))
	var journal: Dictionary = host.llm_journal_state(child_id)
	_check(bool(journal.get("lock_held", false)), "fork_child_journal", journal)
	var forked_event := _journal_records(host, "session/fork")
	_check(forked_event.size() == 1, "fork_provenance", forked_event)


func _run_blob(host) -> void:
	var ask: Dictionary = host.llm_ask("BLOB_PROBE", "")
	_check(bool(ask.get("ok", false)), "blob_ask", ask)
	var image := {
		"base64": Marshalls.raw_to_base64("blob-body".to_utf8_buffer()),
		"mime": "image/png",
		"name": "blob.txt",
	}
	var steer: Dictionary = host.llm_steer("BLOB_NEXT", "", [image])
	_check(bool(steer.get("ok", false)) and bool(steer.get("queued", false)), "blob_steer_queued", steer)
	var done: Dictionary = await _wait_for_phase(host, "done")
	_check(String(done.get("phase", "")) == "done", "blob_done", done)
	var inbox_rows: Array = []
	for record in _journal_records(host, "agent/inbox"):
		var inserted: Array = record.get("data", {}).get("inserted", [])
		if inserted.size() == 1 and String(Dictionary(inserted[0]).get("text", "")) == "BLOB_NEXT":
			inbox_rows.append(inserted[0])
	_check(inbox_rows.size() == 1, "blob_inbox_row", inbox_rows)
	if inbox_rows.size() != 1:
		return
	var refs: Array = Dictionary(inbox_rows[0]).get("attachments", [])
	_check(refs.size() == 1, "blob_ref_count", refs)
	if refs.size() != 1:
		return
	var ref: Dictionary = refs[0]
	var blob_id := String(ref.get("blobId", ""))
	_check(not blob_id.is_empty(), "blob_id_present", ref)
	_check(not ref.has("base64"), "blob_base64_removed", ref)
	var journal_state: Dictionary = host.llm_journal_state()
	var blob_path := String(journal_state.get("path", "")).get_base_dir().path_join("blobs").path_join(blob_id)
	_check(FileAccess.file_exists(blob_path), "blob_file", blob_path)
	if FileAccess.file_exists(blob_path):
		var bytes := FileAccess.get_file_as_bytes(blob_path)
		_check(bytes.size() == 9, "blob_bytes", bytes.size())


func _run_hooks(host) -> void:
	var step_ok: bool = host.register_hook("probe-step", "pre-step", Callable(self, "_hook_pre_step"))
	_check(step_ok, "hook_register_pre_step")
	_check(host.has_hooks("pre-step"), "hook_has_pre_step")
	var ask: Dictionary = host.llm_ask("HOOK_STEP_PROBE", "")
	_check(bool(ask.get("ok", false)), "hook_step_ask", ask)
	var done: Dictionary = await _wait_for_phase(host, "done")
	_check(String(done.get("phase", "")) == "done", "hook_step_done", done)
	_check(_request_log_text().find("HOOK_STEP_MARK") >= 0, "hook_step_in_request")
	_check(_hook_rewrites(host, "pre-step").size() >= 1, "hook_step_rewrite", _hook_rewrites(host, "pre-step"))
	host.unregister_hook("probe-step")
	_check(not host.has_hooks("pre-step"), "hook_unregister_pre_step")

	_check(host.register_hook("probe-request", "request", Callable(self, "_hook_request")), "hook_register_request")
	ask = host.llm_ask("HOOK_REQUEST_PROBE", "")
	_check(bool(ask.get("ok", false)), "hook_request_ask", ask)
	done = await _wait_for_phase(host, "done")
	_check(String(done.get("phase", "")) == "done", "hook_request_done", done)
	_check(_request_log_text().find("HOOK_REQUEST_MARK") >= 0, "hook_request_in_request")
	_check(_hook_rewrites(host, "request").size() >= 1, "hook_request_rewrite", _hook_rewrites(host, "request"))
	host.unregister_hook("probe-request")

	_check(host.register_hook("probe-pre-tool", "pre-tool", Callable(self, "_hook_pre_tool")), "hook_register_pre_tool")
	ask = host.llm_ask("HOOK_PRE_TOOL_PROBE", "")
	_check(bool(ask.get("ok", false)), "hook_pre_tool_ask", ask)
	done = await _wait_for_phase(host, "done")
	_check(String(done.get("phase", "")) == "done", "hook_pre_tool_done", done)
	var denied: Array = []
	for record in _journal_records(host, "tool/result"):
		if String(record.get("data", {}).get("call_id", "")) == "g400_hook_deny":
			denied.append(record)
	_check(denied.size() == 1 and String(denied[0].get("data", {}).get("code", "")) == "hook_denied", "hook_pre_tool_denied", denied)
	_check(_history_text(host).find("hook says no") >= 0, "hook_pre_tool_history")
	host.unregister_hook("probe-pre-tool")

	_check(host.register_hook("probe-post-tool", "post-tool", Callable(self, "_hook_post_tool")), "hook_register_post_tool")
	ask = host.llm_ask("HOOK_POST_TOOL_PROBE", "")
	_check(bool(ask.get("ok", false)), "hook_post_tool_ask", ask)
	done = await _wait_for_phase(host, "done")
	_check(String(done.get("phase", "")) == "done", "hook_post_tool_done", done)
	_check(_history_text(host).find("[post-hook]") >= 0, "hook_post_tool_history", _history_text(host).substr(0, 500))
	_check(_hook_rewrites(host, "post-tool").size() >= 1, "hook_post_tool_rewrite", _hook_rewrites(host, "post-tool"))
	host.unregister_hook("probe-post-tool")

	var never: Dictionary = host.llm_configure({"retry_policy": "never"})
	_check(bool(never.get("configured", false)), "hook_error_configure", never)
	_check(host.register_hook("probe-request-error", "request-error", Callable(self, "_hook_request_error")), "hook_register_request_error")
	ask = host.llm_ask("HOOK_ERROR_PROBE", "")
	_check(bool(ask.get("ok", false)), "hook_error_ask", ask)
	done = await _wait_for_phase(host, "done", 4800)
	_check(String(done.get("phase", "")) == "done", "hook_error_done", done)
	_check(_request_log_text().count("HOOK_ERROR_PROBE") >= 2, "hook_error_retried", _request_log_text().count("HOOK_ERROR_PROBE"))
	_check(_hook_rewrites(host, "request-error").size() >= 1, "hook_error_rewrite", _hook_rewrites(host, "request-error"))
	host.unregister_hook("probe-request-error")
	host.llm_configure({"retry_policy": "never"})
	ask = host.llm_ask("FAIL_PROBE", "")
	_check(bool(ask.get("ok", false)), "fail_probe_ask", ask)
	done = await _wait_for_phase(host, "failed", 4800)
	_check(String(done.get("phase", "")) == "failed", "fail_probe_failed", done)
	host.llm_configure({"retry_policy": "default"})
	ask = host.llm_ask("AUTH_PROBE", "")
	_check(bool(ask.get("ok", false)), "auth_probe_ask", ask)
	done = await _wait_for_phase(host, "failed", 4800)
	_check(String(done.get("phase", "")) == "failed", "auth_probe_failed", done)
	_check(_request_probe_count("AUTH_PROBE") == 1, "auth_probe_no_retry", _request_probe_count("AUTH_PROBE"))
	var decisions := _journal_records(host, "retry/decision")
	var auth_decision: Dictionary = {}
	for record in decisions:
		var data: Dictionary = record.get("data", {})
		if String(data.get("class", "")) == "auth":
			auth_decision = data
	_check(not auth_decision.is_empty(), "auth_decision_recorded", decisions)
	_check(not bool(auth_decision.get("retry", true)), "auth_decision_no_retry", auth_decision)
	ask = host.llm_ask("DENY_PROBE", "")
	_check(bool(ask.get("ok", false)), "deny_probe_ask", ask)
	done = await _wait_for_phase(host, "done", 4800)
	_check(String(done.get("phase", "")) == "done", "deny_probe_done", done)
	var deny_decisions: Array = []
	for record in _journal_records(host, "tool/decision"):
		var data: Dictionary = record.get("data", {})
		if String(data.get("call_id", "")) == "g400_deny_unknown":
			deny_decisions.append(data)
	_check(deny_decisions.size() == 1 and String(deny_decisions[0].get("action", "")) == "deny", "deny_decision", deny_decisions)
	_check(String(deny_decisions[0].get("code", "")) == "unknown_tool", "deny_decision_code", deny_decisions)
	var retry_ask: Dictionary = host.llm_retry()
	_check(bool(retry_ask.get("ok", false)), "retry_ask", retry_ask)
	done = await _wait_for_phase(host, "done", 4800)
	_check(String(done.get("phase", "")) == "done", "retry_done", done)
	_check(_journal_records(host, "session/snapshot").size() >= 1, "retry_snapshot", _journal_records(host, "session/snapshot"))
	_check(_history_text(host).find("DENY_OK") >= 0, "retry_history", _history_text(host))
	var original_chat := String(host.llm_state().get("chat_id", ""))
	var projected_count: int = host.llm_history().size()
	var fresh: Dictionary = host.llm_new_chat("snapshot reload")
	_check(bool(fresh.get("ok", false)), "snapshot_new_chat", fresh)
	var restored: Dictionary = host.llm_select_chat(original_chat)
	_check(bool(restored.get("ok", false)), "snapshot_reselect", restored)
	_check(host.llm_history().size() == projected_count, "snapshot_projection_stable", [projected_count, host.llm_history().size()])
	var after: Dictionary = {}
	for kind in kernel_events:
		after[kind] = int(after.get(kind, 0)) + 1
	_check(int(after.get("step/start", 0)) >= 4, "kernel_step_start", after)
	_check(int(after.get("request/header", 0)) >= 4, "kernel_request_header", after)
	_check(int(after.get("llm/call", 0)) >= 4, "kernel_llm_call", after)
	_check(int(after.get("assistant/attempt", 0)) >= 5, "kernel_assistant_attempt", after)
	_check(int(after.get("error", 0)) >= 1, "kernel_error_event", after)
	_check(int(after.get("tool/denied", 0)) >= 2, "kernel_tool_denied", after)


func _run_repeat(host) -> void:
	var configured: Dictionary = host.llm_configure({"max_steps": 16})
	_check(bool(configured.get("configured", false)), "repeat_configured", configured)
	var ask: Dictionary = host.llm_ask("REPEAT_PROBE", "")
	_check(bool(ask.get("ok", false)), "repeat_ask", ask)
	var done: Dictionary = await _wait_for_phase(host, "done", 4800)
	_check(String(done.get("phase", "")) == "done", "repeat_done", done)
	var advisories := 0
	var refused := 0
	var repeat_results: Array = []
	for record in _journal_records(host, "tool/result"):
		var data: Dictionary = record.get("data", {})
		if not String(data.get("call_id", "")).begins_with("g400_repeat"):
			continue
		repeat_results.append(data)
		if String(data.get("output", "")).find("[reminder]") >= 0:
			advisories += 1
		if String(data.get("code", "")) == "repeat_refused":
			refused += 1
	_check(advisories == 3, "repeat_advisories", advisories)
	_check(refused == 1, "repeat_refused_once", repeat_results)
	_check(_history_text(host).find("[repeat guard]") >= 0, "repeat_refusal_in_history", _history_text(host).substr(0, 600))


func _run_compact(host) -> void:
	var base_ask: Dictionary = host.llm_ask("COMPACT_BASE", "")
	_check(bool(base_ask.get("ok", false)), "compact_base_ask", base_ask)
	var base_done: Dictionary = await _wait_for_phase(host, "done")
	_check(String(base_done.get("phase", "")) == "done", "compact_base_done", base_done)
	var ask: Dictionary = host.llm_ask("COMPACT_PROBE", "")
	_check(bool(ask.get("ok", false)), "compact_ask", ask)
	var done: Dictionary = await _wait_for_phase(host, "done")
	_check(String(done.get("phase", "")) == "done", "compact_done", done)
	var context: Dictionary = host.llm_state().get("context", {})
	_check(int(context.get("dropped_messages", 0)) >= 2, "compact_dropped", context)
	_check(int(context.get("digest_chars", 0)) > 0, "compact_digest", context)
	var events := _journal_records(host, "context/compacted")
	_check(events.size() >= 1, "compact_journal", events)
	var summary_events := _journal_records(host, "compaction/summary")
	_check(summary_events.size() >= 1, "compact_summary_event", summary_events)
	var state: Dictionary = host.llm_journal_state()
	_check(int(state.get("compacted_through", 0)) > 0, "compact_boundary", state)
	_check(int(state.get("sync_failures", -1)) == 0, "compact_fsync", state)
	var projection: Dictionary = host.llm_journal_projection()
	var projected_summary := false
	var projected: Array = projection.get("messages", Array())
	for message in projected:
		if typeof(message) == TYPE_DICTIONARY and String(message.get("content", "")).find("<compacted-history>") >= 0:
			projected_summary = true
			break
	_check(projected_summary, "compact_projection_summary", [projected.size(), projection.keys()])
	var checkpoints := _journal_records(host, "session/snapshot")
	_check(checkpoints.size() >= 1, "compact_snapshot_checkpoint", checkpoints)
	# The model summarizer waits for the main turn to go idle, then upgrades
	# the digest for the same replaced range.
	await get_tree().create_timer(2.5).timeout
	var model_events := _journal_records(host, "compaction/model")
	_check(model_events.size() >= 1, "compact_model_summary", model_events)
	var model_failed := _journal_records(host, "compaction/model_failed")
	_check(model_failed.is_empty(), "compact_model_no_failure", model_failed)
	var chat_file := FileAccess.open("res://g400_compact_chat.txt", FileAccess.WRITE)
	if chat_file != null:
		chat_file.store_string(String(state.get("chat_id", "")))
		chat_file.close()
	_check(FileAccess.file_exists("res://g400_compact_chat.txt"), "compact_chat_handoff", state.get("chat_id", ""))

func _run_compact_real(host) -> void:
	# This phase must point at a real provider; the Python runner supplies the
	# endpoint/model/key and refuses to run it when the endpoint is a mock.
	var fresh: Dictionary = host.llm_new_chat("real summary")
	_check(bool(fresh.get("ok", false)), "compact_real_new_chat", fresh)
	var configured: Dictionary = host.llm_configure({
		"max_steps": 4,
		"max_tokens": 512,
		"timeout_sec": 120.0,
		"model_summarizer": true,
	})
	_check(bool(configured.get("configured", false)), "compact_real_configured", configured)
	var first: Dictionary = host.llm_ask("只回复 OK，不要调用任何工具。", "")
	_check(bool(first.get("ok", false)), "compact_real_first_ask", first)
	var first_done: Dictionary = await _wait_for_phase(host, "done", 9000)
	_check(String(first_done.get("phase", "")) == "done", "compact_real_first_done", first_done)
	var second: Dictionary = host.llm_ask("只回复 DONE，不要调用任何工具。", "")
	_check(bool(second.get("ok", false)), "compact_real_second_ask", second)
	var done: Dictionary = await _wait_for_phase(host, "done", 9000)
	_check(String(done.get("phase", "")) == "done", "compact_real_second_done", done)
	var state: Dictionary = host.llm_journal_state()
	_check(int(state.get("compacted_through", 0)) > 0, "compact_real_boundary", state)
	var summarized := false
	for i in range(300):
		if not _journal_records(host, "compaction/model").is_empty() or not _journal_records(host, "compaction/model_failed").is_empty():
			summarized = true
			break
		await get_tree().create_timer(0.1).timeout
	_check(summarized, "compact_real_summary_settled", _journal_records(host, "compaction/model_started"))
	var failed := _journal_records(host, "compaction/model_failed")
	_check(failed.is_empty(), "compact_real_no_failure", failed)
	var model_events := _journal_records(host, "compaction/model")
	_check(model_events.size() >= 1, "compact_real_model_event", model_events)
	var summaries := _journal_records(host, "compaction/summary")
	var model_summary := ""
	var latest_payload: Dictionary = {}
	if summaries.size() >= 1:
		latest_payload = summaries[summaries.size() - 1].get("data", {})
		model_summary = String(latest_payload.get("summary", ""))
	_check(bool(latest_payload.get("model", false)), "compact_real_summary_is_model", latest_payload)
	_check(not model_summary.strip_edges().is_empty(), "compact_real_summary_nonempty", model_summary.substr(0, 200))
	# The forced digest sits inside the window the summarizer reads, so a real model may
	# quote it. What must not happen is the placeholder coming back as the summary.
	var digest_text := "Earlier turns were omitted for the forced compaction probe"
	var own_words := model_summary.replace(digest_text, "").strip_edges()
	_check(own_words.length() > 40, "compact_real_summary_not_digest", model_summary.substr(0, 200))
	# A real summary must carry the transcript facts, not a budget/exhaustion
	# notice or a reply to the user's short prompts.
	_check(model_summary.find("OK") >= 0 and model_summary.find("DONE") >= 0, "compact_real_summary_has_facts", model_summary.substr(0, 300))
	_check(model_summary.find("输出上限") < 0 and model_summary.find("max_tokens") < 0 and model_summary.find("step budget") < 0 and model_summary.find("步数预算") < 0, "compact_real_summary_not_budget_notice", model_summary.substr(0, 300))
	var projection: Dictionary = host.llm_journal_projection()
	var projected_text := ""
	for message in projection.get("messages", Array()):
		if typeof(message) == TYPE_DICTIONARY and String(message.get("content", "")).find("<compacted-history>") >= 0:
			projected_text = String(message.get("content", ""))
	var summary_probe := model_summary.substr(0, min(12, model_summary.length()))
	_check(projected_text.find(summary_probe) >= 0, "compact_real_projection_uses_summary", projected_text.substr(0, 300))


func _run_compact_reload(host) -> void:
	var chat_file := FileAccess.open("res://g400_compact_chat.txt", FileAccess.READ)
	_check(chat_file != null, "compact_reload_handoff", "missing")
	if chat_file == null:
		return
	var chat_id := chat_file.get_as_text().strip_edges()
	chat_file.close()
	var restored: Dictionary = host.llm_select_chat(chat_id)
	_check(bool(restored.get("ok", false)), "compact_reload_select", restored)
	for i in range(20):
		await get_tree().process_frame
	var reloaded_summary := false
	var reload_trace: Array = []
	for message in host.llm_history():
		if typeof(message) == TYPE_DICTIONARY:
			reload_trace.append([String(message.get("role", "")), String(message.get("content", "")).substr(0, 80)])
			if String(message.get("content", "")).find("<compacted-history>") >= 0:
				reloaded_summary = true
	_check(reloaded_summary, "compact_reload_summary", reload_trace)


func _run_mcp(host) -> void:
	var status: Dictionary = host.mcp_status()
	var wait := 0
	while not bool(status.get("loaded", false)) and wait < 3000:
		await get_tree().create_timer(0.05).timeout
		status = host.mcp_status()
		wait += 50
	_check(bool(status.get("loaded", false)), "mcp_loaded", status)
	var servers: Array = status.get("servers", [])
	_check(servers.size() >= 3, "mcp_server_started", status)
	for server in servers:
		_check(bool(Dictionary(server).get("running", false)), "mcp_server_running", server)
		_check(int(Dictionary(server).get("tools", 0)) >= 1, "mcp_tools_listed", server)
	var caps: Dictionary = host.tool_capabilities()
	_check(caps.has("mcp.g400.echo"), "mcp_tool_registered", caps.keys())
	if caps.has("mcp.g400.echo"):
		_check(String(caps.get("mcp.g400.echo", "")) == "mcp.read", "mcp_read_capability", caps.get("mcp.g400.echo"))
	if caps.has("mcp.g400.write_dummy"):
		_check(String(caps.get("mcp.g400.write_dummy", "")) == "mcp.write", "mcp_write_capability", caps.get("mcp.g400.write_dummy"))
	var called: Dictionary = host.call_tool("mcp.g400.echo", {"message": "mcp-real"}, false, false)
	_check(bool(called.get("ok", false)), "mcp_tool_call", called)
	_check(String(called.get("message", "")).find("echo:mcp-real") >= 0, "mcp_tool_content", called)
	var http_call: Dictionary = host.call_tool("mcp.g400http.http_echo", {"message": "mcp-http"}, false, false)
	_check(bool(http_call.get("ok", false)), "mcp_http_call", http_call)
	_check(String(http_call.get("message", "")).find("http:mcp-http") >= 0, "mcp_http_content", http_call)
	var sse_call: Dictionary = host.call_tool("mcp.g400sse.http_echo", {"message": "mcp-sse"}, false, false)
	_check(bool(sse_call.get("ok", false)), "mcp_sse_call", sse_call)
	_check(String(sse_call.get("message", "")).find("http:mcp-sse") >= 0, "mcp_sse_content", sse_call)
	# A write-annotated MCP tool must stay hidden in the default read-only session.
	var hidden: Dictionary = host.call_tool("mcp.g400.write_dummy", {"value": "mcp-write"}, false, true)
	_check(String(hidden.get("code", "")) == "not_visible", "mcp_write_tier_gate", hidden)
	# Full access can use the write tool; dry-run must not reach the server.
	var tier: Dictionary = host.set_host_tier("full")
	_check(bool(tier.get("ok", false)), "mcp_host_full", tier)
	var preview: Dictionary = host.call_tool("mcp.g400.write_dummy", {"value": "mcp-write"}, true, false)
	_check(bool(preview.get("ok", false)) and bool(Dictionary(preview.get("data", {})).get("dry_run", false)), "mcp_write_dry_run", preview)
	var wrote: Dictionary = host.call_tool("mcp.g400.write_dummy", {"value": "mcp-write"}, false, true)
	_check(bool(wrote.get("ok", false)), "mcp_write_call", wrote)
	_check(String(wrote.get("message", "")).find("write:mcp-write") >= 0, "mcp_write_content", wrote)
	# MCP resources and prompts surface as read-only tools, but keep real MCP
	# method semantics instead of pretending they are ordinary tools.
	var resources: Dictionary = host.call_tool("mcp.g400.list_resources", {}, false, false)
	_check(bool(resources.get("ok", false)), "mcp_resources_list", resources)
	_check(JSON.stringify(resources.get("data", {})).find("g400://note") >= 0, "mcp_resources_content", resources)
	var resource: Dictionary = host.call_tool("mcp.g400.read_resource", {"uri": "g400://note"}, false, false)
	_check(bool(resource.get("ok", false)), "mcp_resource_read", resource)
	_check(JSON.stringify(resource.get("data", {})).find("resource-body") >= 0, "mcp_resource_body", resource)
	var prompts: Dictionary = host.call_tool("mcp.g400.list_prompts", {}, false, false)
	_check(bool(prompts.get("ok", false)), "mcp_prompts_list", prompts)
	_check(JSON.stringify(prompts.get("data", {})).find("greet") >= 0, "mcp_prompts_content", prompts)
	var prompt: Dictionary = host.call_tool("mcp.g400.get_prompt", {"name": "greet", "arguments": {"who": "agent"}}, false, false)
	_check(bool(prompt.get("ok", false)), "mcp_prompt_get", prompt)
	_check(JSON.stringify(prompt.get("data", {})).find("hello agent") >= 0, "mcp_prompt_body", prompt)
	_check(host.mcp_reload().get("tools", 0) >= 2, "mcp_reload", host.mcp_status())

func _run_mcp_llm(host) -> void:
	var status: Dictionary = host.mcp_status()
	var wait := 0
	while not bool(status.get("loaded", false)) and wait < 3000:
		await get_tree().create_timer(0.05).timeout
		status = host.mcp_status()
		wait += 50
	_check(bool(status.get("loaded", false)), "mcp_llm_loaded", status)
	host.llm_configure({"max_steps": 4, "max_tokens": 256})
	var ask: Dictionary = host.llm_ask("MCP_PROBE", "")
	_check(bool(ask.get("ok", false)), "mcp_llm_ask", ask)
	var done: Dictionary = await _wait_for_phase(host, "done", 4800)
	_check(String(done.get("phase", "")) == "done", "mcp_llm_done", done)
	var search_done := false
	var result_text := ""
	for record in _journal_records(host, "tool/result"):
		var data: Dictionary = record.get("data", {})
		if String(data.get("call_id", "")) == "g400_mcp_search":
			search_done = String(data.get("output", "")).find("mcp.g400.echo") >= 0
		if String(data.get("call_id", "")) == "g400_mcp":
			result_text = String(data.get("output", ""))
	_check(search_done, "mcp_llm_tool_search", result_text)
	_check(result_text.find("echo:mcp-llm") >= 0, "mcp_llm_tool_result", result_text)
	_check(_history_text(host).find("MCP_LLM_OK") >= 0, "mcp_llm_answer", _history_text(host).substr(-300))

func _run_store(host) -> void:
	var case_id := OS.get_environment("G400_CASE_ID")
	if case_id.is_empty():
		case_id = "g400_crash"
	var selected: Dictionary = host.llm_select_chat(case_id)
	_check(bool(selected.get("ok", false)), "store_select", selected)
	var messages: Array = host.llm_history()
	_check(messages.size() >= 4, "store_messages", messages.size())
	var recovered := 0
	var contents: Array = []
	for message in messages:
		if typeof(message) == TYPE_DICTIONARY and String(message.get("role", "")) == "tool":
			contents.append(String(message.get("content", "")))
			if bool(message.get("recovered", false)) or String(message.get("content", "")).find("outcome_unknown") >= 0:
				recovered += 1
	_check(recovered >= 1, "store_recovered", contents)
	var assistant_kept := false
	for message in messages:
		if typeof(message) == TYPE_DICTIONARY and String(message.get("role", "")) == "assistant":
			if Array(message.get("tool_calls", [])).size() == 2:
				assistant_kept = true
	_check(assistant_kept, "store_assistant_kept", messages)
	var repaired := _journal_records(host, "session/repair")
	_check(repaired.size() >= 1, "store_repair_journal", repaired)


func _enter_tree() -> void:
	print("G400_ENTER_TREE")
	call_deferred("_run")


func _run() -> void:
	print("G400_RUN_START")
	var fs = EditorInterface.get_resource_filesystem()
	var waited := 0
	while fs != null and fs.is_scanning() and waited < 600:
		await get_tree().process_frame
		waited += 1
	for i in range(20):
		await get_tree().process_frame

	var host = Engine.get_singleton("AgentHost")
	_check(host != null, "host_present")
	if host == null:
		_finish(2)
		return
	host.connect("kernel_event", Callable(self, "_on_kernel_event"))
	var chats: Dictionary = host.llm_chats()
	print("G400_STORE_PATH=", ProjectSettings.globalize_path(String(chats.get("path", ""))))

	var endpoint := _cmdline_value("--g400-endpoint=")
	var model := OS.get_environment("G400_MODEL")
	if model.is_empty():
		model = "g400-mock"
	var api_key := OS.get_environment("G400_API_KEY")
	if api_key.is_empty():
		api_key = "g400-test-key"
	var configured: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"api_key": api_key,
		"model": model,
		"max_steps": 8,
		"max_tokens": 512,
		"max_parallel_tool_calls": 4,
		"timeout_sec": 120.0,
	})
	_check(bool(configured.get("configured", false)), "configured", configured)

	var phase := OS.get_environment("G400_PHASE")
	if phase == "kernel":
		await _run_kernel(host)
	elif phase == "compact":
		await _run_compact(host)
	elif phase == "compact_reload":
		await _run_compact_reload(host)
	elif phase == "compact_real":
		await _run_compact_real(host)
	elif phase == "mcp":
		await _run_mcp(host)
	elif phase == "mcp_llm":
		await _run_mcp_llm(host)
	else:
		await _run_store(host)
	_finish(0)


func _finish(code: int) -> void:
	print("G400_FAILURES=", failures.size())
	print("G400_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(code if failures.is_empty() else 2)
'''


def run_phase(exe: Path, project: Path, endpoint: str, phase: str, log_path: Path, extra_env: dict[str, str]) -> str:
    env = os.environ.copy()
    env["G400_PHASE"] = phase
    env.update(extra_env)
    cmd = [
        str(exe),
        "--editor",
        "--headless",
        "--path",
        str(project),
        f"--g400-endpoint={endpoint}",
    ]
    with log_path.open("w", encoding="utf-8") as log:
        proc = subprocess.Popen(
            cmd,
            cwd=project,
            stdout=log,
            stderr=subprocess.STDOUT,
            text=True,
            env=env,
        )
        try:
            proc.wait(timeout=180)
        except subprocess.TimeoutExpired:
            if os.name == "nt":
                subprocess.run(["taskkill", "/PID", str(proc.pid), "/T", "/F"], capture_output=True)
            else:
                proc.kill()
            proc.wait(timeout=10)
            output = log_path.read_text(encoding="utf-8", errors="replace")
            raise RuntimeError(f"G400 phase {phase} timed out\n{output[-9000:]}")
    completed_returncode = proc.returncode
    output = log_path.read_text(encoding="utf-8", errors="replace")
    if completed_returncode != 0:
        raise RuntimeError(f"G400 phase {phase} exited {completed_returncode}\n{output[-7000:]}")
    if "G400_RESULT=PASS" not in output:
        raise RuntimeError(f"G400 phase {phase} did not pass\n{output[-9000:]}")
    return output


def craft_store(store_path: Path) -> str:
    root = json.loads(store_path.read_text(encoding="utf-8"))
    case_id = f"g400_crash_{int(time.time() * 1000)}"
    chunks = [item for item in root.setdefault("chats", []) if not str(item.get("id", "")).startswith("g400_crash")]
    crafted = {
        "id": case_id,
        "title": "g400 crash repair",
        "created": 1,
        "updated": 2,
        "messages": [
            {"role": "user", "content": "crash probe"},
            {
                "role": "assistant",
                "content": "",
                "tool_calls": [
                    {
                        "id": "g400_call_a",
                        "type": "function",
                        "function": {"name": "workspace.read", "arguments": "{\"path\":\"project.godot\"}"},
                    },
                    {
                        "id": "g400_call_b",
                        "type": "function",
                        "function": {"name": "workspace.read", "arguments": "{\"path\":\"project.godot\"}"},
                    },
                ],
            },
            {
                "role": "tool",
                "tool_call_id": "g400_call_a",
                "name": "workspace.read",
                "content": "{\"ok\":true,\"code\":\"ok\",\"message\":\"first result\",\"data\":{}}",
            },
        ],
    }
    chunks.append(crafted)
    root["chats"] = chunks
    root["active_id"] = case_id
    store_path.write_text(json.dumps(root, ensure_ascii=False, indent=1), encoding="utf-8")
    backup = Path(str(store_path) + ".bak")
    if backup.exists():
        # ChatStore prefers the backup over the main file; leaving the stale one
        # would make the crafted chat unreachable.
        backup.unlink()
    return case_id


def run(exe: Path, keep: bool) -> None:
    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    port = int(server.server_address[1])
    endpoint = f"http://127.0.0.1:{port}/v1/chat/completions"
    mcp_http = ThreadingHTTPServer(("127.0.0.1", 0), McpHttpHandler)
    threading.Thread(target=mcp_http.serve_forever, daemon=True).start()

    tmp = Path(tempfile.mkdtemp(prefix="g400-kernel-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid"))
    (project / "addons" / "g73_probe" / "plugin.gd").write_text(PLUGIN, encoding="utf-8")
    mcp_server = tmp / "mcp_echo_server.py"
    mcp_server.write_text(MCP_SERVER, encoding="utf-8")
    mcp_config = project / ".agent" / "mcp.json"
    mcp_config.parent.mkdir(parents=True, exist_ok=True)
    mcp_config.write_text(json.dumps({"servers": [
        {
            "name": "g400",
            "transport": "stdio",
            "command": sys.executable,
            "args": [str(mcp_server)],
            "timeout_sec": 5,
        },
        {
            "name": "g400http",
            "transport": "http",
            "url": f"http://127.0.0.1:{mcp_http.server_address[1]}/mcp",
            "timeout_sec": 5,
        },
        {
            "name": "g400sse",
            "transport": "http",
            "url": f"http://127.0.0.1:{mcp_http.server_address[1]}/sse",
            "timeout_sec": 5,
        },
    ]}, ensure_ascii=False, indent=1), encoding="utf-8")
    request_log = tmp / "requests.jsonl"
    os.environ["G400_REQUEST_LOG"] = str(request_log)
    try:
        kernel_log = tmp / "kernel.log"
        output = run_phase(exe, project, endpoint, "kernel", kernel_log, {"G400_REQUEST_LOG": str(request_log)})
        store_line = next((line for line in output.splitlines() if line.startswith("G400_STORE_PATH=")), "")
        store_path = Path(store_line.split("=", 1)[1]) if store_line else Path()
        if not store_path or not store_path.is_file():
            raise RuntimeError(f"did not find chat store path in kernel output\n{output[-6000:]}")
        case_id = craft_store(store_path)
        run_phase(exe, project, endpoint := f"http://127.0.0.1:{port}/v1/chat/completions", "store", tmp / "store.log", {"G400_CASE_ID": case_id})
        run_phase(exe, project, endpoint, "compact", tmp / "compact.log", {"G324_FORCE_COMPACT": "1"})
        run_phase(exe, project, endpoint, "compact_reload", tmp / "compact_reload.log", {})
        run_phase(exe, project, endpoint, "mcp", tmp / "mcp.log", {})
        run_phase(exe, project, endpoint, "mcp_llm", tmp / "mcp_llm.log", {})
        real_endpoint = os.environ.get("G400_REAL_ENDPOINT", "http://127.0.0.1:3425/v1/chat/completions")
        real_model = os.environ.get("G400_MODEL", "workbuddy-ai/hy4flash-free")
        real_key = os.environ.get("G400_API_KEY", "magpie")
        if os.environ.get("G400_SKIP_REAL") != "1":
            try:
                probe = socket.create_connection(("127.0.0.1", 3425), timeout=2)
                probe.close()
                reachable = True
            except OSError:
                reachable = False
            if reachable:
                # The real phase must not spend time starting the mock MCP
                # servers; its only subject is the provider summary.
                mcp_config.write_text('{"servers": []}', encoding="utf-8")
                run_phase(
                    exe,
                    project,
                    real_endpoint,
                    "compact_real",
                    tmp / "compact_real.log",
                    {
                        "G324_FORCE_COMPACT": "1",
                        "G400_MODEL": real_model,
                        "G400_API_KEY": real_key,
                        "G400_REAL": "1",
                    },
                )
            else:
                print("G400_REAL=SKIPPED (127.0.0.1:3425 unreachable)")
        print(f"G400_TMP={tmp}")
        print(f"G400_MCP_LOG={tmp / 'mcp.log'}")
        print(f"G400_REQUEST_LOG={request_log}")
        print(f"G400_STORE={store_path}")
        if not keep:
            pass
    finally:
        server.shutdown()
        server.server_close()
        mcp_http.shutdown()
        mcp_http.server_close()


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()
    run(args.exe, args.keep)
    return 0


if __name__ == "__main__":
    sys.exit(main())
