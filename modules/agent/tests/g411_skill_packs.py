#!/usr/bin/env python3
"""G411: shipped skill packs, role scoping and role filters on `skill.load`.

The engine now carries a `godot-docs` cap pack in its binary (18 official pages
converted by `tools/fetch-godot-docs.py`). On first start it is written into
`user://agent_skills/godot-docs/`, where the ordinary skill scanner picks it up.
This probe drives a real headless editor over the external bridge and asserts:

  * the pack is materialized once, and a second start keeps the user's copy
    (`written=1` then `written=0 kept=1`, edit preserved);
  * deleting the directory brings the shipped copy back;
  * the roster reports `godot-docs` with its roles and a nested file list;
  * `role=` narrows the roster without hiding role-less packs;
  * `file=reference/<page>.md` reads a real page from inside the pack;
  * a role mismatch is a warning, never a refusal;
  * `../` still cannot leave the skill directory;
  * a user skill with nested files lists them as relative paths.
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
TOKEN = "g411-skill-packs-token"
PROJECT_NAME = "g411-skill-packs"

PROJECT_GODOT = """; Engine configuration file.
config_version=5

[application]

config/name="g411-skill-packs"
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

    def load(self, **arguments) -> dict:
        reply = self.call("tools/call", {"name": "skill.load", "arguments": arguments})
        if "error" in reply:
            raise RuntimeError(f"bridge error: {reply['error']}")
        return reply.get("result", {}).get("structuredContent", {})

    def close(self) -> None:
        try:
            self.file.close()
        finally:
            self.sock.close()


def _boot(exe: Path, project: Path, log_path: Path, extra: list[str], timeout: float) -> tuple[subprocess.Popen, Client]:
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
            *extra,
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


def _pack_line(log_path: Path) -> str:
    text = log_path.read_text(encoding="utf-8", errors="replace")
    lines = [line for line in text.splitlines() if line.startswith("AGENT_SKILL_PACKS")]
    return lines[-1] if lines else ""


def _field(line: str, key: str) -> str:
    if key not in line:
        return ""
    return line.split(key + "=")[1].split()[0]


