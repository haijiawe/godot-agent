#!/usr/bin/env python3
"""G287: scene validation before the write lands, and the engine surface fence.

A .tscn that does not parse is rejected with invalid_resource and leaves no
bytes behind; a .gd with bad syntax still lands because script diagnostics own
that check. In read_only the generic engine tools keep their read actions and
refuse the write ones.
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
TOKEN = "g287-validate-token"

GOOD_SCENE = '[gd_scene format=3]\n\n[node name="Root" type="Node"]\n'
BAD_SCENE = "this is not a godot scene\n"
GOOD_TRES = '[gd_resource type="Resource" format=3]\n\n[resource]\n'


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


def _write_mode(project: Path, mode: str) -> None:
    text = (project / "project.godot").read_text(encoding="utf-8")
    text += f'\n[agent]\n\nsandbox/mode="{mode}"\n'
    (project / "project.godot").write_text(text, encoding="utf-8")


def _boot(exe: Path, mode: str, timeout: float):
    port = _free_port()
    tmp = Path(tempfile.mkdtemp(prefix=f"g287-{mode}-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project)
    shutil.rmtree(project / ".agent" / "plugins", ignore_errors=True)
    _write_mode(project, mode)
    log_path = tmp / f"g287-{mode}.log"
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
    _wait_listen(log_path, proc, timeout)
    client = Client(_connect(port))
    init = client.call("initialize", {"protocolVersion": "2025-06-18", "token": TOKEN})
    assert "result" in init, init
    return project, proc, log, log_path, client


def _stop(proc: subprocess.Popen, log) -> None:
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

    project, proc, log, log_path, client = _boot(exe, "workspace_write", timeout)
    try:
        (project / ".agent").mkdir(exist_ok=True)
        good = client.tool("workspace.write", {"path": "res://agent_probe.tscn", "content": GOOD_SCENE})
        check("valid scene accepted", good.get("ok") is True, good.get("message"))
        check("valid scene landed", (project / "agent_probe.tscn").exists())

        bad = client.tool("workspace.write", {"path": "res://bad_scene.tscn", "content": BAD_SCENE})
        check("broken scene rejected", bad.get("ok") is False, bad.get("code"))
        check("broken scene code", bad.get("code") == "invalid_resource", bad.get("code"))
        check("broken scene left no bytes", not (project / "bad_scene.tscn").exists())

        tres = client.tool("workspace.write", {"path": "res://bad_resource.tres", "content": BAD_SCENE})
        check("broken .tres rejected", tres.get("code") == "invalid_resource", tres.get("code"))

        script = client.tool("workspace.write", {
            "path": "res://bad_script.gd",
            "content": "func broken(:\n",
        })
        check("script syntax is not this fence", script.get("ok") is True, script.get("message"))
    finally:
        client.close()
        _stop(proc, log)

    project, proc, log, log_path, client = _boot(exe, "read_only", timeout)
    try:
        engine_set = client.tool("engine.object", {"action": "set", "kind": "editor", "name": "EditorInterface"})
        check("read_only refuses engine.object set", engine_set.get("code") == "sandbox_denied",
              engine_set.get("code"))
        engine_list = client.tool("engine.object", {"action": "list", "kind": "singleton"})
        check("read_only keeps engine.object list", engine_list.get("code") != "sandbox_denied",
              engine_list.get("code"))
        engine_call = client.tool("engine.call", {"class": "EditorInterface", "method": "get_editor_theme"})
        check("read_only refuses engine.call", engine_call.get("code") == "sandbox_denied",
              engine_call.get("code"))
        input_list = client.tool("project.input", {"action": "list"})
        check("read_only keeps project.input list", input_list.get("code") != "sandbox_denied",
              input_list.get("code"))
        input_set = client.tool("project.input", {
            "action": "set",
            "name": "g287_jump",
            "events": [{"type": "key", "key": 32}],
        })
        check("read_only refuses project.input set", input_set.get("code") == "sandbox_denied",
              input_set.get("code"))
        settings_get = client.tool("engine.settings", {
            "action": "get", "scope": "project", "key": "application/config/name",
        })
        check("read_only keeps engine.settings get", settings_get.get("code") != "sandbox_denied",
              settings_get.get("code"))
    finally:
        client.close()
        _stop(proc, log)

    failed = [entry for entry in checks if not entry[1]]
    for name, ok, detail in checks:
        print(f"{'PASS' if ok else 'FAIL'} {name}: {detail}")
    print(f"G287_CHECKS={len(checks)}")
    print(f"G287_PASSED={len(checks) - len(failed)}")
    if failed:
        print(f"G287_LOG={log_path}")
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
