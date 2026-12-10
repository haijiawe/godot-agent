#!/usr/bin/env python3
"""G83: tool schemas expose enums and parameter descriptions.

The bridge must publish the same enum constraints it enforces, so an agent can
pick a valid action/mode/kind without guessing. Invalid enum values must fail
before the tool implementation runs.
"""

from __future__ import annotations

import argparse
import json
import shutil
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g7-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
TOKEN = "g83-token"


def _free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return int(sock.getsockname()[1])


def _connect(port: int, timeout: float = 30.0) -> socket.socket:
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
    raise RuntimeError(f"cannot connect: {last}")


class Client:
    def __init__(self, sock: socket.socket) -> None:
        self.sock = sock
        self.file = sock.makefile("rwb")

    def call(self, method: str, params: dict | None = None, request_id: int = 1) -> dict:
        request: dict = {"jsonrpc": "2.0", "id": request_id, "method": method}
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


def _schema(tools: list[dict], name: str) -> dict:
    for item in tools:
        if item.get("name") == name:
            return item.get("inputSchema", {})
    return {}


def run_once(exe: Path, keep: bool) -> int:
    failures: list[str] = []
    checks = 0

    def check(name: str, condition: bool, detail: object = "") -> None:
        nonlocal checks
        checks += 1
        if not condition:
            failures.append(f"{name}: {detail}")

    port = _free_port()
    tmp = Path(tempfile.mkdtemp(prefix="g83-schema-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project)
    log_path = tmp / "engine.log"
    log = log_path.open("w", encoding="utf-8")
    proc = subprocess.Popen(
        [
            str(exe),
            "--editor",
            "--headless",
            "--path",
            str(project),
            "--agent-allow-danger",
            f"--agent-external-port={port}",
            f"--agent-external-token={TOKEN}",
        ],
        cwd=project,
        stdout=log,
        stderr=subprocess.STDOUT,
        text=True,
    )
    client: Client | None = None
    try:
        client = Client(_connect(port))
        init = client.call("initialize", {"protocolVersion": "2025-06-18", "token": TOKEN}, 1)
        check("initialize", init.get("result", {}).get("serverInfo", {}).get("name") == "godot-agent-v2", init)
        listed = client.call("tools/list", {}, 2)
        tools = listed.get("result", {}).get("tools", [])
        read_schema = _schema(tools, "workspace.read")
        read_props = read_schema.get("properties", {})
        check("read mode enum", read_props.get("mode", {}).get("enum") == ["file", "bytes", "tree"], read_props.get("mode"))
        check(
            "read mode description",
            bool(str(read_props.get("mode", {}).get("description", "")).strip()),
            read_props.get("mode"),
        )
        check(
            "read path description",
            bool(str(read_props.get("path", {}).get("description", "")).strip()),
            read_props.get("path"),
        )

        search_schema = _schema(tools, "workspace.search")
        search_mode = search_schema.get("properties", {}).get("mode", {})
        check("search mode enum", search_mode.get("enum") == ["text", "regex", "symbol"], search_mode)

        undo_schema = _schema(tools, "editor.undo")
        undo_mode = undo_schema.get("properties", {}).get("mode", {})
        check("undo mode enum", undo_mode.get("enum") == ["undo", "redo"], undo_mode)

        view_props = _schema(tools, "editor.view").get("properties", {})
        check("view deterministic is documented", bool(str(view_props.get("deterministic", {}).get("description", "")).strip()), view_props.get("deterministic"))
        check("view drag_distance is number", view_props.get("drag_distance", {}).get("type") == "number", view_props.get("drag_distance"))

        snapshot = client.call("agent/snapshot", {"dedupe": True}, 3).get("result", {})
        snap_read = next((item for item in snapshot.get("tools", []) if item.get("name") == "workspace.read"), {})
        snap_mode = next((item for item in snap_read.get("params", []) if item.get("name") == "mode"), {})
        check("snapshot keeps enum", snap_mode.get("enum") == ["file", "bytes", "tree"], snap_mode)
        check("snapshot keeps description", bool(str(snap_mode.get("description", "")).strip()), snap_mode)

        default_snapshot = client.call("agent/snapshot", {}, 31).get("result", {})
        legacy_snapshot = client.call("agent/snapshot", {"legacy": True}, 32).get("result", {})
        check("default snapshot is compact", "capabilities" not in default_snapshot, sorted(default_snapshot))
        check("default snapshot marks deduped", default_snapshot.get("deduped") is True, default_snapshot.get("deduped"))
        check("legacy snapshot keeps capabilities", "capabilities" in legacy_snapshot, sorted(legacy_snapshot))
        check(
            "default and legacy tools match",
            default_snapshot.get("tools") == legacy_snapshot.get("tools"),
            "tools differ",
        )
        check(
            "default snapshot version",
            init.get("result", {}).get("serverInfo", {}).get("version") == "2.1.0",
            init.get("result", {}).get("serverInfo"),
        )

        invalid = client.call(
            "tools/call",
            {"name": "workspace.read", "arguments": {"path": "project.godot", "mode": "bogus"}},
            4,
        )
        body = _structured(invalid)
        detail = body.get("data", {})
        check("invalid enum is error", invalid.get("result", {}).get("isError") is True, invalid)
        check("invalid enum code", body.get("code") == "invalid_params", body)
        check("invalid enum param", detail.get("param") == "mode", body)
        check("invalid enum expected", "file" in str(detail.get("expected", "")), body)

        valid = client.call(
            "tools/call",
            {"name": "workspace.read", "arguments": {"path": "project.godot", "mode": "file", "limit": 64}},
            5,
        )
        valid_body = _structured(valid)
        check("valid enum accepted", valid_body.get("ok") is True, valid_body)
    except Exception as exc:  # noqa: BLE001 - test harness
        failures.append(f"exception: {exc!r}")
    finally:
        if client is not None:
            client.close()
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
        log.close()

    if failures:
        print(f"G83_SCHEMA=FAIL failures={len(failures)} checks={checks}")
        for item in failures:
            print(f"FAIL {item}")
        print(f"G83_LOG={log_path}")
        return 1
    print(f"G83_SCHEMA=PASS checks={checks}")
    if not keep:
        shutil.rmtree(tmp, ignore_errors=True)
    else:
        print(f"G83_TMP={tmp}")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"missing engine: {args.exe}", file=sys.stderr)
        return 2
    return run_once(args.exe, args.keep)


if __name__ == "__main__":
    raise SystemExit(main())
