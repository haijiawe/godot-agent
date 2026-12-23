#!/usr/bin/env python3
"""G289: hard links are fenced, and engine.call cannot open a file writer.

A hard link gives one file object two names; the lexical fence only sees one of
them, so the write guard refuses aliased files outright. Separately, engine.call
instantiates a class and calls a method, so a filesystem class there would write
around the same fence; it stays blocked until the sandbox itself is unbounded.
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
TOKEN = "g289-alias-token"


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


def _make_hard_link(project: Path) -> bool:
    base = project / "link_base_probe.txt"
    base.write_text("base bytes for the alias\n", encoding="utf-8")
    link = project / "linked_probe.txt"
    try:
        os.link(base, link)
    except OSError:
        return False
    return link.exists()


def _boot(exe: Path, mode: str, timeout: float):
    port = _free_port()
    tmp = Path(tempfile.mkdtemp(prefix=f"g289-{mode}-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project)
    shutil.rmtree(project / ".agent" / "plugins", ignore_errors=True)
    _write_mode(project, mode)
    log_path = tmp / f"g289-{mode}.log"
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
        has_link = _make_hard_link(project)
        check("hard link created for the probe", has_link, project / "linked_probe.txt")

        if has_link:
            aliased = client.tool(
                "workspace.write",
                {
                    "path": "res://linked_probe.txt",
                    "content": "rewritten through the alias\n",
                    "overwrite": True,
                },
            )
            check("aliased file write refused", aliased.get("code") == "sandbox_denied", aliased.get("code"))
            check(
                "aliased denial names hard links",
                "hard link" in str(aliased.get("message", "")),
                aliased.get("message"),
            )

        plain = client.tool(
            "workspace.write",
            {
                "path": "res://plain_probe.txt",
                "content": "ordinary write\n",
                "overwrite": True,
            },
        )
        check("ordinary write still allowed", plain.get("ok") is True, plain.get("message"))

        file_access = client.tool(
            "engine.call",
            {
                "class": "FileAccess",
                "method": "open",
                "args": ["C:/Windows/win.ini", 1],
            },
        )
        check(
            "engine.call cannot use FileAccess",
            file_access.get("code") == "precondition_failed",
            file_access.get("message"),
        )
        # FileAccess is abstract, so ClassDB refuses it before the class gate.
        # ConfigFile is instantiable and writes a path, which exercises the gate
        # itself rather than the instantiate check.
        config_save = client.tool(
            "engine.call",
            {
                "class": "ConfigFile",
                "method": "save",
                "args": ["C:/Windows/g289_probe.ini"],
            },
        )
        check(
            "engine.call cannot save through ConfigFile",
            config_save.get("code") == "precondition_failed",
            config_save.get("code"),
        )
        check(
            "ConfigFile refusal comes from the class gate",
            "not allowed for engine.call" in str(config_save.get("message", "")),
            config_save.get("message"),
        )

        image_save = client.tool(
            "engine.call",
            {
                "class": "Image",
                "method": "save_png",
                "args": ["C:/Windows/g289_probe.png"],
            },
        )
        check(
            "engine.call cannot save an Image", image_save.get("code") == "precondition_failed", image_save.get("code")
        )

        harmless = client.tool("engine.call", {"class": "Node", "method": "get_child_count", "args": []})
        check("engine.call keeps harmless classes", harmless.get("ok") is True, harmless.get("message"))
    finally:
        client.close()
        _stop(proc, log)

    project, proc, log, log_path, client = _boot(exe, "danger_full_access", timeout)
    try:
        config = client.tool(
            "engine.call",
            {
                "class": "ConfigFile",
                "method": "has_section",
                "args": ["probe"],
            },
        )
        check("danger mode lets engine.call reach ConfigFile", config.get("ok") is True, config.get("message"))
    finally:
        client.close()
        _stop(proc, log)

    failed = [entry for entry in checks if not entry[1]]
    for name, ok, detail in checks:
        print(f"{'PASS' if ok else 'FAIL'} {name}: {detail}")
    print(f"G289_CHECKS={len(checks)}")
    print(f"G289_PASSED={len(checks) - len(failed)}")
    if failed:
        print(f"G289_LOG={log_path}")
        raise SystemExit(1)


def main() -> int:
    if os.name != "nt":
        print("PROBE_SKIP=Windows hard-link denial rules are platform-specific")
        return 0
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", default=str(DEFAULT_EXE))
    parser.add_argument("--timeout", type=float, default=45.0)
    args = parser.parse_args()
    run(Path(args.exe), args.timeout)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
