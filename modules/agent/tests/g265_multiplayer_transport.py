#!/usr/bin/env python3
"""G265 acceptance: WebSocket multiplayer transport and UPNP control."""

from __future__ import annotations

import argparse
import shutil
import socket
import sys
import tempfile
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

PASSED = 0
FAILED = 0


def check(name: str, condition: bool, detail: object = "") -> None:
    global PASSED, FAILED
    if condition:
        PASSED += 1
        print(f"PASS {name}")
    else:
        FAILED += 1
        print(f"FAIL {name} {detail}")


def raw_tool(engine: V2Engine, name: str, args: dict) -> dict:
    reply = engine.call("tools/call", {"name": name, "arguments": args, "dry_run": False})
    if "error" in reply:
        return {"ok": False, "code": "rpc_error", "message": str(reply["error"]), "data": {}}
    return reply["result"]["structuredContent"]


def free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return int(sock.getsockname()[1])


def wait_ready(engine: V2Engine, run_id: str, timeout: float = 20.0) -> dict:
    deadline = time.monotonic() + timeout
    query = {}
    while time.monotonic() < deadline:
        query = engine.tool("runtime.run", {"action": "query", "run_id": run_id})["data"]
        if str(query.get("status", "")) in {"ready", "exited", "stopped", "timeout"}:
            return query
        time.sleep(0.1)
    return query


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    args = parser.parse_args()

    root = Path(tempfile.mkdtemp(prefix="g265-net-"))
    project = root / "project"
    try:
        shutil.copytree(REPO / "tests" / "fixtures" / "g76-project", project,
                        ignore=shutil.ignore_patterns(".godot", "*.uid"))
        with V2Engine(exe=args.exe, project=project, token="g265net", headless=True) as engine:
            print(f"EDITOR_LOG={engine.log_path}")
            host = engine.tool("runtime.run", {
                "action": "start", "scene": "res://main.tscn", "timeout_ms": 20000,
            })["data"]
            host_id = str(host.get("run_id", ""))
            host_status = wait_ready(engine, host_id)
            check("websocket host run reaches ready", str(host_status.get("status")) == "ready", host_status)

            bad = raw_tool(engine, "runtime.multiplayer", {
                "run_id": host_id, "action": "host", "transport": "quic", "port": 9000,
            })
            check("runtime.multiplayer rejects unknown transport", bad.get("code") == "invalid_params", bad)

            port = free_port()
            hosted = raw_tool(engine, "runtime.multiplayer", {
                "run_id": host_id, "action": "host", "transport": "websocket", "port": port,
            })
            check("websocket host starts", hosted.get("ok") is True, hosted)
            host_data = hosted.get("data", {})
            check("websocket host reports transport", host_data.get("transport") == "websocket", host_data)
            check("websocket host uses WebSocketMultiplayerPeer",
                  host_data.get("peer_class") == "WebSocketMultiplayerPeer", host_data)
            check("websocket host is server", host_data.get("is_server") is True, host_data)

            client = engine.tool("runtime.run", {
                "action": "start", "scene": "res://main.tscn", "timeout_ms": 20000,
            })["data"]
            client_id = str(client.get("run_id", ""))
            client_status = wait_ready(engine, client_id)
            check("websocket client run reaches ready", str(client_status.get("status")) == "ready", client_status)

            joined = raw_tool(engine, "runtime.multiplayer", {
                "run_id": client_id, "action": "join", "transport": "websocket",
                "url": f"ws://127.0.0.1:{port}",
            })
            check("websocket client joins", joined.get("ok") is True, joined)
            peer_count = 0
            deadline = time.monotonic() + 10
            state = {}
            while time.monotonic() < deadline:
                state = raw_tool(engine, "runtime.multiplayer", {
                    "run_id": host_id, "action": "state",
                }).get("data", {})
                peer_count = int(state.get("peer_count", 0))
                if peer_count >= 1:
                    break
                time.sleep(0.1)
            check("websocket server sees the client", peer_count >= 1, state)
            check("websocket server state reports transport", state.get("transport") == "websocket", state)

            upnp = raw_tool(engine, "runtime.multiplayer", {
                "run_id": host_id, "action": "upnp", "upnp_action": "status",
            })
            check("upnp status answers", upnp.get("ok") is True, upnp)
            upnp_data = upnp.get("data", {})
            check("upnp status reports discovery", "discovered" in upnp_data and "gateway_found" in upnp_data, upnp_data)
            check("upnp status reports device count", int(upnp_data.get("device_count", -1)) >= 0, upnp_data)

            discover = raw_tool(engine, "runtime.multiplayer", {
                "run_id": host_id, "action": "upnp", "upnp_action": "discover",
            })
            check("upnp discover returns without blocking",
                  discover.get("ok") is True and discover.get("data", {}).get("blocking") is False, discover)
            polled = {}
            discover_deadline = time.monotonic() + 3
            while time.monotonic() < discover_deadline:
                polled = raw_tool(engine, "runtime.multiplayer", {
                    "run_id": host_id, "action": "upnp", "upnp_action": "discover_status",
                }).get("data", {})
                if polled.get("task_started"):
                    break
                time.sleep(0.1)
            check("upnp discover task starts off-thread", polled.get("task_started") is True, polled)

            engine.tool("runtime.multiplayer", {"run_id": client_id, "action": "close"})
            engine.tool("runtime.multiplayer", {"run_id": host_id, "action": "close"})
            engine.tool("runtime.run", {"action": "query", "run_id": client_id, "stop": True})
            engine.tool("runtime.run", {"action": "query", "run_id": host_id, "stop": True})

            print(f"RESULT passed={PASSED} failed={FAILED}")
            return 0 if FAILED == 0 else 1
    finally:
        shutil.rmtree(root, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
