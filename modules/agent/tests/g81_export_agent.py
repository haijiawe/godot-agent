#!/usr/bin/env python3
"""G81 acceptance: export a real Windows game that runs the agent and can be controlled."""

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

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

DEFAULT_TEMPLATE = Path(r"D:\godot-master\godot-master\bin\godot.windows.template_debug.x86_64.exe")
TOKEN = "g81-game-token"
PASSED = 0
FAILED = 0


def check(name: str, condition: bool, detail: object = "") -> None:
    global PASSED, FAILED
    if condition:
        PASSED += 1
        print(f"PASS {name}")
    else:
        FAILED += 1
        print(f"FAIL {name} {detail}")


def template_has_bridge(template: Path) -> bool:
    """True when the template binary contains the external agent bridge.

    `bin/*.template_*.exe` are build artifacts, not sources: a template built
    before the bridge existed exports a game that runs fine but never listens,
    and the probe would then report a mysterious connect timeout. Reading the
    marker out of the binary turns that into an explicit skip.
    """
    try:
        return b"AGENT_EXTERNAL_LISTENING" in template.read_bytes()
    except OSError:
        return False


def install_export_templates(exe: Path, template: Path) -> str | None:
    """Put the debug templates where the exporter looks for them.

    A custom template covers the game executable, but the console wrapper is
    resolved from `export_templates/<version>/` no matter what. The isolated
    runner starts from an empty APPDATA, so that directory has to be seeded or
    every export fails on the wrapper. Returns an error string on failure.
    """
    try:
        version_out = subprocess.run(
            [str(exe), "--version"], capture_output=True, text=True, encoding="utf-8", timeout=60
        )
    except (OSError, subprocess.TimeoutExpired) as exc:
        return f"cannot read engine version: {exc}"
    version = (version_out.stdout or "").strip().split(".")[0:2]
    if len(version) < 2:
        return f"unexpected version output: {(version_out.stdout or '').strip()[:80]!r}"
    folder = Path(os.environ["APPDATA"]) / "Godot" / "export_templates" / f"{version[0]}.{version[1]}.stable"
    folder.mkdir(parents=True, exist_ok=True)
    wanted = {
        "windows_debug_x86_64.exe": template,
        "windows_debug_x86_64.console.exe": template.with_name(template.stem + ".console.exe"),
    }
    for name, source in wanted.items():
        target = folder / name
        if target.is_file() and target.stat().st_size == source.stat().st_size:
            continue
        if not source.is_file():
            return f"missing template source {source}"
        shutil.copyfile(source, target)
    return None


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
        except OSError as exc:  # noqa: PERF203 - retry loop
            last = exc
            time.sleep(0.25)
    raise RuntimeError(f"cannot connect to game bridge: {last}")


