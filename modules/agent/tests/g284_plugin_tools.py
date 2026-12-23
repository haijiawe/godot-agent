#!/usr/bin/env python3
"""G284: hot-loaded Agent plugin tools.

Starts a headless editor with the external bridge, lists a JSON plugin dropped
into res://.agent/plugins, calls it through plugin.call, then rewrites the
plugin's Python entry point and calls it again without restarting the editor.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import socket
import subprocess
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g284-plugin-tools"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
TOKEN = "g284-plugin-token"


def _free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return int(sock.getsockname()[1])


def _connect(port: int, timeout: float = 40.0) -> socket.socket:
    deadline = time.time() + timeout
    last: Exception | None = None
    while time.time() < deadline:
        try:
            sock = socket.create_connection(("127.0.0.1", port), timeout=2.0)
            sock.settimeout(15.0)
            return sock
        except OSError as exc:  # noqa: PERF203 - retry loop
            last = exc
            time.sleep(0.25)
    raise RuntimeError(f"cannot connect to external bridge: {last}")


class Client:
    def __init__(self, sock: socket.socket) -> None:
        self.sock = sock
        self.file = sock.makefile("rwb")
        self.next_id = 1

    def call(self, method: str, params: dict | None = None) -> dict:
        request: dict = {"jsonrpc": "2.0", "method": method, "id": self.next_id}
        self.next_id += 1
        if params is not None:
            request["params"] = params
        self.file.write((json.dumps(request, ensure_ascii=False) + "\n").encode("utf-8"))
        self.file.flush()
        line = self.file.readline()
        if not line:
            raise RuntimeError("bridge closed the connection")
        return json.loads(line.decode("utf-8"))

    def close(self) -> None:
        try:
            self.file.close()
        finally:
            self.sock.close()


def _structured(reply: dict) -> dict:
    return reply.get("result", {}).get("structuredContent", {})


def _tool_text(reply: dict) -> str:
    blocks = reply.get("result", {}).get("content", [])
    return str(blocks[0].get("text", "")) if blocks else ""


def _wait_listen(log_path: Path, proc: subprocess.Popen, timeout: float = 45.0) -> None:
    deadline = time.time() + timeout
    while time.time() < deadline:
        if proc.poll() is not None:
            raise RuntimeError(log_path.read_text(encoding="utf-8", errors="replace")[-3000:])
        text = log_path.read_text(encoding="utf-8", errors="replace")
        if "AGENT_EXTERNAL_LISTENING" in text:
            return
        time.sleep(0.1)
    raise RuntimeError("external bridge did not start")


def run(exe: Path, keep: bool, timeout: float) -> None:
    port = _free_port()
    tmp = Path(tempfile.mkdtemp(prefix="g284-plugin-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project)
    log_path = tmp / "g284.log"
    log = log_path.open("w", encoding="utf-8")
    proc = subprocess.Popen(
        [
            str(exe),
            "--editor",
            "--headless",
            "--path",
            str(project),
            f"--agent-external-port={port}",
            f"--agent-external-token={TOKEN}",
            "--agent-write",
        ],
        cwd=project,
        stdout=log,
        stderr=subprocess.STDOUT,
        text=True,
    )
    try:
        _wait_listen(log_path, proc, timeout)
        client = Client(_connect(port))
        init = client.call("initialize", {"protocolVersion": "2025-06-18", "token": TOKEN})
        assert "result" in init, init

        listed = client.call("tools/call", {"name": "plugin.list", "arguments": {}})
        result = _structured(listed)
        assert result.get("ok") is True, result
        data = result.get("data", {})
        assert data.get("plugin_count") == 1, data
        assert data.get("tool_count") == 1, data
        plugin = data["plugins"][0]
        assert plugin["id"] == "hello", plugin
        assert plugin["tools"][0]["name"] == "hello.echo", plugin

        denied = client.call(
            "tools/call",
            {"name": "plugin.call", "arguments": {"name": "hello.echo", "arguments": {"text": "first"}}},
        )
        denied_result = _structured(denied)
        assert denied_result.get("code") == "confirmation_required", denied_result

        called = client.call(
            "tools/call",
            {
                "name": "plugin.call",
                "arguments": {"name": "hello.echo", "arguments": {"text": "first"}},
                "confirm": True,
            },
        )
        result = _structured(called)
        assert result.get("ok") is True, result
        assert result.get("data", {}).get("echo") == "first", result

        entry = project / ".agent" / "plugins" / "hello" / "main.py"
        entry.write_text(
            entry.read_text(encoding="utf-8").replace('"echo": text', '"echo": text + "-hot"'),
            encoding="utf-8",
        )
        again = client.call(
            "tools/call",
            {
                "name": "plugin.call",
                "arguments": {"name": "hello.echo", "arguments": {"text": "second"}},
                "confirm": True,
            },
        )
        hot = _structured(again)
        assert hot.get("ok") is True, hot
        assert hot.get("data", {}).get("echo") == "second-hot", hot

        client.close()
        print("G284_CHECKS=7")
        print(f"G284_LOG={log_path}")
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            subprocess.run(["taskkill", "/PID", str(proc.pid), "/T", "/F"], capture_output=True)
        log.close()
        if not keep:
            shutil.rmtree(tmp, ignore_errors=True)
        else:
            print(f"G284_PROJECT={project}")


def main() -> int:
    if os.name != "nt":
        print("PROBE_SKIP=Windows AppContainer sandbox backend is required")
        return 0
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--timeout", type=float, default=60.0)
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()
    run(args.exe, args.keep, args.timeout)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
