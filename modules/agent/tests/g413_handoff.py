#!/usr/bin/env python3
"""G413: agent.spawn carries the parent's artifacts into the work order.

Dispatching used to depend on the model remembering what upstream produced. The
host now derives the handoff from the session itself - staged writes plus the
project paths named in successful path-shaped tool calls - and `agent.spawn`
appends that block to the child's task.

The probe drives a real headless editor over the external bridge (no model
needed: `agent.spawn` in dry-run reports the exact block it would send):

  * a written path shows up in the handoff and only once, however often it is
    written;
  * the task text really grows by the handoff block;
  * only project-space paths travel (no absolute host paths);
  * a spawn without any upstream artifacts carries an empty handoff instead of
    an empty section.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g73-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
TOKEN = "g413-handoff-token"
PROJECT_NAME = "g413-handoff"

PROJECT_GODOT = """; Engine configuration file.
config_version=5

[application]

config/name="g413-handoff"
config/features=PackedStringArray("4.8")
"""


def _free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return int(sock.getsockname()[1])


def _write(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8", newline="\n")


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

    def tool(self, name: str, arguments: dict, dry_run: bool = False) -> dict:
        reply = self.call("tools/call", {"name": name, "arguments": arguments, "dry_run": dry_run})
        if "error" in reply:
            raise RuntimeError(f"bridge error: {reply['error']}")
        return reply.get("result", {}).get("structuredContent", {})

    def close(self) -> None:
        try:
            self.file.close()
        finally:
            self.sock.close()


def _boot(exe: Path, project: Path, log_path: Path, timeout: float) -> tuple[subprocess.Popen, Client]:
    port = _free_port()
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
    deadline = time.time() + timeout
    while time.time() < deadline:
        if proc.poll() is not None:
            raise RuntimeError(log_path.read_text(encoding="utf-8", errors="replace")[-4000:])
        if "AGENT_EXTERNAL_LISTENING" in log_path.read_text(encoding="utf-8", errors="replace"):
            break
        time.sleep(0.15)
    else:
        raise RuntimeError("external bridge did not start")
    sock = socket.create_connection(("127.0.0.1", port), timeout=5.0)
    sock.settimeout(60.0)
    client = Client(sock)
    client.call("initialize", {"protocolVersion": "2025-06-18", "token": TOKEN})
    return proc, client


def _stop(proc: subprocess.Popen, client: Client | None) -> None:
    if client is not None:
        client.close()
    if proc.poll() is None:
        if os.name == "nt":
            subprocess.run(["taskkill", "/T", "/F", "/PID", str(proc.pid)], capture_output=True, text=True)
        else:
            proc.kill()
    try:
        proc.wait(timeout=20)
    except subprocess.TimeoutExpired:
        proc.kill()


def _spawn_preview(client: Client, task: str) -> dict:
    preview = client.tool("agent.spawn", {"task": task, "roles": ["qa"], "max_steps": 4}, dry_run=True)
    return preview.get("data", {})


def _paths(handoff: dict) -> list[str]:
    return [str(item) for item in list(handoff.get("changed", [])) + list(handoff.get("touched", []))]


def run(exe: Path, keep: bool, timeout: float) -> int:
    tmp = Path(tempfile.mkdtemp(prefix="g413-handoff-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid", "*.import", "addons"))
    shutil.rmtree(project / ".agent", ignore_errors=True)
    _write(project / "project.godot", PROJECT_GODOT)

    appdata = os.environ.get("APPDATA")
    user_dir = Path(appdata) / "Godot" / "app_userdata" / PROJECT_NAME if appdata else None
    if user_dir is not None:
        shutil.rmtree(user_dir, ignore_errors=True)

    checks: list[tuple[str, bool, str]] = []

    def check(name: str, condition: bool, detail: object = "") -> None:
        checks.append((name, bool(condition), str(detail)))

    log = tmp / "g413.log"
    proc, client = _boot(exe, project, log, timeout)
    try:
        # 1. Before any artifact exists the handoff is empty, not a stray header.
        empty = _spawn_preview(client, "probe: nothing produced yet")
        check("empty handoff before any work", _paths(empty.get("handoff", {})) == [], empty.get("handoff"))

        # 2. Produce a file, then look again.
        first = client.tool("workspace.write", {"path": "res://handoff_probe.txt", "content": "HANDOFF_MARK\n"})
        check("write ok", first.get("ok") is True, first.get("message"))

        preview = _spawn_preview(client, "probe: implement the next step")
        handoff = preview.get("handoff", {})
        paths = _paths(handoff)
        check("handoff carries the written path", "res://handoff_probe.txt" in paths, paths)
        check(
            "handoff block grows the task",
            int(preview.get("task_chars_with_handoff", 0)) > int(preview.get("task_chars", 0)),
            (preview.get("task_chars"), preview.get("task_chars_with_handoff")),
        )
        check(
            "only project-space paths travel",
            all(path.startswith(("res://", "user://")) for path in paths),
            paths,
        )

        # 3. Writing the same path again must not duplicate it.
        client.tool("workspace.write", {"path": "res://handoff_probe.txt", "content": "HANDOFF_MARK 2\n"})
        again = _paths(_spawn_preview(client, "probe: second dispatch").get("handoff", {}))
        check("no duplicate path", again.count("res://handoff_probe.txt") == 1, again)

        # 4. Reading a file also names a path: it belongs in the handoff too.
        client.tool("workspace.read", {"path": "res://handoff_probe.txt"})
        third = _paths(_spawn_preview(client, "probe: third dispatch").get("handoff", {}))
        check("read path still recorded once", third.count("res://handoff_probe.txt") == 1, third)
    finally:
        _stop(proc, client)

    failed = 0
    for name, ok, detail in checks:
        if ok:
            print("G413_PASS=", name)
        else:
            failed += 1
            print("G413_FAIL=", name, " ", detail[:400])
    print(f"G413_TOTAL={len(checks)} G413_FAILED={failed}")
    if failed == 0 and not keep:
        shutil.rmtree(tmp, ignore_errors=True)
        if user_dir is not None:
            shutil.rmtree(user_dir, ignore_errors=True)
    else:
        print(f"G413_PROJECT={project}")
    return 1 if failed else 0


def main() -> int:
    parser = argparse.ArgumentParser(description="G413 handoff probe")
    parser.add_argument("--exe", default=str(DEFAULT_EXE))
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=240.0)
    args = parser.parse_args()
    return run(Path(args.exe), args.keep, args.timeout)


if __name__ == "__main__":
    sys.exit(main())