def run(exe: Path, keep: bool, timeout: float) -> int:
    tmp = Path(tempfile.mkdtemp(prefix="g411-skill-packs-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid", "*.import", "addons"))
    shutil.rmtree(project / ".agent", ignore_errors=True)
    _write(project / "project.godot", PROJECT_GODOT)
    _write(project / "secret.txt", "G411_SECRET must never be readable through a skill\n")
    # A user pack with a nested file: the listing has to reach into subdirectories.
    _write(
        project / ".agent" / "skills" / "art-notes" / "SKILL.md",
        "---\n"
        "name: art-notes\n"
        "description: Palette and export rules for this project\n"
        "roles: [art, tech-art]\n"
        "---\n\n# Art notes\n\nART_BODY_MARK\n",
    )
    _write(project / ".agent" / "skills" / "art-notes" / "reference" / "palette.md", "PALETTE_MARK\n")

    appdata = os.environ.get("APPDATA")
    user_dir = Path(appdata) / "Godot" / "app_userdata" / PROJECT_NAME if appdata else None
    if user_dir is not None:
        shutil.rmtree(user_dir, ignore_errors=True)
    pack_dir = (user_dir / "agent_skills" / "godot-docs") if user_dir is not None else None

    checks: list[tuple[str, bool, str]] = []

    def check(name: str, condition: bool, detail: object = "") -> None:
        checks.append((name, bool(condition), str(detail)))

    log1 = tmp / "g411-first.log"
    proc, client = _boot(exe, project, log1, [], timeout)
    try:
        line = _pack_line(log1)
        check("packs line printed", bool(line), line)
        check("packs counts one pack", _field(line, "packs") == "1", line)
        check("pack written on first run", _field(line, "written") == "1", line)
        check("nothing kept on first run", _field(line, "kept") == "0", line)
        check("no pack problems", _field(line, "problems") == "0", line)
        check("pack landed on disk", pack_dir is not None and (pack_dir / "SKILL.md").exists(), pack_dir)
        check(
            "reference file landed",
            pack_dir is not None and (pack_dir / "reference" / "gdscript-basics.md").exists(),
            pack_dir,
        )
        check("attribution shipped", pack_dir is not None and (pack_dir / "ATTRIBUTION.md").exists(), pack_dir)

        roster = client.load(list=True)
        rows = roster.get("data", {}).get("skills", [])
        by_name = {str(row.get("name", "")): row for row in rows}
        check("roster has godot-docs", "godot-docs" in by_name, sorted(by_name))
        docs = by_name.get("godot-docs", {})
        roles = [str(item) for item in docs.get("roles", [])]
        check("godot-docs declares roles", "godot" in roles and "tech-art" in roles, roles)
        files = [str(item) for item in docs.get("files", [])]
        check("nested files listed", "reference/gdscript-basics.md" in files, files[:6])
        check("no SKILL.md in file list", "SKILL.md" not in files, files[:6])
        art = by_name.get("art-notes", {})
        check("user pack nested file listed", "reference/palette.md" in [str(i) for i in art.get("files", [])], art.get("files"))

        filtered = client.load(list=True, role="art")
        names = [str(row.get("name", "")) for row in filtered.get("data", {}).get("skills", [])]
        check("role filter keeps art pack", "art-notes" in names, names)
        check("role filter drops godot-docs", "godot-docs" not in names, names)
        check("role filter reports hidden", int(filtered.get("data", {}).get("hidden_by_role", 0)) >= 1, filtered.get("data", {}))

        page = client.load(name="godot-docs", file="reference/gdscript-basics.md")
        text = str(page.get("data", {}).get("text", ""))
        check("page read ok", page.get("ok") is True, page.get("message"))
        check("page has content", "GDScript is a high-level" in text, text[:160])
        check("page cites its source", "docs.godotengine.org" in text, text[:160])

        body = client.load(name="godot-docs")
        body_text = str(body.get("data", {}).get("text", ""))
        check("body load ok", body.get("ok") is True, body.get("message"))
        check("body is the pack index", "先读哪一篇" in body_text, body_text[:160])
        check("body lists reference files", "reference/signals.md" in body_text, body_text[-200:])

        mismatch = client.load(name="godot-docs", role="narrative")
        warnings = " ".join(str(item) for item in mismatch.get("warnings", []))
        check("role mismatch still loads", mismatch.get("ok") is True, mismatch.get("message"))
        check("role mismatch warns", "scoped to roles" in warnings, warnings)

        escape = client.load(name="godot-docs", file="../../../../secret.txt")
        check("escape refused", escape.get("ok") is False and escape.get("code") == "skill_outside_dir", escape)
        check("escape leaks nothing", "G411_SECRET" not in json.dumps(escape, ensure_ascii=False), escape.get("message"))

        # Simulate the user editing the installed copy: the next start must not
        # overwrite it, and the edit must still be readable.
        if pack_dir is not None:
            with (pack_dir / "SKILL.md").open("a", encoding="utf-8") as handle:
                handle.write("\nG411_EDIT_MARK\n")
    finally:
        _stop(proc, client)

    log2 = tmp / "g411-second.log"
    proc, client = _boot(exe, project, log2, [], timeout)
    try:
        line = _pack_line(log2)
        check("second run writes nothing", _field(line, "written") == "0", line)
        check("second run keeps user copy", _field(line, "kept") == "1", line)
        edited = client.load(name="godot-docs")
        check("user edit survived restart", "G411_EDIT_MARK" in str(edited.get("data", {}).get("text", "")), edited.get("data", {}).get("text", "")[-120:])
    finally:
        _stop(proc, client)

    # Deleting the directory is the documented way to get the shipped copy back.
    if pack_dir is not None:
        shutil.rmtree(pack_dir, ignore_errors=True)
    log3 = tmp / "g411-third.log"
    proc, client = _boot(exe, project, log3, [], timeout)
    try:
        line = _pack_line(log3)
        check("restore after delete", _field(line, "written") == "1", line)
        restored = client.load(name="godot-docs")
        check("restore drops the edit", "G411_EDIT_MARK" not in str(restored.get("data", {}).get("text", "")), "marker came back")
    finally:
        _stop(proc, client)

    failed = 0
    for name, ok, detail in checks:
        if ok:
            print("G411_PASS=", name)
        else:
            failed += 1
            print("G411_FAIL=", name, " ", detail[:400])
    print(f"G411_TOTAL={len(checks)} G411_FAILED={failed}")
    print(f"G411_PROJECT={project}")
    if failed == 0 and not keep:
        shutil.rmtree(tmp, ignore_errors=True)
        if user_dir is not None:
            shutil.rmtree(user_dir, ignore_errors=True)
    else:
        print(f"G411_USER_DIR={user_dir}")
    return 1 if failed else 0


def main() -> int:
    parser = argparse.ArgumentParser(description="G411 shipped skill packs + role scoping probe")
    parser.add_argument("--exe", default=str(DEFAULT_EXE))
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=240.0)
    args = parser.parse_args()
    return run(Path(args.exe), args.keep, args.timeout)


if __name__ == "__main__":
    sys.exit(main())