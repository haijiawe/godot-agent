#!/usr/bin/env python3
"""G135 acceptance: remote external-bridge bind requires token + TLS.

The bridge defaults to 127.0.0.1 plaintext. A non-loopback bind is rejected
unless it has a token of at least 16 characters and a TLS cert/key; mTLS is
optional. The positive case binds 127.0.0.2 (a non-loopback address in the
127/8 loopback range, so no firewall exposure) and connects with the G124 test
certificates.

Standard library only.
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
CERT_DIR = ROOT / "tests" / "fixtures" / "g124-mtls"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
TOKEN = "g135-remote-token-0123456789"
BIND = "127.0.0.2"


def _free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.bind((BIND, 0))
        return int(sock.getsockname()[1])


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


def _context(ca: Path, cert: Path, key: Path) -> ssl.SSLContext:
    context = ssl.create_default_context(cafile=str(ca))
    context.check_hostname = True
    context.verify_mode = ssl.CERT_REQUIRED
    context.load_cert_chain(str(cert), str(key))
    return context


def _connect(port: int, context: ssl.SSLContext, timeout: float = 60.0) -> ssl.SSLSocket:
    deadline = time.time() + timeout
    last: Exception | None = None
    while time.time() < deadline:
        raw = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        raw.settimeout(3.0)
        try:
            raw.connect((BIND, port))
            tls = context.wrap_socket(raw, server_hostname="localhost")
            # A freshly started editor can still be importing when the first request
            # arrives; 10s was tight enough to trip on a busy machine.
            tls.settimeout(30.0)
            return tls
        except (OSError, ssl.SSLError) as exc:  # noqa: PERF203 - retry loop
            last = exc
            raw.close()
            time.sleep(0.25)
    raise RuntimeError(f"cannot connect to remote bridge: {last}")


def _wait_for(log: Path, marker: str, timeout: float = 60.0) -> str:
    deadline = time.time() + timeout
    text = ""
    while time.time() < deadline:
        text = log.read_text(encoding="utf-8", errors="replace")
        if marker in text:
            return text
        time.sleep(0.1)
    return text


def _stop(proc: subprocess.Popen) -> None:
    proc.terminate()
    try:
        proc.wait(timeout=10)
    except subprocess.TimeoutExpired:
        subprocess.run(["taskkill", "/PID", str(proc.pid), "/T", "/F"], capture_output=True)


def _positive(exe: Path) -> None:
    tmp = Path(tempfile.mkdtemp(prefix="g135-remote-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project)
    log_path = tmp / "g135.log"
    log = log_path.open("w", encoding="utf-8")
    port = _free_port()
    args = [
        str(exe),
        "--editor",
        "--headless",
        "--path",
        str(project),
        f"--agent-external-port={port}",
        f"--agent-external-bind={BIND}",
        f"--agent-external-token={TOKEN}",
        f"--agent-external-tls-cert={CERT_DIR / 'server-1.crt'}",
        f"--agent-external-tls-key={CERT_DIR / 'server-1.key'}",
        f"--agent-external-tls-client-ca={CERT_DIR / 'ca.crt'}",
    ]
    proc = subprocess.Popen(args, cwd=project, stdout=log, stderr=subprocess.STDOUT, text=True)
    client: Client | None = None
    try:
        text = _wait_for(log_path, "AGENT_EXTERNAL_LISTENING")
        assert "AGENT_EXTERNAL_LISTENING" in text, text[-2000:]
        assert f"bind={BIND}" in text, text[-2000:]
        assert "tls=1" in text and "mtls=1" in text, text[-2000:]
        context = _context(CERT_DIR / "ca.crt", CERT_DIR / "client.crt", CERT_DIR / "client.key")
        client = Client(_connect(port, context))
        init = client.call("initialize", {"protocolVersion": "2025-06-18", "token": TOKEN}, 1)
        assert init["result"]["serverInfo"]["name"] == "godot-agent-v2", init
        listed = client.call("tools/list", {}, 2)
        assert listed["result"]["tools"], listed
        read = client.call("tools/call", {"name": "workspace.read", "arguments": {"path": "project.godot"}}, 3)
        assert read["result"]["isError"] is False, read
        stats = client.call("agent/stats", {}, 4)["result"]["external"]
        assert stats["bind"] == BIND, stats
        assert stats["remote"] is True, stats
        assert stats["remote_auth"] == "token_tls", stats
        assert stats["tls"] is True and stats["mtls"] is True, stats
    finally:
        if client is not None:
            client.close()
        _stop(proc)
        log.close()
        shutil.rmtree(tmp, ignore_errors=True)


def _negative(exe: Path, name: str, extra: list[str], expected: str) -> None:
    tmp = Path(tempfile.mkdtemp(prefix=f"g135-{name}-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project)
    log_path = tmp / f"g135-{name}.log"
    log = log_path.open("w", encoding="utf-8")
    args = [
        str(exe),
        "--editor",
        "--headless",
        "--path",
        str(project),
        f"--agent-external-port={_free_port()}",
        f"--agent-external-bind={BIND}",
        *extra,
    ]
    proc = subprocess.Popen(args, cwd=project, stdout=log, stderr=subprocess.STDOUT, text=True)
    try:
        text = _wait_for(log_path, "AGENT_EXTERNAL_LISTEN_FAILED")
        assert "AGENT_EXTERNAL_LISTEN_FAILED" in text, text[-2000:]
        assert "AGENT_EXTERNAL_LISTENING" not in text, text[-2000:]
        assert expected in text, text[-2000:]
    finally:
        _stop(proc)
        log.close()
        shutil.rmtree(tmp, ignore_errors=True)


def run(exe: Path, _keep: bool, _timeout: float) -> None:
    _positive(exe)
    _negative(
        exe,
        "no-token",
        [
            f"--agent-external-tls-cert={CERT_DIR / 'server-1.crt'}",
            f"--agent-external-tls-key={CERT_DIR / 'server-1.key'}",
            f"--agent-external-tls-client-ca={CERT_DIR / 'ca.crt'}",
        ],
        "remote bind requires a token",
    )
    _negative(
        exe,
        "no-tls",
        [f"--agent-external-token={TOKEN}"],
        "remote bind requires TLS cert and key",
    )


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=180.0)
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G135_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    try:
        run(args.exe, args.keep, args.timeout)
    except Exception as exc:  # noqa: BLE001 - driver reports the failure
        print(f"G135_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    print("G135_REMOTE_AUTH=PASS")
    print("G135_RESULT=PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
