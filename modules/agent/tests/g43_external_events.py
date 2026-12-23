"""G43 external event subscription.

Real TCP NDJSON JSON-RPC against a headless editor:
  agent/subscribe -> notifications agent/event + agent/log, unsubscribe,
  backlog replay via since_seq, and filter validation.
"""

from __future__ import annotations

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
FIXTURE = ROOT / "tests" / "fixtures" / "g3-project"
SCRIPT = ROOT / "tests" / "fixtures" / "g19-project" / "g19_script.gd"
DEFAULT_EXE = Path(
    os.environ.get("AGENT_TEST_EXE", r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
)
TOKEN = "g43-token"

passed = 0
failed = 0


def check(name: str, condition: bool, detail: str = "") -> None:
    global passed, failed
    if condition:
        passed += 1
        print(f"PASS {name}")
    else:
        failed += 1
        print(f"FAIL {name} {detail}")


def free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return int(sock.getsockname()[1])


def connect(port: int, timeout: float = 30.0) -> socket.socket:
    deadline = time.time() + timeout
    last: Exception | None = None
    while time.time() < deadline:
        try:
            sock = socket.create_connection(("127.0.0.1", port), timeout=2.0)
            sock.settimeout(10.0)
            return sock
        except OSError as exc:
            last = exc
            time.sleep(0.25)
    raise RuntimeError(f"cannot connect: {last}")


class Client:
    def __init__(self, sock: socket.socket) -> None:
        self.sock = sock
        self.buffer = b""
        self.notes: list[dict] = []

    def _read(self) -> dict:
        while b"\n" not in self.buffer:
            chunk = self.sock.recv(65536)
            if not chunk:
                raise RuntimeError("bridge closed")
            self.buffer += chunk
        line, self.buffer = self.buffer.split(b"\n", 1)
        return json.loads(line.decode("utf-8"))

    def call(self, method: str, params: dict | None = None, request_id: int = 1) -> dict:
        request: dict = {"jsonrpc": "2.0", "method": method, "id": request_id}
        if params is not None:
            request["params"] = params
        self.sock.settimeout(10.0)
        self.sock.sendall((json.dumps(request, ensure_ascii=False) + "\n").encode("utf-8"))
        while True:
            reply = self._read()
            if "id" in reply:
                return reply
            self.notes.append(reply)

    def wait_note(self, method: str | None = None, predicate=None, timeout: float = 8.0) -> dict | None:
        deadline = time.time() + timeout
        while time.time() < deadline:
            for index, note in enumerate(self.notes):
                if method is not None and note.get("method") != method:
                    continue
                if predicate is None or predicate(note):
                    return self.notes.pop(index)
            self.sock.settimeout(max(0.1, deadline - time.time()))
            try:
                note = self._read()
            except TimeoutError:
                break
            self.notes.append(note)
        return None

    def drain(self, seconds: float = 0.3) -> list[dict]:
        deadline = time.time() + seconds
        while time.time() < deadline:
            self.sock.settimeout(max(0.05, deadline - time.time()))
            try:
                self.notes.append(self._read())
            except TimeoutError:
                break
        out = self.notes
        self.notes = []
        return out


def structured(reply: dict) -> dict:
    return reply.get("result", {}).get("structuredContent", {})


def run() -> None:
    port = free_port()
    tmp = Path(tempfile.mkdtemp(prefix="g43-events-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project)
    shutil.copy2(SCRIPT, project / "g43_script.gd")
    log_file = (tmp / "engine.log").open("w", encoding="utf-8")
    proc = subprocess.Popen(
        [
            str(DEFAULT_EXE),
            "--editor",
            "--headless",
            "--path",
            str(project),
            "--agent-allow-danger",
            f"--agent-external-port={port}",
            f"--agent-external-token={TOKEN}",
        ],
        cwd=project,
        stdout=log_file,
        stderr=subprocess.STDOUT,
        text=True,
    )
    client: Client | None = None
    try:
        client = Client(connect(port))
        init = client.call("initialize", {"protocolVersion": "2025-06-18", "token": TOKEN}, 1)
        check("initialize", init.get("result", {}).get("serverInfo", {}).get("name") == "godot-agent-v2", str(init))

        sub = client.call("agent/subscribe", {"events": ["tool", "scene"]}, 2)
        result = sub.get("result", {})
        check("subscribe enables", result.get("subscribed") is True, str(sub))
        check("subscribe echoes filters", set(result.get("filters", [])) == {"tool", "scene"}, str(sub))

        opened = client.call("tools/call", {"name": "scene.open", "arguments": {"path": "res://g3_scene.tscn"}}, 3)
        check("scene.open succeeds", structured(opened).get("code") == "ok", str(opened))
        note = client.wait_note(
            "agent/event",
            lambda n: (
                n.get("params", {}).get("type") == "tool"
                and n.get("params", {}).get("data", {}).get("tool") == "scene.open"
            ),
        )
        params = (note or {}).get("params", {})
        check("tool event pushed", params.get("data", {}).get("tool") == "scene.open", str(note))

        created = client.call(
            "tools/call",
            {
                "name": "scene.mutate",
                "arguments": {
                    "operations": [{"op": "create", "parent": "/root/G3Root", "type": "Node", "name": "G43Node"}]
                },
                "confirm": True,
            },
            4,
        )
        check("scene.mutate succeeds", structured(created).get("code") == "ok", str(created))
        scene_note = client.wait_note("agent/event", lambda n: n.get("params", {}).get("type") == "scene")
        scene_data = (scene_note or {}).get("params", {}).get("data", {})
        check("scene event pushed", int(scene_data.get("scene_version", 0)) >= 2, str(scene_note))

        unsub = client.call("agent/unsubscribe", {}, 5)
        check("unsubscribe disables", unsub.get("result", {}).get("subscribed") is False, str(unsub))
        client.drain(0.2)
        client.call("tools/call", {"name": "workspace.read", "arguments": {"path": "project.godot"}}, 6)
        leaked = client.drain(0.4)
        check("unsubscribe stops tool events", not any(n.get("method") == "agent/event" for n in leaked), str(leaked))

        replay = client.call("agent/subscribe", {"events": ["tool"], "since_seq": 1}, 7)
        backlog = replay.get("result", {}).get("events", [])
        check("since_seq replays backlog", len(backlog) > 0, str(replay))
        check("replayed events are tool events", all(item.get("type") == "tool" for item in backlog), str(backlog))

        log_sub = client.call("agent/subscribe", {"events": ["log"]}, 8)
        check("log subscribe works", log_sub.get("result", {}).get("subscribed") is True, str(log_sub))
        scripted = client.call(
            "tools/call",
            {"name": "script.run", "arguments": {"path": "res://g43_script.gd", "method": "ping"}},
            9,
        )
        check("script.run succeeds", structured(scripted).get("code") == "ok", str(scripted))
        log_note = client.wait_note(
            "agent/log", lambda n: "G19_SCRIPT_PING" in str(n.get("params", {}).get("text", ""))
        )
        check("log notification pushed", log_note is not None, str(log_note))

        bad = client.call("agent/subscribe", {"events": ["nope"]}, 10)
        check("unknown event rejected", bad.get("error", {}).get("code") == -32602, str(bad))
    finally:
        if client is not None:
            try:
                client.call("agent/unsubscribe", {}, 99)
            except Exception:
                pass

            client.sock.close()
        proc.terminate()
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            proc.kill()
        log_file.close()
        shutil.rmtree(tmp, ignore_errors=True)


run()
print(f"G43_RESULT passed={passed} failed={failed}")
sys.exit(0 if failed == 0 else 1)
