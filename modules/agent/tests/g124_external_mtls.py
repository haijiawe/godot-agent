#!/usr/bin/env python3
"""G124 external-bridge mutual TLS and certificate rotation acceptance.

Real TLS against a headless editor:
- server requires a client certificate signed by the configured CA;
- no certificate and a certificate from another CA are rejected;
- a valid client gets token/tools/workspace.read and sees mtls=true;
- replacing cert/key on disk and calling agent/ui_command reload_external_tls
  makes new connections use the new leaf while the old connection survives;
- a corrupt replacement is rejected and keeps the previous certificate.

Standard library only. Certificates under tests/fixtures/g124-mtls are
test-only credentials.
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
TOKEN = "g124-token"


def _free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.bind(("127.0.0.1", 0))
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


def _context(server_ca: Path, client_cert: Path | None = None, client_key: Path | None = None) -> ssl.SSLContext:
    context = ssl.create_default_context(cafile=str(server_ca))
    context.check_hostname = True
    context.verify_mode = ssl.CERT_REQUIRED
    if client_cert is not None and client_key is not None:
        context.load_cert_chain(str(client_cert), str(client_key))
    return context


def _connect(port: int, context: ssl.SSLContext, timeout: float = 30.0) -> ssl.SSLSocket:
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
    raise RuntimeError(f"cannot connect to mTLS bridge: {last}")


def _serial(sock: ssl.SSLSocket) -> int:
    cert = sock.getpeercert()
    return int(cert["serialNumber"], 16)


def _init(client: Client) -> None:
    reply = client.call("initialize", {"protocolVersion": "2025-06-18", "token": TOKEN}, 1)
    assert reply.get("result", {}).get("serverInfo", {}).get("name") == "godot-agent-v2", reply


def _tool_ok(client: Client, name: str, args: dict, request_id: int) -> dict:
    reply = client.call("tools/call", {"name": name, "arguments": args}, request_id)
    assert "result" in reply and reply["result"].get("isError") is False, reply
    return reply


def _assert_handshake_rejected(port: int, context: ssl.SSLContext) -> None:
    raw = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    raw.settimeout(5.0)
    try:
        raw.connect(("127.0.0.1", port))
        context.wrap_socket(raw, server_hostname="localhost")
    except (OSError, ssl.SSLError):
        return
    finally:
        raw.close()
    raise AssertionError("mTLS listener accepted a client without a trusted certificate")


def _assert_incomplete_mtls_fails_closed(exe: Path) -> None:
    port = _free_port()
    tmp = Path(tempfile.mkdtemp(prefix="g124-mtls-bad-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project)
    log_path = tmp / "g124-bad.log"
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
            f"--agent-external-tls-client-ca={CERT_DIR / 'ca.crt'}",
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
            if "AGENT_EXTERNAL_LISTEN_FAILED" in text or proc.poll() is not None:
                break
            time.sleep(0.1)
        text = log_path.read_text(encoding="utf-8", errors="replace")
        assert "AGENT_EXTERNAL_LISTEN_FAILED" in text, text[-2000:]
        assert "AGENT_EXTERNAL_LISTENING" not in text, text[-2000:]
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            subprocess.run(["taskkill", "/PID", str(proc.pid), "/T", "/F"], capture_output=True)
        log.close()
        shutil.rmtree(tmp, ignore_errors=True)


def run_once(exe: Path, keep: bool) -> None:
    port = _free_port()
    tmp = Path(tempfile.mkdtemp(prefix="g124-mtls-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project)
    tls_dir = tmp / "tls"
    tls_dir.mkdir()
    server_crt = tls_dir / "server.crt"
    server_key = tls_dir / "server.key"
    shutil.copy(CERT_DIR / "server-1.crt", server_crt)
    shutil.copy(CERT_DIR / "server-1.key", server_key)
    log_path = tmp / "g124.log"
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
            f"--agent-external-tls-cert={server_crt}",
            f"--agent-external-tls-key={server_key}",
            f"--agent-external-tls-client-ca={CERT_DIR / 'ca.crt'}",
        ],
        cwd=project,
        stdout=log,
        stderr=subprocess.STDOUT,
        text=True,
    )
    good_context = _context(CERT_DIR / "ca.crt", CERT_DIR / "client.crt", CERT_DIR / "client.key")
    client: Client | None = None
    try:
        sock = _connect(port, good_context)
        client = Client(sock)
        _init(client)
        assert sock.version() == "TLSv1.2", f"mTLS listener must pin TLS 1.2, got {sock.version()}"
        first_serial = _serial(sock)
        assert first_serial == 0x1241, hex(first_serial)

        _tool_ok(client, "workspace.read", {"path": "project.godot"}, 2)
        stats = client.call("agent/stats", {}, 3)["result"]
        assert stats["external"]["tls"] is True, stats
        assert stats["external"]["mtls"] is True, stats
        assert "mtls=1" in log_path.read_text(encoding="utf-8", errors="replace"), log_path.read_text(
            encoding="utf-8", errors="replace"
        )[-1200:]

        _assert_handshake_rejected(port, _context(CERT_DIR / "ca.crt"))
        _assert_handshake_rejected(
            port,
            _context(CERT_DIR / "ca.crt", CERT_DIR / "wrong-client.crt", CERT_DIR / "wrong-client.key"),
        )

        # Rotate the leaf certificate in place; the existing connection must
        # survive, and new connections must see the new serial.
        shutil.copy(CERT_DIR / "server-2.crt", server_crt)
        shutil.copy(CERT_DIR / "server-2.key", server_key)
        reload_reply = client.call("agent/ui_command", {"action": "reload_external_tls"}, 4)
        assert reload_reply["result"]["ok"] is True, reload_reply
        assert reload_reply["result"]["code"] == "ok", reload_reply
        _tool_ok(client, "workspace.read", {"path": "project.godot"}, 5)

        sock2 = _connect(port, good_context)
        client2 = Client(sock2)
        try:
            second_serial = _serial(sock2)
            assert second_serial == 0x1242, hex(second_serial)
            _init(client2)
            _tool_ok(client2, "workspace.read", {"path": "project.godot"}, 6)
        finally:
            client2.close()

        # A corrupt replacement must fail closed and keep server-2 active.
        server_crt.write_text("not a certificate\n", encoding="utf-8")
        bad_reload = client.call("agent/ui_command", {"action": "reload_external_tls"}, 7)
        assert bad_reload["result"]["ok"] is False, bad_reload
        assert bad_reload["result"]["code"] == "tls_reload_failed", bad_reload
        _tool_ok(client, "workspace.read", {"path": "project.godot"}, 8)

        sock3 = _connect(port, good_context)
        client3 = Client(sock3)
        try:
            assert _serial(sock3) == 0x1242, "failed reload must keep the previous certificate"
            _init(client3)
        finally:
            client3.close()
        print(f"G124_LOG={log_path}")
        print("G124_MTLS=PASS")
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
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G124_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    try:
        _assert_incomplete_mtls_fails_closed(args.exe)
        run_once(args.exe, args.keep)
    except Exception as exc:  # noqa: BLE001 - driver reports the failure
        print(f"G124_RESULT=FAIL: {exc}", file=sys.stderr)
        return 1
    print("G124_RESULT=PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
