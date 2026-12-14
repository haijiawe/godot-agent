#!/usr/bin/env python3
"""G415: image.compare and memory.append.

Two gaps that made a whole class of work unverifiable:

  * a screenshot could be captured but not compared, so a UI or theme change had
    no machine-readable "did anything else move";
  * the design memory (`.agent/design.md`, `decisions.log`, ...) was injected into
    every turn but nothing could write it.

The probe drives a real headless editor over the external bridge:

  * identical images compare equal, a regenerated one does not;
  * the diff reports a ratio, a bounding box and regions, and writes a diff PNG;
  * a size difference counts as a change, not a pass;
  * memory entries are timestamped, appended (not replacing), staged through the
    review overlay, and refused when they would be duplicated;
  * a name outside the four memory files is refused.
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
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
TOKEN = "g415-compare-memory-token"
PROJECT_NAME = "g415-compare-memory"

PROJECT_GODOT = """; Engine configuration file.
config_version=5

[application]

config/name="g415-compare-memory"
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


def run(exe: Path, keep: bool, timeout: float) -> int:
    tmp = Path(tempfile.mkdtemp(prefix="g415-compare-memory-"))
    project = tmp / "project"
    project.mkdir(parents=True)
    _write(project / "project.godot", PROJECT_GODOT)

    appdata = os.environ.get("APPDATA")
    user_dir = Path(appdata) / "Godot" / "app_userdata" / PROJECT_NAME if appdata else None
    if user_dir is not None:
        shutil.rmtree(user_dir, ignore_errors=True)

    checks: list[tuple[str, bool, str]] = []

    def check(name: str, condition: bool, detail: object = "") -> None:
        checks.append((name, bool(condition), str(detail)))

    log = tmp / "g415.log"
    proc, client = _boot(exe, project, log, timeout)
    try:
        made_a = client.tool("image.generate", {"kind": "checker", "width": 64, "height": 64, "cell": 8, "path": "res://art/a.png"})
        made_b = client.tool("image.generate", {"kind": "checker", "width": 64, "height": 64, "cell": 8, "path": "res://art/b.png"})
        check("fixture images written", made_a.get("ok") is True and made_b.get("ok") is True, (made_a.get("message"), made_b.get("message")))

        same = client.tool("image.compare", {"a": "res://art/a.png", "b": "res://art/b.png"})
        check("compare ok", same.get("ok") is True, same.get("message"))
        check("identical images are equal", same.get("data", {}).get("same") is True, same.get("data", {}).get("diff_pixels"))
        check("identical images have no bbox", same.get("data", {}).get("bbox") == {}, same.get("data", {}).get("bbox"))

        changed = client.tool(
            "image.generate",
            {"kind": "stripes", "width": 64, "height": 64, "cell": 8, "path": "res://art/b.png", "overwrite": True},
        )
        check("candidate regenerated", changed.get("ok") is True, changed.get("message"))
        diff = client.tool(
            "image.compare",
            {"a": "res://art/a.png", "b": "res://art/b.png", "output": "res://art/diff.png"},
        )
        data = diff.get("data", {})
        check("different images differ", data.get("same") is False, data.get("same"))
        check("diff ratio is reported", float(data.get("diff_ratio", 0.0)) > 0.05, data.get("diff_ratio"))
        check("bbox covers the change", int(data.get("bbox", {}).get("w", 0)) > 0, data.get("bbox"))
        check("regions are reported", len(data.get("regions", [])) > 0, data.get("regions"))
        check("diff png written", data.get("output_written") is True, data.get("output_path"))
        check("diff png exists", (project / "art" / "diff.png").exists(), project / "art")

        refused = client.tool("image.compare", {"a": "res://art/a.png", "b": "res://art/b.png", "output": "res://art/diff.png"})
        check("existing diff png needs overwrite", refused.get("ok") is False and refused.get("code") == "precondition_failed", refused.get("code"))

        resized = client.tool(
            "image.generate",
            {"kind": "checker", "width": 80, "height": 64, "cell": 8, "path": "res://art/c.png"},
        )
        check("resized fixture written", resized.get("ok") is True, resized.get("message"))
        size_diff = client.tool("image.compare", {"a": "res://art/a.png", "b": "res://art/c.png"})
        check("a resize is not a pass", size_diff.get("data", {}).get("same") is False, size_diff.get("data", {}).get("size_mismatch"))
        check("extra pixels counted", int(size_diff.get("data", {}).get("extra_pixels", 0)) > 0, size_diff.get("data", {}).get("extra_pixels"))

        missing = client.tool("image.compare", {"a": "res://art/none.png", "b": "res://art/a.png"})
        check("missing image fails cleanly", missing.get("ok") is False and missing.get("code") == "not_found", missing.get("code"))

        # --- memory.append -------------------------------------------------
        bad = client.tool("memory.append", {"file": "notes.md", "text": "should not land"})
        check("only the four memory files are writable", bad.get("ok") is False and bad.get("code") == "invalid_params", bad.get("code"))

        first = client.tool("memory.append", {"file": "decisions", "text": "Grid is 32 px; keep tile art authored at 1:1."})
        fdata = first.get("data", {})
        check("append reports the file", fdata.get("file") == "decisions.log", fdata.get("file"))
        check("append is staged or written", fdata.get("staged") is True or fdata.get("written") is True, fdata)

        kept = client.tool("changes.keep", {})
        check("keep applies the staged entry", kept.get("ok") is True, kept.get("message"))
        log_path = project / ".agent" / "decisions.log"
        check("memory file exists on disk", log_path.exists(), log_path)
        body = log_path.read_text(encoding="utf-8") if log_path.exists() else ""
        check("entry text landed", "Grid is 32 px" in body, body[:200])
        check("entry is timestamped", "|" in body and any(ch.isdigit() for ch in body), body[:80])

        second = client.tool("memory.append", {"file": "decisions", "text": "Camera zoom is clamped to 1..2; do not add a third step."})
        client.tool("changes.keep", {})
        body_two = log_path.read_text(encoding="utf-8") if log_path.exists() else ""
        check("second entry appends instead of replacing", "Grid is 32 px" in body_two and "Camera zoom" in body_two, body_two[:300])
        check("append ordering is stable", body_two.index("Grid is 32 px") < body_two.index("Camera zoom"), body_two[:300])

        dup = client.tool("memory.append", {"file": "decisions", "text": "Grid is 32 px; keep tile art authored at 1:1."})
        check("duplicate entry refused", dup.get("data", {}).get("duplicate") is True, dup.get("data"))
        check("duplicate writes nothing", dup.get("data", {}).get("written") is False, dup.get("data", {}).get("written"))

        design = client.tool("memory.append", {"file": "design.md", "text": "Co-op puzzle platformer for two players on one keyboard."})
        client.tool("changes.keep", {})
        design_path = project / ".agent" / "design.md"
        design_body = design_path.read_text(encoding="utf-8") if design_path.exists() else ""
        check("design memory created", design.get("data", {}).get("created") is True, design.get("data", {}).get("created"))
        check("design memory has a title", design_body.startswith("# "), design_body[:60])
        check("design entry landed", "Co-op puzzle platformer" in design_body, design_body[:200])

        dry = client.tool("memory.append", {"file": "style", "text": "dry run only"}, dry_run=True)
        style_path = project / ".agent" / "style.md"
        check("dry run reports a preview", dry.get("data", {}).get("entry_preview") is not None, dry.get("data"))
        check("dry run writes nothing", not style_path.exists(), style_path)
    finally:
        _stop(proc, client)

    failed = 0
    for name, ok, detail in checks:
        if ok:
            print("G415_PASS=", name)
        else:
            failed += 1
            print("G415_FAIL=", name, " ", detail[:400])
    print(f"G415_TOTAL={len(checks)} G415_FAILED={failed}")
    if failed == 0 and not keep:
        shutil.rmtree(tmp, ignore_errors=True)
        if user_dir is not None:
            shutil.rmtree(user_dir, ignore_errors=True)
    else:
        print(f"G415_PROJECT={project}")
    return 1 if failed else 0


def main() -> int:
    parser = argparse.ArgumentParser(description="G415 image.compare and memory.append probe")
    parser.add_argument("--exe", default=str(DEFAULT_EXE))
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=240.0)
    args = parser.parse_args()
    return run(Path(args.exe), args.keep, args.timeout)


if __name__ == "__main__":
    sys.exit(main())