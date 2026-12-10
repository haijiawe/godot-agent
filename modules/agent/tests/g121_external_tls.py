#!/usr/bin/env python3
"""G121 external-bridge TLS acceptance: real TLS JSON-RPC against a headless editor.

Uses a test-only self-signed localhost certificate. Verifies:
- the TLS listener advertises tls=1 and completes a verified handshake;
- token authorization and tools/list/workspace.read still work over TLS;
- a plaintext client cannot speak the bridge on a TLS listener;
- reconnect gets a fresh authorization state.

Standard library only. The certificate/key under tests/fixtures/g121-tls are
test fixtures, not production credentials.
"""

from __future__ import annotations

import argparse
import json
import shutil
import socket
import ssl
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g7-project"
TLS_DIR = ROOT / "tests" / "fixtures" / "g121-tls"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
TOKEN = "g121-token"


def _free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return int(sock.getsockname()[1])


def _tls_context() -> ssl.SSLContext:
    context = ssl.create_default_context(cafile=str(TLS_DIR / "server.crt"))
    context.check_hostname = True
    context.verify_mode = ssl.CERT_REQUIRED
    return context


def _connect_tls(port: int, timeout: float = 30.0) -> ssl.SSLSocket:
    context = _tls_context()
    deadline = time.time() + timeout
    last: Exception | None = None
    while time.time() < deadline:
        raw = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        raw.settimeout(3.0)
        try:
            raw.connect(("127.0.0.1", port))
            tls = context.wrap_socket(raw, server_hostname="localhost")
            tls.settimeout(10.0)
            return tls
        except (OSError, ssl.SSLError) as exc:  # noqa: PERF203 - retry loop
            last = exc
            raw.close()
            time.sleep(0.25)
    raise RuntimeError(f"cannot connect to TLS bridge: {last}")


class Client:
    def __init__(self, sock: ssl.SSLSocket) -> None:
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

    def close(self) -> None:
        try:
            self.file.close()
        finally:
            self.sock.close()


def _tool_text(reply: dict) -> str:
    blocks = reply.get("result", {}).get("content", [])
    if not blocks:
        return ""
    return str(blocks[0].get("text", ""))


def _assert_plaintext_rejected(port: int) -> None:
    sock = socket.create_connection(("127.0.0.1", port), timeout=3.0)
    sock.settimeout(2.0)
    request = {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"token": TOKEN}}
    sock.sendall((json.dumps(request) + "\n").encode("utf-8"))
    try:
        data = sock.recv(4096)
    except (OSError, socket.timeout):
        data = b""
    finally:
        sock.close()
    assert data == b"", f"plaintext client received bytes from TLS listener: {data[:120]!r}"


def _assert_bad_config_fails_closed(exe: Path) -> None:
    port = _free_port()
    tmp = Path(tempfile.mkdtemp(prefix="g121-tls-bad-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project)
    log_path = tmp / "g121-bad.log"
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
            f"--agent-external-tls-cert={TLS_DIR / 'server.crt'}",
        ],
        cwd=project,
        stdout=log,
        stderr=subprocess.STDOUT,
        text=True,
    )
    try:
        deadline = time.time() + 30.0
        while time.time() < deadline:
            text = log_path.read_text(encoding="utf-8", errors="replace")
            if "AGENT_EXTERNAL_LISTEN_FAILED" in text:
                break
            if proc.poll() is not None:
                break
            time.sleep(0.1)
        text = log_path.read_text(encoding="utf-8", errors="replace")
        assert "AGENT_EXTERNAL_LISTEN_FAILED" in text, text[-2000:]
        assert "AGENT_EXTERNAL_LISTENING" not in text, text[-2000:]
        try:
            socket.create_connection(("127.0.0.1", port), timeout=1.0).close()
        except OSError:
            pass
        else:
            raise AssertionError("bridge port is open with an incomplete TLS config")
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            subprocess.run(["taskkill", "/PID", str(proc.pid), "/T", "/F"], capture_output=True)
        log.close()
        shutil.rmtree(tmp, ignore_errors=True)


def run_once(exe: Path, keep: bool, timeout: float) -> None:
    port = _free_port()
    tmp = Path(tempfile.mkdtemp(prefix="g121-tls-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project)
    log_path = tmp / "g121.log"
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
            f"--agent-external-tls-cert={TLS_DIR / 'server.crt'}",
            f"--agent-external-tls-key={TLS_DIR / 'server.key'}",
        ],
        cwd=project,
        stdout=log,
        stderr=subprocess.STDOUT,
        text=True,
    )
    client: Client | None = None
    try:
        client = Client(_connect_tls(port, timeout=timeout))
        assert client.sock.version() in {"TLSv1.2", "TLSv1.3"}, client.sock.version()
        assert client.sock.cipher(), "TLS handshake has no negotiated cipher"
        unauthorized = client.call("initialize", {"protocolVersion": "2025-06-18"}, 1)
        assert unauthorized["error"]["code"] == -32001, unauthorized

        init = client.call("initialize", {"protocolVersion": "2025-06-18", "token": TOKEN}, 2)
        assert init["result"]["serverInfo"]["name"] == "godot-agent-v2", init

        listed = client.call("tools/list", {}, 3)
        names = {tool["name"] for tool in listed["result"]["tools"]}
        assert "workspace.read" in names and len(names) >= 22, listed

        read = client.call(
            "tools/call", {"name": "workspace.read", "arguments": {"path": "project.godot"}}, 4
        )
        assert read["result"]["isError"] is False, read
        assert "G7 External" in _tool_text(read), _tool_text(read)

        stats = client.call("agent/stats", {}, 5)["result"]
        assert stats["ok"] is True, stats
        assert stats["external"]["tls"] is True, stats
        assert int(stats["external"]["requests"]) >= 1, stats
        log_text = log_path.read_text(encoding="utf-8", errors="replace")
        assert "AGENT_EXTERNAL_LISTENING" in log_text and "tls=1" in log_text, log_text[-2000:]

        _assert_plaintext_rejected(port)

        client.close()
        client = Client(_connect_tls(port, timeout=10.0))
        stale = client.call("tools/list", {}, 6)
        assert stale["error"]["code"] == -32001, stale
        again = client.call("initialize", {"token": TOKEN}, 7)
        assert again["result"]["serverInfo"]["name"] == "godot-agent-v2", again

        print(f"G121_LOG={log_path}")
        print("G121_TLS=PASS")
    finally:
        if client is not None:
            client.close()
        proc.terminate()
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            subprocess.run(["taskkill", "/PID", str(proc.pid), "/T", "/F"], capture_output=True)
        log.close()
        if not keep:
            shutil.rmtree(tmp, ignore_errors=True)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=120.0)
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G121_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    for name in ("server.crt", "server.key"):
        if not (TLS_DIR / name).exists():
            print(f"G121_ERROR=missing TLS fixture {TLS_DIR / name}", file=sys.stderr)
            return 2
    try:
        run_once(args.exe, args.keep, args.timeout)
        _assert_bad_config_fails_closed(args.exe)
    except Exception as exc:  # noqa: BLE001 - driver reports the failure
        print(f"G121_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    print("G121_RESULT=PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
