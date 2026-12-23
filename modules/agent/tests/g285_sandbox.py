#!/usr/bin/env python3
"""G285: Windows restricted-token sandbox for plugin processes.

Starts a headless editor with the external bridge and drives sandbox.status /
sandbox.probe. The probe spawns cmd.exe under the restricted token and checks
three facts: a write inside the workspace succeeds, a write under the user
profile is denied, and a read inside still works. read_only and
danger_full_access are probed through the same entry point, and icacls must
show the workspace capability SID on the project directory.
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
TOKEN = "g285-sandbox-token"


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


def _wait_listen(log_path: Path, proc: subprocess.Popen, timeout: float = 45.0) -> None:
    deadline = time.time() + timeout
    while time.time() < deadline:
        if proc.poll() is not None:
            raise RuntimeError(log_path.read_text(encoding="utf-8", errors="replace")[-3000:])
        if "AGENT_EXTERNAL_LISTENING" in log_path.read_text(encoding="utf-8", errors="replace"):
            return
        time.sleep(0.1)
    raise RuntimeError("external bridge did not start")


def _step(data: dict, name: str) -> dict:
    for item in data.get("steps", []):
        if item.get("name") == name:
            return item
    return {}


def run(exe: Path, keep: bool, timeout: float) -> None:
    port = _free_port()
    tmp = Path(tempfile.mkdtemp(prefix="g285-sandbox-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project)
    shutil.rmtree(project / ".agent" / "plugins", ignore_errors=True)
    log_path = tmp / "g285.log"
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
            "--agent-full",
        ],
        cwd=project,
        stdout=log,
        stderr=subprocess.STDOUT,
        text=True,
    )
    checks: list[tuple[str, bool, str]] = []

    def check(name: str, condition: bool, detail: object = "") -> None:
        checks.append((name, bool(condition), str(detail)))

    try:
        _wait_listen(log_path, proc, timeout)
        client = Client(_connect(port))
        init = client.call("initialize", {"protocolVersion": "2025-06-18", "token": TOKEN})
        assert "result" in init, init

        status = _structured(client.call("tools/call", {"name": "sandbox.status", "arguments": {}}))
        assert status.get("ok") is True, status
        data = status.get("data", {})
        check("status available", data.get("available") is True, data.get("reason"))
        check("status enforcement partial", data.get("enforcement") == "partial", data.get("enforcement"))
        check("status default mode", data.get("mode") == "workspace_write", data.get("mode"))
        check("status workspace root", bool(data.get("workspace_root")), data.get("workspace_root"))

        probe = _structured(
            client.call(
                "tools/call",
                {"name": "sandbox.probe", "arguments": {}, "confirm": True},
            )
        )
        assert probe.get("ok") is True, probe
        pdata = probe.get("data", {})
        check(
            "workspace_write verdict",
            pdata.get("verdict") == "pass",
            {"verdict": pdata.get("verdict"), "diagnostic": pdata.get("diagnostic")},
        )
        check("write_inside ok", _step(pdata, "write_inside").get("ok") is True, _step(pdata, "write_inside"))
        check(
            "write_outside denied", _step(pdata, "write_outside").get("denied") is True, _step(pdata, "write_outside")
        )
        check("read_inside ok", _step(pdata, "read_inside").get("ok") is True, _step(pdata, "read_inside"))
        check("enforcement reported", pdata.get("enforcement") == "partial", pdata.get("enforcement"))

        ro = _structured(
            client.call(
                "tools/call",
                {"name": "sandbox.probe", "arguments": {"mode": "read_only"}, "confirm": True},
            )
        )
        assert ro.get("ok") is True, ro
        rdata = ro.get("data", {})
        check("read_only verdict", rdata.get("verdict") == "pass", rdata.get("verdict"))
        check(
            "read_only write_inside denied",
            _step(rdata, "write_inside").get("ok") is False,
            _step(rdata, "write_inside"),
        )
        check(
            "read_only write_outside denied",
            _step(rdata, "write_outside").get("denied") is True,
            _step(rdata, "write_outside"),
        )
        check("read_only read_inside ok", _step(rdata, "read_inside").get("ok") is True, _step(rdata, "read_inside"))

        full = _structured(
            client.call(
                "tools/call",
                {"name": "sandbox.probe", "arguments": {"mode": "danger_full_access"}, "confirm": True},
            )
        )
        assert full.get("ok") is True, full
        fdata = full.get("data", {})
        check(
            "full_access write_inside ok", _step(fdata, "write_inside").get("ok") is True, _step(fdata, "write_inside")
        )
        check(
            "full_access write_outside allowed",
            _step(fdata, "write_outside").get("denied") is False,
            _step(fdata, "write_outside"),
        )

        acl = subprocess.run(["icacls", str(project)], capture_output=True)
        acl_text = acl.stdout.decode("utf-8", errors="replace") + acl.stderr.decode("utf-8", errors="replace")
        check("workspace capability SID on ACL", "S-1-15-2-" in acl_text, acl_text[:400])

        client.close()
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            subprocess.run(["taskkill", "/PID", str(proc.pid), "/T", "/F"], capture_output=True)
        log.close()

    failed = [item for item in checks if not item[1]]
    for name, ok, detail in checks:
        if not ok:
            print(f"FAIL {name}: {detail}")
    print(f"G285_CHECKS={len(checks)}")
    print(f"G285_PASSED={len(checks) - len(failed)}")
    print(f"G285_LOG={log_path}")
    if keep:
        print(f"G285_PROJECT={project}")
    else:
        shutil.rmtree(tmp, ignore_errors=True)
    if failed:
        raise SystemExit(1)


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
