#!/usr/bin/env python3
"""G411: shipped skill packs (docs + one per job role), role scoping, nested files.

The probe adapts to what the binary actually ships:

  * **packs ship** (today: `godot-docs` + `role-<job>` for every job in core/team_policy.cpp) -
    first start materializes them into `user://agent_skills/`, with one directory
    per job role; a second start keeps the user's copy; deleting directories
    brings the shipped copies back;
  * **nothing ships** - the archive is empty and the host must write nothing, not
    even create `user://agent_skills/`.

It also pins the parts a *project* pack exercises: `roles` in the roster, nested
files listed as relative paths and readable by path, `role=` narrowing the roster
with an exact `hidden_by_role`, a role mismatch being a warning rather than a
refusal, `../` not leaving the skill directory, and `--agent-bundled-skills=0`
skipping the archive entirely.
"""

from __future__ import annotations

import argparse
import json
import os
import re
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
# The role table in core/team_policy.cpp is the only source of truth for how
# many role packs ship. A hard-coded number drifts every time a job is added
# (G414 took it from 23 to 25), and then the probe reports a broken pack
# layout that does not exist.
ROLE_COUNT = len(re.findall(r'add_job\(', (ROOT / "core" / "team_policy.cpp").read_text(encoding="utf-8")))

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

    def roster(self) -> dict:
        rows = self.load(list=True).get("data", {}).get("skills", [])
        return {str(row.get("name", "")): row for row in rows}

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
    packs_root = (user_dir / "agent_skills") if user_dir is not None else None

    checks: list[tuple[str, bool, str]] = []

    def check(name: str, condition: bool, detail: object = "") -> None:
        checks.append((name, bool(condition), str(detail)))

    log1 = tmp / "g411-first.log"
    proc, client = _boot(exe, project, log1, [], timeout)
    shipped = 0
    try:
        line = _pack_line(log1)
        check("packs line printed", bool(line), line)
        check("no pack problems", _field(line, "problems") == "0", line)
        shipped = int(_field(line, "packs") or -1)

        if shipped > 0:
            check("pack count is docs plus one per role", shipped == 1 + ROLE_COUNT, line)
            check("every pack written on first run", _field(line, "written") == str(shipped), line)
            check("nothing kept on first run", _field(line, "kept") == "0", line)

            docs = packs_root / "godot-docs"
            check("docs pack landed", (docs / "SKILL.md").exists(), docs)
            check("attribution shipped", (docs / "ATTRIBUTION.md").exists(), docs)
            pages = sorted((docs / "reference").glob("*.md")) if (docs / "reference").exists() else []
            check("docs pages landed", len(pages) >= 10, [page.name for page in pages][:4])

            role_dirs = sorted(p for p in packs_root.iterdir() if p.is_dir() and p.name.startswith("role-"))
            check("one directory per role", len(role_dirs) == ROLE_COUNT, [p.name for p in role_dirs][:4])
            check(
                "each role pack has SKILL.md",
                all((p / "SKILL.md").exists() for p in role_dirs),
                [p.name for p in role_dirs if not (p / "SKILL.md").exists()][:4],
            )
        else:
            check("zero packs counted", shipped == 0, line)
            check("nothing written", _field(line, "written") == "0", line)
            check("nothing kept", _field(line, "kept") == "0", line)
            check("no agent_skills dir invented", packs_root is not None and not packs_root.exists(), packs_root)

        by_name = client.roster()
        check("roster has the project pack", "art-notes" in by_name, sorted(by_name))
        art = by_name.get("art-notes", {})
        roles = [str(item) for item in art.get("roles", [])]
        check("project pack declares roles", "art" in roles and "tech-art" in roles, roles)
        files = [str(item) for item in art.get("files", [])]
        check("nested file listed", "reference/palette.md" in files, files[:6])
        check("no SKILL.md in file list", "SKILL.md" not in files, files[:6])

        body = client.load(name="art-notes")
        body_text = str(body.get("data", {}).get("text", ""))
        check("body load ok", body.get("ok") is True, body.get("message"))
        check("body is the pack index", "ART_BODY_MARK" in body_text, body_text[:160])

        page = client.load(name="art-notes", file="reference/palette.md")
        page_text = str(page.get("data", {}).get("text", ""))
        check("nested page read ok", page.get("ok") is True, page.get("message"))
        check("page has content", "PALETTE_MARK" in page_text, page_text[:160])

        filtered = client.load(list=True, role="art")
        names = [str(row.get("name", "")) for row in filtered.get("data", {}).get("skills", [])]
        hidden = int(filtered.get("data", {}).get("hidden_by_role", 0))
        check("role filter keeps matching pack", "art-notes" in names, names)
        check("role filter hides the rest", hidden == len(by_name) - len(names), (hidden, len(by_name), len(names)))

        if shipped > 0:
            # One pack per role means a role sees its own pack and nothing else.
            check("roster has a pack per role", sum(1 for name in by_name if name.startswith("role-")) == ROLE_COUNT, len(by_name))
            check("art sees only its own role pack", [name for name in names if name.startswith("role-")] == ["role-art"], names)
            qa = client.load(list=True, role="qa")
            qa_names = [str(row.get("name", "")) for row in qa.get("data", {}).get("skills", [])]
            role_packs = [name for name in qa_names if name.startswith("role-")]
            check("qa role filter shows role-qa", role_packs == ["role-qa"], role_packs)
            qa_row = {str(row.get("name", "")): row for row in qa.get("data", {}).get("skills", [])}["role-qa"]
            check("role pack declares exactly its role", [str(i) for i in qa_row.get("roles", [])] == ["qa"], qa_row.get("roles"))
            qa_body = client.load(name="role-qa")
            qa_text = str(qa_body.get("data", {}).get("text", ""))
            check("role pack loads", qa_body.get("ok") is True, qa_body.get("message"))
            check("role pack has the self-check section", "自检清单" in qa_text and "红线" in qa_text, qa_text[:160])
            role_art = client.load(name="role-art")
            art_text = str(role_art.get("data", {}).get("text", ""))
            check("another role pack is distinct", "美术" in art_text and art_text != qa_text, art_text[:80])
            godot_files = [str(i) for i in by_name.get("role-godot", {}).get("files", [])]
            check("role pack lists its deep page", "reference/patterns.md" in godot_files, godot_files[:4])
            deep = client.load(name="role-godot", file="reference/patterns.md")
            deep_text = str(deep.get("data", {}).get("text", ""))
            check("role deep page reads", deep.get("ok") is True, deep.get("message"))
            check("role deep page has body", len(deep_text) > 800, len(deep_text))
        else:
            hidden_all = client.load(list=True, role="narrative")
            hidden_names = [str(row.get("name", "")) for row in hidden_all.get("data", {}).get("skills", [])]
            check("role filter drops mismatched pack", "art-notes" not in hidden_names, hidden_names)

        mismatch = client.load(name="art-notes", role="narrative")
        warnings = " ".join(str(item) for item in mismatch.get("warnings", []))
        check("role mismatch still loads", mismatch.get("ok") is True, mismatch.get("message"))
        check("role mismatch warns", "scoped to roles" in warnings, warnings)

        escape = client.load(name="art-notes", file="../../../../secret.txt")
        check("escape refused", escape.get("ok") is False and escape.get("code") == "skill_outside_dir", escape)
        check("escape leaks nothing", "G411_SECRET" not in json.dumps(escape, ensure_ascii=False), escape.get("message"))

        if shipped > 0:
            # Simulate the user editing one installed pack: the next start must not
            # overwrite it, and the edit must still be readable.
            with (packs_root / "role-qa" / "SKILL.md").open("a", encoding="utf-8") as handle:
                handle.write("\nG411_EDIT_MARK\n")
    finally:
        _stop(proc, client)

    log2 = tmp / "g411-second.log"
    proc, client = _boot(exe, project, log2, [], timeout)
    try:
        line = _pack_line(log2)
        check("second run: no problems", _field(line, "problems") == "0", line)
        if shipped > 0:
            check("second run writes nothing", _field(line, "written") == "0", line)
            check("second run keeps every pack", _field(line, "kept") == str(shipped), line)
            edited = client.load(name="role-qa")
            edited_text = str(edited.get("data", {}).get("text", ""))
            check("user edit survived restart", "G411_EDIT_MARK" in edited_text, edited_text[-120:])
        else:
            check("second run still writes nothing", _field(line, "written") == "0", line)
            check("still no agent_skills dir", packs_root is not None and not packs_root.exists(), packs_root)
    finally:
        _stop(proc, client)

    if shipped > 0:
        # Deleting directories is the documented way to get the shipped copies back.
        shutil.rmtree(packs_root / "role-qa", ignore_errors=True)
        shutil.rmtree(packs_root / "godot-docs", ignore_errors=True)
        log3 = tmp / "g411-third.log"
        proc, client = _boot(exe, project, log3, [], timeout)
        try:
            line = _pack_line(log3)
            check("restore after delete", _field(line, "written") == "2", line)
            restored = client.load(name="role-qa")
            restored_text = str(restored.get("data", {}).get("text", ""))
            check("restore drops the edit", "G411_EDIT_MARK" not in restored_text, "marker came back")
            check("docs restored too", (packs_root / "godot-docs" / "ATTRIBUTION.md").exists(), packs_root)
        finally:
            _stop(proc, client)

    log4 = tmp / "g411-flag.log"
    # Clear whatever the previous boot installed, so "writes nothing" means the
    # switch really skipped the archive rather than finding copies already there.
    if packs_root is not None:
        shutil.rmtree(packs_root, ignore_errors=True)
    proc, client = _boot(exe, project, log4, ["--agent-bundled-skills=0"], timeout)
    try:
        line = _pack_line(log4)
        # With the switch off the host skips the archive entirely and prints no
        # counters at all - that silence is the assertion, not a missing line.
        check("switch off prints no pack line", line == "", line)
        check("switch off writes nothing", packs_root is not None and not packs_root.exists(), packs_root)
        rows = client.load(list=True).get("data", {}).get("skills", [])
        check("switch off keeps project packs", "art-notes" in {str(row.get("name", "")) for row in rows}, len(rows))
    finally:
        _stop(proc, client)

    failed = 0
    for name, ok, detail in checks:
        if ok:
            print("G411_PASS=", name)
        else:
            failed += 1
            print("G411_FAIL=", name, " ", detail[:400])
    print(f"G411_TOTAL={len(checks)} G411_FAILED={failed} G411_SHIPPED={shipped}")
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