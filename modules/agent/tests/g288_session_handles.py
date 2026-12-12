#!/usr/bin/env python3
"""G288: engine object handles stay inside the session that created them.

Two external connections are two bridge sessions. A handle that one session
attached must not be readable, writable or releasable from the other; the only
acceptable answers are not_found / stale_handle.
"""

from __future__ import annotations

import argparse
import json
import shutil
import socket
import subprocess
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g284-plugin-tools"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
TOKEN = "g288-session-token"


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
            sock.settimeout(60.0)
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

    def init(self) -> dict:
        reply = self.call("initialize", {"protocolVersion": "2025-06-18", "token": TOKEN})
        return reply.get("result", {})

    def tool(self, name: str, arguments: dict, confirm: bool = True) -> dict:
        reply = self.call("tools/call", {"name": name, "arguments": arguments, "confirm": confirm})
        return reply.get("result", {}).get("structuredContent", {})

    def close(self) -> None:
        try:
            self.file.close()
        finally:
            self.sock.close()


def _wait_listen(log_path: Path, proc: subprocess.Popen, timeout: float = 45.0) -> None:
    deadline = time.time() + timeout
    while time.time() < deadline:
        if proc.poll() is not None:
            raise RuntimeError(log_path.read_text(encoding="utf-8", errors="replace")[-3000:])
        if "AGENT_EXTERNAL_LISTENING" in log_path.read_text(encoding="utf-8", errors="replace"):
            return
        time.sleep(0.1)
    raise RuntimeError("external bridge did not start")


def run(exe: Path, timeout: float) -> None:
    port = _free_port()
    tmp = Path(tempfile.mkdtemp(prefix="g288-session-handles-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project)
    shutil.rmtree(project / ".agent" / "plugins", ignore_errors=True)
    log_path = tmp / "g288.log"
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
        alice = Client(_connect(port))
        bob = Client(_connect(port))
        alice_init = alice.init()
        bob_init = bob.init()
        check("two distinct sessions",
              alice_init.get("sessionId") != bob_init.get("sessionId")
              and bool(alice_init.get("sessionId")) and bool(bob_init.get("sessionId")),
              f"{alice_init.get('sessionId')} vs {bob_init.get('sessionId')}")

        created = alice.tool("engine.object", {"action": "create", "kind": "node", "class": "Node"})
        handle = int(created.get("data", {}).get("handle", 0) or 0)
        check("create returns a handle", handle > 0, handle)

        alice_get = alice.tool("engine.object", {"action": "get", "handle": handle, "names": ["name"]})
        check("owner session reads its handle", alice_get.get("ok") is True, alice_get.get("message"))

        bob_get = bob.tool("engine.object", {"action": "get", "handle": handle, "names": ["name"]})
        check("other session cannot read it", bob_get.get("ok") is False, bob_get.get("code"))
        check("other session read is not_found/stale", bob_get.get("code") in {"not_found", "stale_handle"},
              bob_get.get("code"))

        bob_set = bob.tool("engine.object", {"action": "set", "handle": handle, "properties": {"name": "hijacked"}})
        check("other session cannot write it", bob_set.get("code") in {"not_found", "stale_handle"},
              bob_set.get("code"))

        bob_release = bob.tool("engine.object", {"action": "release", "handle": handle})
        check("other session cannot release it", bob_release.get("ok") is False, bob_release.get("code"))

        alice_release = alice.tool("engine.object", {"action": "release", "handle": handle})
        check("owner still holds it after the foreign attempts", alice_release.get("ok") is True,
              alice_release.get("message"))

        alice_after = alice.tool("engine.object", {"action": "get", "handle": handle, "names": ["name"]})
        check("released handle turns stale for its owner", alice_after.get("code") == "stale_handle",
              alice_after.get("code"))

        alice.close()
        bob.close()
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            proc.kill()
        log.close()

    failed = [entry for entry in checks if not entry[1]]
    for name, ok, detail in checks:
        print(f"{'PASS' if ok else 'FAIL'} {name}: {detail}")
    print(f"G288_CHECKS={len(checks)}")
    print(f"G288_PASSED={len(checks) - len(failed)}")
    if failed:
        print(f"G288_LOG={log_path}")
        raise SystemExit(1)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", default=str(DEFAULT_EXE))
    parser.add_argument("--timeout", type=float, default=45.0)
    args = parser.parse_args()
    run(Path(args.exe), args.timeout)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
