#!/usr/bin/env python3
"""G404: the skill capability pack (`skill.load`) against a real headless editor.

Builds a throw-away project whose `.agent/skills` contains a good skill, a
frontmatter-free skill, a skill with an unsupported nested value, a disabled
skill (`SKILL.md.disabled`), a directory without `SKILL.md`, an unclosed
frontmatter, a skill without a description, a duplicated name, and a body larger
than the 1 MiB cap. Then it drives `skill.load` over the external bridge and
asserts the whole contract:

  * the roster reaches the tool description (model-visible discovery);
  * `list=true` returns a sorted roster, silently skipping `SKILL.md.disabled`;
  * broken entries land in `skipped` with a reason and never in the roster;
  * a body load excludes frontmatter and lists sibling files;
  * an auxiliary file reads inside the skill directory and is refused outside;
  * unknown name / missing name still tell the caller what is installed.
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
TOKEN = "g404-skills-token"
PROJECT_NAME = "g404-skills"

GOOD_BODY = "# Godot 场景编排\n\n1. 先用 scene.query 读结构。\n2. 再用 scene.batch 写入。\n"

PROJECT_GODOT = """; Engine configuration file.
config_version=5

[application]

config/name="g404-skills"
config/features=PackedStringArray("4.8")
"""


def _free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return int(sock.getsockname()[1])


def _connect(port: int, timeout: float = 60.0) -> socket.socket:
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

    def close(self) -> None:
        try:
            self.file.close()
        finally:
            self.sock.close()


def _structured(reply: dict) -> dict:
    if "error" in reply:
        raise RuntimeError(f"bridge error: {reply['error']}")
    return reply.get("result", {}).get("structuredContent", {})


def _wait_listen(log_path: Path, proc: subprocess.Popen, timeout: float = 90.0) -> None:
    deadline = time.time() + timeout
    while time.time() < deadline:
        if proc.poll() is not None:
            raise RuntimeError(log_path.read_text(encoding="utf-8", errors="replace")[-4000:])
        if "AGENT_EXTERNAL_LISTENING" in log_path.read_text(encoding="utf-8", errors="replace"):
            return
        time.sleep(0.1)
    raise RuntimeError("external bridge did not start")


def _write(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")


def build_project(project: Path) -> None:
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid", "*.import", "addons"))
    shutil.rmtree(project / ".agent", ignore_errors=True)
    _write(project / "project.godot", PROJECT_GODOT)
    _write(project / "secret.txt", "SECRET_MARK must never be readable through a skill\n")

    skills = project / ".agent" / "skills"
    _write(
        skills / "godot-scene-authoring" / "SKILL.md",
        "---\n"
        "name: godot-scene-authoring\n"
        "description: Author and verify Godot scenes with scene.query and scene.batch\n"
        "---\n\n" + GOOD_BODY,
    )
    _write(skills / "godot-scene-authoring" / "helper.md", "# Helper\n\nHELPER_MARK step by step.\n")
    _write(skills / "godot-scene-authoring" / "checklist.txt", "CHECKLIST_MARK\n")

    # No frontmatter at all: the directory name becomes the skill name and the
    # scanner warns instead of inventing metadata.
    _write(skills / "plain-notes" / "SKILL.md", "# Plain notes\n\nNOFM_BODY_MARK\n")

    # A nested list is outside the scalar subset: the key is dropped with a
    # warning rather than guessed at, and the skill still loads.
    _write(
        skills / "nested-value" / "SKILL.md",
        "---\n"
        "name: nested-value\n"
        "description: Skill with an unsupported nested value\n"
        "tags:\n"
        "  - combat\n"
        "  - ui\n"
        "---\n\nNESTED_BODY_MARK\n",
    )

    _write(skills / "broken-frontmatter" / "SKILL.md", "---\nname: broken-frontmatter\ndescription: never closed\n\nbody\n")
    _write(skills / "no-description" / "SKILL.md", "---\nname: no-description\n---\n\nbody\n")
    _write(skills / "disabled-one" / "SKILL.md.disabled", "---\nname: disabled-one\ndescription: switched off\n---\n\nbody\n")
    _write(skills / "empty-dir" / "notes.md", "no SKILL.md here\n")
    _write(skills / "dup-a" / "SKILL.md", "---\nname: dup\ndescription: first duplicate\n---\n\nA\n")
    _write(skills / "dup-b" / "SKILL.md", "---\nname: dup\ndescription: second duplicate\n---\n\nB\n")

    big_body = "# Huge\n\n" + ("X" * (1100 * 1024)) + "\n"
    _write(skills / "huge" / "SKILL.md", "---\nname: huge\ndescription: body beyond the 1 MiB read cap\n---\n\n" + big_body)


def run(exe: Path, keep: bool, timeout: float) -> int:
    port = _free_port()
    tmp = Path(tempfile.mkdtemp(prefix="g404-skills-"))
    project = tmp / "project"
    build_project(project)
    appdata = os.environ.get("APPDATA")
    user_dir = Path(appdata) / "Godot" / "app_userdata" / PROJECT_NAME if appdata else None
    if user_dir is not None:
        shutil.rmtree(user_dir, ignore_errors=True)

    log_path = tmp / "g404.log"
    checks: list[tuple[str, bool, str]] = []

    def check(name: str, condition: bool, detail: object = "") -> None:
        checks.append((name, bool(condition), str(detail)))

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
            # This probe asserts an exact roster, so no shipped pack may be
            # materialized into this project's user:// directory (the switch still
            # exists and stays covered by g411 even though no pack ships today).
            "--agent-bundled-skills=0",
        ],
        cwd=project,
        stdout=log,
        stderr=subprocess.STDOUT,
        text=True,
    )
    client: Client | None = None
    try:
        _wait_listen(log_path, proc, timeout)
        client = Client(_connect(port))
        init = client.call("initialize", {"protocolVersion": "2025-06-18", "token": TOKEN})
        if "result" not in init:
            raise RuntimeError(f"initialize failed: {init}")

        listing = client.call("tools/list", {})
        tools = listing.get("result", {}).get("tools", [])
        by_name = {str(tool.get("name", "")): tool for tool in tools}
        check("tool registered", "skill.load" in by_name, sorted(by_name)[:5])
        description = str(by_name.get("skill.load", {}).get("description", ""))
        check("roster in description", "Available skills:" in description, description[:160])
        check("roster names good skill", "godot-scene-authoring" in description, description[:160])
        check("roster hides disabled skill", "disabled-one" not in description, description[:160])

        roster = _structured(client.call("tools/call", {"name": "skill.load", "arguments": {"list": True}}))
        data = roster.get("data", {})
        names = [str(item.get("name", "")) for item in data.get("skills", [])]
        check("list ok", roster.get("ok") is True, roster.get("message"))
        check("list sorted", names == sorted(names), names)
        expected_names = ["dup", "godot-scene-authoring", "huge", "nested-value", "plain-notes"]
        check("list roster", names == expected_names, names)
        check("list hides disabled", "disabled-one" not in names, names)
        check("list hides broken", "broken-frontmatter" not in names and "no-description" not in names, names)

        skipped = " ".join(str(item) for item in data.get("skipped", []))
        check("skipped unclosed frontmatter", "broken-frontmatter" in skipped, skipped)
        check("skipped missing description", "no-description" in skipped, skipped)
        check("skipped empty dir", "empty-dir" in skipped, skipped)
        check("skipped duplicate", "dup" in skipped, skipped)
        check("disabled not reported as skipped", "disabled-one" not in skipped, skipped)

        warnings = " ".join(str(item) for item in data.get("warnings", []))
        check("warning no frontmatter", "no frontmatter" in warnings, warnings)
        check("warning huge body capped", "1 MiB" in warnings or "truncated" in warnings, warnings)

        good = _structured(client.call("tools/call", {"name": "skill.load", "arguments": {"name": "godot-scene-authoring"}}))
        text = str(good.get("data", {}).get("text", ""))
        check("body load ok", good.get("ok") is True, good.get("message"))
        check("body has heading", "Godot 场景编排" in text, text[:120])
        check("body excludes frontmatter", "description:" not in text and "---" not in text, text[:120])
        files = [str(item) for item in good.get("data", {}).get("files", [])]
        check("body lists files", "helper.md" in files and "checklist.txt" in files, files)
        check("body mentions files", "Files in this skill's directory" in text, text[-160:])

        helper = _structured(
            client.call("tools/call", {"name": "skill.load", "arguments": {"name": "godot-scene-authoring", "file": "helper.md"}})
        )
        check("file read ok", helper.get("ok") is True, helper.get("message"))
        check("file content", "HELPER_MARK" in str(helper.get("data", {}).get("text", "")), helper.get("data", {}).get("text", "")[:80])

        escape = _structured(
            client.call(
                "tools/call",
                {"name": "skill.load", "arguments": {"name": "godot-scene-authoring", "file": "../../../../secret.txt"}},
            )
        )
        check("file escape refused", escape.get("ok") is False and escape.get("code") == "skill_outside_dir", escape)
        check("escape leaks nothing", "SECRET_MARK" not in json.dumps(escape, ensure_ascii=False), escape.get("message"))

        absolute = _structured(
            client.call("tools/call", {"name": "skill.load", "arguments": {"name": "godot-scene-authoring", "file": str(project / "secret.txt")}})
        )
        check("absolute file refused", absolute.get("ok") is False and absolute.get("code") == "skill_outside_dir", absolute)

        missing_file = _structured(
            client.call("tools/call", {"name": "skill.load", "arguments": {"name": "godot-scene-authoring", "file": "nope.md"}})
        )
        check("missing file names alternatives", missing_file.get("ok") is False and "helper.md" in str(missing_file.get("message", "")), missing_file)

        unknown = _structured(client.call("tools/call", {"name": "skill.load", "arguments": {"name": "does-not-exist"}}))
        check("unknown skill code", unknown.get("ok") is False and unknown.get("code") == "skill_not_found", unknown)
        check(
            "unknown skill lists installed",
            "godot-scene-authoring" in str(unknown.get("message", "")),
            unknown.get("message"),
        )

        no_name = _structured(client.call("tools/call", {"name": "skill.load", "arguments": {}}))
        check("missing name is bad_args", no_name.get("ok") is False and no_name.get("code") == "bad_args", no_name)
        check("missing name lists installed", "godot-scene-authoring" in str(no_name.get("message", "")), no_name.get("message"))

        plain = _structured(client.call("tools/call", {"name": "skill.load", "arguments": {"name": "plain-notes"}}))
        check("fallback dir name works", plain.get("ok") is True, plain)
        check("fallback body", "NOFM_BODY_MARK" in str(plain.get("data", {}).get("text", "")), plain.get("data", {}).get("text", "")[:80])

        nested = _structured(client.call("tools/call", {"name": "skill.load", "arguments": {"name": "nested-value"}}))
        nested_warnings = " ".join(str(item) for item in nested.get("warnings", []))
        check("nested loads", nested.get("ok") is True, nested)
        check("nested key dropped", "tags" in nested_warnings, nested_warnings)
        check("nested body kept", "NESTED_BODY_MARK" in str(nested.get("data", {}).get("text", "")), nested)

        huge = _structured(client.call("tools/call", {"name": "skill.load", "arguments": {"name": "huge"}}))
        huge_text = str(huge.get("data", {}).get("text", ""))
        huge_warnings = " ".join(str(item) for item in huge.get("warnings", []))
        check("huge loads", huge.get("ok") is True, huge)
        check("huge truncated", "[truncated]" in huge_text, huge_text[-80:])
        check("huge reports truncation", "truncated" in huge_warnings, huge_warnings)

        live_log = log_path.read_text(encoding="utf-8", errors="replace")
        check("startup scan logged", "AGENT_SKILLS_LOADED skills=" in live_log, "")
        check("no duplicate tool error", "duplicate tool definition 'skill.load'" not in live_log, "")
    finally:
        if client is not None:
            client.close()
        if proc.poll() is None:
            if os.name == "nt":
                subprocess.run(["taskkill", "/T", "/F", "/PID", str(proc.pid)], capture_output=True, text=True)
            else:
                proc.kill()
        try:
            proc.wait(timeout=15)
        except subprocess.TimeoutExpired:
            proc.kill()
        log.close()

    failed = 0
    for name, ok, detail in checks:
        if ok:
            print("G404_PASS=", name)
        else:
            failed += 1
            print("G404_FAIL=", name, " ", detail[:400])
    print(f"G404_TOTAL={len(checks)} G404_FAILED={failed}")
    print(f"G404_PROJECT={project}")
    print(f"G404_LOG={log_path}")
    if failed == 0 and not keep:
        shutil.rmtree(tmp, ignore_errors=True)
        if user_dir is not None:
            shutil.rmtree(user_dir, ignore_errors=True)
    return 1 if failed else 0


def main() -> int:
    parser = argparse.ArgumentParser(description="G404 skill capability pack probe")
    parser.add_argument("--exe", default=str(DEFAULT_EXE))
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=180.0)
    args = parser.parse_args()
    return run(Path(args.exe), args.keep, args.timeout)


if __name__ == "__main__":
    sys.exit(main())