class Client:
    def __init__(self, sock: socket.socket) -> None:
        self.sock = sock
        self.file = sock.makefile("rwb")

    def call(self, method: str, params: dict | None = None, request_id: int = 1) -> dict:
        request: dict = {"jsonrpc": "2.0", "id": request_id, "method": method}
        if params is not None:
            request["params"] = params
        self.file.write((json.dumps(request) + "\n").encode("utf-8"))
        self.file.flush()
        line = self.file.readline()
        if not line:
            raise RuntimeError("game bridge closed the connection")
        return json.loads(line.decode("utf-8"))

    def close(self) -> None:
        try:
            self.file.close()
        finally:
            self.sock.close()


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--template", type=Path, default=DEFAULT_TEMPLATE)
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()
    if not args.template.is_file():
        print(f"PROBE_SKIP=no debug template at {args.template}")
        return 0
    if not template_has_bridge(args.template):
        print(f"PROBE_SKIP=template {args.template.name} predates the agent bridge "
              f"(no AGENT_EXTERNAL_LISTENING); rebuild it with `scons target=template_debug`")
        return 0
    template_error = install_export_templates(args.exe, args.template)
    if template_error is not None:
        print(f"PROBE_SKIP=cannot seed export_templates: {template_error}")
        return 0

    root = Path(tempfile.mkdtemp(prefix="g81-export-agent-", dir=Path.home()))
    project = root / "project"
    build = project / "build"
    log_path = root / "game.log"
    log = log_path.open("w", encoding="utf-8")
    proc: subprocess.Popen[bytes] | None = None
    client: Client | None = None
    try:
        shutil.copytree(REPO / "tests" / "fixtures" / "g81-export-agent", project)
        with V2Engine(exe=args.exe, project=project, token="g81export", headless=True) as engine:
            created = engine.tool("export.preset", {
                "action": "upsert", "name": "Windows", "platform": "Windows Desktop",
                "export_path": "build/game.exe", "runnable": True,
                "options": {
                    "custom_template/debug": str(args.template),
                    "custom_template/release": "",
                    "debug/export_console_wrapper": 1,
                    "debug/export_debug_symbols": 0,
                    "binary_format/embed_pck": False,
                    "binary_format/architecture": "x86_64",
                },
            }, confirm=True)["data"]
            check("export preset is created", created.get("saved") is True, created)
            presets = engine.tool("export.preset", {"action": "list"})["data"]["presets"]
            check("export preset is visible", any(item.get("name") == "Windows" for item in presets), presets)
            dry = engine.tool("export.run", {"name": "Windows", "output": "build/game.exe", "debug": True}, dry_run=True)["data"]
            check("export dry-run sees a runnable preset", dry.get("can_export") is True, dry)
            result = engine.tool("export.run", {
                "name": "Windows", "output": "build/game.exe", "debug": True,
            }, confirm=True)["data"]
            check("export reports an output file", result.get("exported") is True, result)

        game = build / "game.console.exe"
        check("exported console wrapper exists", game.is_file(), game)
        check("exported pck exists", (build / "game.pck").is_file(), build / "game.pck")
        port = free_port()
        proc = subprocess.Popen(
            [
                str(game), "--headless",
                "--agent-allow-danger",
                f"--agent-external-port={port}",
                f"--agent-external-token={TOKEN}",
            ],
            cwd=build,
            stdout=log,
            stderr=subprocess.STDOUT,
        )
        sock = connect(port)
        client = Client(sock)
        init = client.call("initialize", {"token": TOKEN}, 1)
        check("game bridge initializes", init.get("result", {}).get("serverInfo", {}).get("name") == "godot-agent-v2", init)
        listed = client.call("tools/list", {}, 2)
        names = {item["name"] for item in listed.get("result", {}).get("tools", [])}
        check("game exposes runtime tools", "runtime.run" in names and "engine.quit" in names, sorted(names))
        check(
            "game hides editor-only scene tools",
            not ({"scene.save", "scene.open", "scene.mutate", "export.run"} & names),
            sorted(names),
        )
        batch = client.call("tools/batch", {
            "calls": [
                {"id": "audio-a", "name": "audio.query", "arguments": {}},
                {"id": "audio-b", "name": "audio.query", "arguments": {}},
            ],
        }, 3)
        batch_result = batch.get("result", {})
        check(
            "game accepts tools/batch",
            batch_result.get("count") == 2
            and all(item.get("result", {}).get("isError") is False for item in batch_result.get("results", [])),
            batch,
        )
        quit_reply = client.call("tools/call", {
            "name": "engine.quit", "arguments": {"exit_code": 0}, "confirm": True,
        }, 4)
        check("game accepts engine.quit", quit_reply.get("result", {}).get("isError") is False, quit_reply)
        proc.wait(timeout=20)
        check("game exits cleanly", proc.returncode == 0, proc.returncode)
        log.flush()
        text = log_path.read_text(encoding="utf-8", errors="replace")
        check("game reaches its main scene", "G81_GAME_READY" in text, text[-1000:])
        check("game announces the bridge", "AGENT_EXTERNAL_LISTENING" in text, text[-1000:])
        print(f"RESULT passed={PASSED} failed={FAILED}")
        return 0 if FAILED == 0 else 1
    finally:
        if client is not None:
            client.close()
        if proc is not None and proc.poll() is None:
            proc.kill()
            proc.wait(timeout=10)
        log.close()
        if args.keep:
            print(f"KEPT={root}")
        else:
            shutil.rmtree(root, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
