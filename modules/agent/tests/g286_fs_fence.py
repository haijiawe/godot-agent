#!/usr/bin/env python3
"""G286: the sandbox mode fence on in-process file tools.

The mode is a second boundary behind the logical path sandbox: read_only must
refuse workspace.write even for a path inside the project, workspace_write must
allow it, and danger_full_access must keep allowing it. Each mode needs its own
editor boot because the fence reads the project setting at call time.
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
TOKEN = "g286-fence-token"
TARGET = ".agent/fence_probe.txt"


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


def _write_mode(project: Path, mode: str) -> None:
    text = (project / "project.godot").read_text(encoding="utf-8")
    if "[agent]" in text:
        raise RuntimeError("fixture already carries an [agent] section")
    text += f'\n[agent]\n\nsandbox/mode="{mode}"\n'
    (project / "project.godot").write_text(text, encoding="utf-8")


def _run_mode(exe: Path, mode: str, timeout: float) -> dict:
    port = _free_port()
    tmp = Path(tempfile.mkdtemp(prefix=f"g286-fence-{mode}-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project)
    shutil.rmtree(project / ".agent" / "plugins", ignore_errors=True)
    _write_mode(project, mode)
    log_path = tmp / f"g286-{mode}.log"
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
    try:
        _wait_listen(log_path, proc, timeout)
        client = Client(_connect(port))
        init = client.call("initialize", {"protocolVersion": "2025-06-18", "token": TOKEN})
        assert "result" in init, init
        (project / ".agent").mkdir(exist_ok=True)
        reply = _structured(
            client.call(
                "tools/call",
                {
                    "name": "workspace.write",
                    "arguments": {"path": TARGET, "content": f"mode={mode}\n", "overwrite": True},
                    "confirm": True,
                },
            )
        )
        # Batch shares the same fence: a mkdir inside the project must not slip
        # past read_only just because it arrives through a multi-op tool.
        reply["_batch"] = _structured(
            client.call(
                "tools/call",
                {
                    "name": "workspace.batch",
                    "arguments": {
                        "operations": [{"action": "mkdir", "to": ".agent/fence_dir"}],
                    },
                    "confirm": True,
                },
            )
        )
        # Engine surfaces are fenced by the same mode even though they never
        # touch a file path: project.godot decides how the project boots.
        reply["_setting"] = _structured(
            client.call(
                "tools/call",
                {
                    "name": "project.setting",
                    "arguments": {
                        "action": "set",
                        "setting": "application/config/name",
                        "value": {"type": "string", "value": "g286-renamed"},
                    },
                    "confirm": True,
                },
            )
        )
        reply["_status"] = _structured(
            client.call("tools/call", {"name": "sandbox.status", "arguments": {}})
        )
        client.close()
        reply["_log"] = str(log_path)
        return reply
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            proc.kill()
        log.close()


def run(exe: Path, timeout: float) -> None:
    checks: list[tuple[str, bool, str]] = []

    def check(name: str, condition: bool, detail: object = "") -> None:
        checks.append((name, bool(condition), str(detail)))

    readonly = _run_mode(exe, "read_only", timeout)
    check("read_only write refused", readonly.get("ok") is False, readonly.get("code"))
    check("read_only denial code", readonly.get("code") == "sandbox_denied", readonly.get("code"))
    check("read_only denial names the mode", "read_only" in str(readonly.get("message", "")),
          readonly.get("message"))
    check("read_only batch refused", readonly["_batch"].get("ok") is False,
          readonly["_batch"].get("code"))
    check("read_only batch denial code",
          readonly["_batch"].get("code") == "sandbox_denied", readonly["_batch"].get("code"))
    check("read_only project setting refused", readonly["_setting"].get("ok") is False,
          readonly["_setting"].get("code"))
    check("read_only status lists frozen engine tools",
          len(readonly["_status"].get("data", {}).get("frozen_engine_tools", [])) > 0,
          readonly["_status"].get("data", {}).get("frozen_engine_tools"))

    write = _run_mode(exe, "workspace_write", timeout)
    check("workspace_write allowed", write.get("ok") is True, write.get("message"))
    check("workspace_write staged or written", bool(write.get("data", {}).get("staged")
            or write.get("data", {}).get("written")), write.get("data"))
    check("workspace_write batch allowed", write["_batch"].get("ok") is True,
          write["_batch"].get("message"))
    check("workspace_write project setting allowed", write["_setting"].get("ok") is True,
          write["_setting"].get("message"))
    check("workspace_write status has no frozen tools",
          len(write["_status"].get("data", {}).get("frozen_engine_tools", [])) == 0,
          write["_status"].get("data", {}).get("frozen_engine_tools"))

    danger = _run_mode(exe, "danger_full_access", timeout)
    check("danger_full_access allowed", danger.get("ok") is True, danger.get("message"))

    failed = [entry for entry in checks if not entry[1]]
    for name, ok, detail in checks:
        print(f"{'PASS' if ok else 'FAIL'} {name}: {detail}")
    print(f"G286_CHECKS={len(checks)}")
    print(f"G286_PASSED={len(checks) - len(failed)}")
    if failed:
        print(f"G286_LOG={readonly.get('_log')}")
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
