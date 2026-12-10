#!/usr/bin/env python3
"""Minimal MCP stdio bridge for the Godot Agent external NDJSON endpoint.

MCP clients speak newline-delimited JSON-RPC on stdin/stdout. The editor's
external bridge speaks the same JSON-RPC shape over a local TCP socket, so this
process forwards initialize/tools/list/tools/call without reimplementing tool
dispatch, capabilities, confirmation, or UndoRedo.

Usage:
    python tools/mcp_server.py --port 7788 --token change-me

Prefer AGENT_PORT / AGENT_TOKEN environment variables so the token does not
appear in the process list.
"""

from __future__ import annotations

import argparse
import json
import os
import socket
import sys
from typing import Any


class EditorBridge:
    def __init__(self, host: str, port: int, token: str, timeout: float) -> None:
        self.sock = socket.create_connection((host, port), timeout=timeout)
        self.sock.settimeout(timeout)
        self.reader = self.sock.makefile("rb")
        self.next_id = 1
        self.server_info: dict[str, Any] = {}
        self.server_info = self._request("initialize", {"token": token})

    def _request(self, method: str, params: dict[str, Any] | None = None) -> dict[str, Any]:
        request_id = self.next_id
        self.next_id += 1
        request: dict[str, Any] = {"jsonrpc": "2.0", "id": request_id, "method": method}
        if params is not None:
            request["params"] = params
        self.sock.sendall((json.dumps(request, ensure_ascii=False) + "\n").encode("utf-8"))
        while True:
            line = self.reader.readline()
            if not line:
                raise ConnectionError("editor closed the external bridge")
            message = json.loads(line.decode("utf-8"))
            if message.get("id") != request_id:
                # Editor may push agent/event or agent/log notifications. They
                # are not part of an MCP tool call response; ignore them here.
                continue
            if "error" in message:
                raise RuntimeError(str(message["error"]))
            return message.get("result", {})

    def initialize(self) -> dict[str, Any]:
        # The constructor already performed the handshake; keep the returned
        # server info for diagnostics but never forward it verbatim as MCP.
        return self.server_info

    def tools_list(self) -> dict[str, Any]:
        return self._request("tools/list", {})

    def tools_call(self, name: str, arguments: dict[str, Any], *, dry_run: bool = False,
                   confirm: bool = False) -> dict[str, Any]:
        params: dict[str, Any] = {"name": name, "arguments": arguments}
        if dry_run:
            params["dry_run"] = True
        if confirm:
            params["confirm"] = True
        return self._request("tools/call", params)

    def close(self) -> None:
        try:
            self.reader.close()
        except OSError:
            pass
        try:
            self.sock.close()
        except OSError:
            pass


def _write(message: dict[str, Any]) -> None:
    sys.stdout.write(json.dumps(message, ensure_ascii=False) + "\n")
    sys.stdout.flush()


def _error(request_id: Any, code: int, message: str) -> dict[str, Any]:
    return {"jsonrpc": "2.0", "id": request_id, "error": {"code": code, "message": message}}


def _tool_error(request_id: Any, message: str) -> dict[str, Any]:
    return {
        "jsonrpc": "2.0",
        "id": request_id,
        "result": {
            "content": [{"type": "text", "text": message}],
            "isError": True,
        },
    }


def handle(bridge: EditorBridge, message: dict[str, Any]) -> dict[str, Any] | None:
    request_id = message.get("id")
    method = str(message.get("method", ""))
    params = message.get("params") or {}
    if not isinstance(params, dict):
        params = {}

    if method == "initialize":
        requested = str(params.get("protocolVersion", "2024-11-05"))
        return {
            "jsonrpc": "2.0",
            "id": request_id,
            "result": {
                "protocolVersion": requested,
                "capabilities": {"tools": {"listChanged": False}},
                "serverInfo": {"name": "godot-agent-mcp", "version": "0.1.0"},
                "instructions": "Godot Agent tools are forwarded to the running Godot editor. "
                "Use tools/list for the current capability tier.",
            },
        }
    if method in {"notifications/initialized", "initialized"}:
        return None
    if method == "ping":
        return {"jsonrpc": "2.0", "id": request_id, "result": {}}
    if method in {"shutdown", "exit"}:
        return {"jsonrpc": "2.0", "id": request_id, "result": {}}
    if method == "tools/list":
        try:
            return {"jsonrpc": "2.0", "id": request_id, "result": bridge.tools_list()}
        except Exception as exc:  # noqa: BLE001 - transport errors become JSON-RPC errors
            return _error(request_id, -32000, f"editor tools/list failed: {exc}")
    if method == "tools/call":
        name = str(params.get("name", ""))
        arguments = params.get("arguments") or {}
        if not name:
            return _error(request_id, -32602, "tools/call requires a tool name")
        if not isinstance(arguments, dict):
            return _error(request_id, -32602, "tools/call arguments must be an object")
        try:
            meta = params.get("_meta") if isinstance(params.get("_meta"), dict) else {}
            result = bridge.tools_call(
                name,
                arguments,
                dry_run=bool(params.get("dry_run", meta.get("dry_run", False))),
                confirm=bool(params.get("confirm", meta.get("confirm", False))),
            )
            return {"jsonrpc": "2.0", "id": request_id, "result": result}
        except Exception as exc:  # noqa: BLE001
            return _tool_error(request_id, f"editor tools/call failed: {exc}")

    if request_id is None:
        return None
    return _error(request_id, -32601, f"method not found: {method}")


def main() -> int:
    parser = argparse.ArgumentParser(description="MCP stdio bridge for Godot Agent")
    parser.add_argument("--host", default=os.environ.get("AGENT_HOST", "127.0.0.1"))
    parser.add_argument("--port", type=int, default=int(os.environ.get("AGENT_PORT", "0")))
    parser.add_argument("--token", default=os.environ.get("AGENT_TOKEN", ""))
    parser.add_argument("--timeout", type=float, default=120.0)
    args = parser.parse_args()
    if args.port <= 0:
        print("mcp_server: --port or AGENT_PORT is required", file=sys.stderr)
        return 2
    if not args.token:
        print("mcp_server: --token or AGENT_TOKEN is required", file=sys.stderr)
        return 2

    try:
        bridge = EditorBridge(args.host, args.port, args.token, args.timeout)
    except Exception as exc:  # noqa: BLE001
        print(f"mcp_server: could not connect to editor: {exc}", file=sys.stderr)
        return 1

    try:
        for raw in sys.stdin:
            raw = raw.strip()
            if not raw:
                continue
            try:
                message = json.loads(raw)
            except json.JSONDecodeError as exc:
                _write(_error(None, -32700, f"parse error: {exc}"))
                continue
            if isinstance(message, list):
                responses = [response for item in message if isinstance(item, dict)
                             for response in [handle(bridge, item)] if response is not None]
                if responses:
                    _write(responses)
                continue
            if not isinstance(message, dict):
                _write(_error(None, -32600, "invalid request"))
                continue
            response = handle(bridge, message)
            if response is not None:
                _write(response)
    finally:
        bridge.close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
