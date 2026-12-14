#!/usr/bin/env python3
"""G80 acceptance: real MultiplayerAPI host/join/RPC and XRServer control."""

from __future__ import annotations

import argparse
import socket
import sys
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
    # ENet uses UDP, so probing with a TCP socket can return a port already in use.
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return int(sock.getsockname()[1])


def wait_ready(engine: V2Engine, run_id: str, timeout: float = 25.0) -> str:
    deadline = time.monotonic() + timeout
    status = ""
    while time.monotonic() < deadline:
        status = str(engine.tool("runtime.run", {"action": "query", "run_id": run_id})["data"].get("status", ""))
        if status in {"ready", "exited", "stopped", "timeout"}:
            return status
        time.sleep(0.1)
    return status


def wait_peer_count(engine: V2Engine, run_id: str, minimum: int, timeout: float = 20.0) -> dict:
    deadline = time.monotonic() + timeout
    last = {}
    while time.monotonic() < deadline:
        last = engine.tool("runtime.multiplayer", {"run_id": run_id, "action": "state"})["data"]
        if int(last.get("peer_count", 0)) >= minimum:
            return last
        time.sleep(0.1)
    return last


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--project", type=Path, default=REPO / "tests" / "fixtures" / "g76-project")
    args = parser.parse_args()

    project = args.project.resolve()
    try:
        with V2Engine(exe=args.exe, project=project, token="g80network", headless=True) as engine:
            names = {item["name"] for item in engine.call("tools/list", {})["result"]["tools"]}
            check("runtime.multiplayer is registered", "runtime.multiplayer" in names)
            check("runtime.xr is registered", "runtime.xr" in names)
            check("tool surface is shaped", len(names) > 0 and all("." in name for name in names), len(names))

            server = engine.tool("runtime.run", {
                "action": "start", "scene": "res://network_main.tscn", "timeout_ms": 25000,
            })["data"]
            server_id = str(server.get("run_id", ""))
            check("server run starts", bool(server_id), server)
            check("server reaches ready", wait_ready(engine, server_id) == "ready")
            port = free_port()
            hosted = engine.tool("runtime.multiplayer", {
                "run_id": server_id, "action": "host", "port": port, "max_clients": 4,
            })["data"]
            check("host creates an ENet server", hosted.get("is_server") is True, hosted)
            check("host reports its port", hosted.get("host_port") == port, hosted)

            client = engine.tool("runtime.run", {
                "action": "start", "scene": "res://network_main.tscn", "timeout_ms": 25000,
            })["data"]
            client_id = str(client.get("run_id", ""))
            check("client run starts", bool(client_id), client)
            check("client reaches ready", wait_ready(engine, client_id) == "ready")
            joined = engine.tool("runtime.multiplayer", {
                "run_id": client_id, "action": "join", "address": "127.0.0.1", "port": port,
            })["data"]
            check("client creates an ENet client", joined.get("is_server") is False, joined)
            server_state = wait_peer_count(engine, server_id, 1)
            check("server sees the client", int(server_state.get("peer_count", 0)) >= 1, server_state)
            client_state = wait_peer_count(engine, client_id, 1)
            check("client sees the server", int(client_state.get("peer_count", 0)) >= 1, client_state)

            sent = raw_tool(engine, "runtime.multiplayer", {
                "run_id": client_id, "action": "rpc", "node": "/root/NetworkMain",
                "method": "echo", "args": ["hello-g80"], "target": 1,
            })
            check("client sends a real RPC", sent.get("ok") is True, sent)
            attached = engine.tool("runtime.object", {
                "run_id": server_id, "action": "attach", "kind": "node", "path": "/root/NetworkMain",
            })["data"]
            handle = int(attached.get("handle", 0))
            check("server scene node is attachable", handle > 0, attached)
            value = ""
            deadline = time.monotonic() + 10.0
            while time.monotonic() < deadline:
                props = engine.tool("runtime.object", {
                    "run_id": server_id, "action": "get", "handle": handle,
                    "names": ["rpc_value", "rpc_count"],
                })["data"].get("properties", {})
                value = str(props.get("rpc_value", ""))
                if value == "hello-g80":
                    break
                time.sleep(0.1)
            check("server received the RPC payload", value == "hello-g80", value)
            check("server counted the RPC", int(props.get("rpc_count", 0)) >= 1, props)

            xr_state = engine.tool("runtime.xr", {"run_id": server_id, "action": "state"})["data"]
            check("XR state reports interfaces", int(xr_state.get("interface_count", -1)) >= 0, xr_state)
            check("XR state reports world scale", float(xr_state.get("world_scale", 0.0)) > 0.0, xr_state)
            xr_scaled = engine.tool("runtime.xr", {
                "run_id": server_id, "action": "set_world_scale", "world_scale": 1.5,
            })["data"]
            check("XR world scale can be changed", abs(float(xr_scaled.get("world_scale", 0.0)) - 1.5) < 0.001, xr_scaled)
            if int(xr_state.get("interface_count", 0)) > 0:
                init = raw_tool(engine, "runtime.xr", {"run_id": server_id, "action": "initialize"})
                check("XR initialize returns a definite result", "ok" in init, init)
            else:
                init = raw_tool(engine, "runtime.xr", {"run_id": server_id, "action": "initialize"})
                check("XR initialize reports no interface", init.get("code") == "unsupported", init)

            engine.tool("runtime.multiplayer", {"run_id": client_id, "action": "close"})
            engine.tool("runtime.multiplayer", {"run_id": server_id, "action": "close"})
            closed = engine.tool("runtime.multiplayer", {"run_id": server_id, "action": "state"})["data"]
            check("close clears the peer", closed.get("has_peer") is False, closed)
            engine.tool("runtime.run", {"action": "query", "run_id": client_id, "stop": True})
            engine.tool("runtime.run", {"action": "query", "run_id": server_id, "stop": True})

            print(f"RESULT passed={PASSED} failed={FAILED}")
            return 0 if FAILED == 0 else 1
    finally:
        pass


if __name__ == "__main__":
    raise SystemExit(main())
