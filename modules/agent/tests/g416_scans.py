#!/usr/bin/env python3
"""G416: the four "invisible until runtime" scans.

Each of these answers a question the surface could not ask before:

  * localization.query action=extract: which strings does the code ask to
    translate but the translations do not have;
  * project.input action=audit: which InputMap actions does the code name that
    the project never defines (a crash on the first key press);
  * resource.references action=orphans: which assets nothing references (dead
    export weight);
  * test.run action=detect / all=true: does the project use GUT or GdUnit4, and
    can every `func run()` test script be executed in one call.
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
TOKEN = "g416-scans-token"
PROJECT_NAME = "g416-scans"

PROJECT_GODOT = """; Engine configuration file.
config_version=5

[application]

config/name="g416-scans"
config/features=PackedStringArray("4.8")
run/main_scene="res://main.tscn"
"""

PLAYER_GD = """extends Node2D

func _process(_delta: float) -> void:
\tif Input.is_action_pressed("move_left"):
\t\tpass
\tif Input.is_action_just_pressed("dash_missing"):
\t\tpass
\tif Input.is_action_just_released("jump"):
\t\tpass
"""

UI_GD = """extends Control

func _ready() -> void:
\tprint(tr("Play"))
\tprint(tr("Settings"))
\tprint(tr_n("One coin", "%d coins", 2))
"""

MAIN_TSCN = """[gd_scene load_steps=4 format=3]

[ext_resource type="Script" path="res://player.gd" id="1_p"]
[ext_resource type="Script" path="res://ui.gd" id="2_u"]
[ext_resource type="Texture2D" path="res://art/used.png" id="3_t"]

[node name="Main" type="Node2D"]
script = ExtResource("1_p")

[node name="UI" type="Control" parent="."]
script = ExtResource("2_u")

[node name="Icon" type="Sprite2D" parent="."]
texture = ExtResource("3_t")
"""

SMOKE_GD = """extends Node

func run() -> Dictionary:
\tvar failures: Array = []
\tif 1 + 1 != 2:
\t\tfailures.append("math")
\treturn {"passed": failures.is_empty(), "failed": failures.size(), "total": 1, "failures": failures}
"""

BROKEN_TEST_GD = """extends Node

func run() -> Dictionary:
\treturn {"passed": false, "failed": 2, "total": 3, "failures": ["alpha", "beta"]}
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
    tmp = Path(tempfile.mkdtemp(prefix="g416-scans-"))
    project = tmp / "project"
    project.mkdir(parents=True)
    _write(project / "project.godot", PROJECT_GODOT)
    _write(project / "main.tscn", MAIN_TSCN)
    _write(project / "player.gd", PLAYER_GD)
    _write(project / "ui.gd", UI_GD)
    _write(project / "test" / "smoke.gd", SMOKE_GD)
    _write(project / "test" / "broken.gd", BROKEN_TEST_GD)
    (project / "locale").mkdir(parents=True, exist_ok=True)

    appdata = os.environ.get("APPDATA")
    user_dir = Path(appdata) / "Godot" / "app_userdata" / PROJECT_NAME if appdata else None
    if user_dir is not None:
        shutil.rmtree(user_dir, ignore_errors=True)

    checks: list[tuple[str, bool, str]] = []

    def check(name: str, condition: bool, detail: object = "") -> None:
        checks.append((name, bool(condition), str(detail)))

    log = tmp / "g416.log"
    proc, client = _boot(exe, project, log, timeout)
    try:
        # Fixtures: one referenced texture, one orphan.
        used = client.tool(
            "image.generate",
            {"kind": "checker", "width": 32, "height": 32, "cell": 8, "path": "res://art/used.png"},
        )
        dead = client.tool(
            "image.generate",
            {"kind": "noise", "width": 32, "height": 32, "path": "res://art/dead.png"},
        )
        check("texture fixtures written", used.get("ok") is True and dead.get("ok") is True, (used.get("message"), dead.get("message")))

        # --- localization extraction ---------------------------------------
        added = client.tool(
            "localization.mutate",
            {"operations": [{"kind": "translation.add", "path": "res://locale/en.translation", "locale": "en"}]},
        )
        check("translation resource added", added.get("ok") is True, added.get("message"))
        seeded = client.tool(
            "localization.mutate",
            {
                "operations": [
                    {"kind": "message.set", "path": "res://locale/en.translation", "key": "Play", "value": "Play"},
                    {"kind": "message.set", "path": "res://locale/en.translation", "key": "Ghost key", "value": "Ghost"},
                ]
            },
        )
        check("translation seeded", seeded.get("ok") is True, seeded.get("message"))

        extract = client.tool("localization.query", {"action": "extract"})
        data = extract.get("data", {})
        check("extract ok", extract.get("ok") is True, extract.get("message"))
        check("source strings found", int(data.get("source_strings", 0)) >= 3, data.get("source_strings"))
        missing = [item.get("text") for item in data.get("missing", [])]
        check("untranslated string reported", "Settings" in missing, missing)
        check("translated string not reported", "Play" not in missing, missing)
        check("plural form scanned", any("coins" in str(text) for text in missing), missing)
        unused = [str(item) for item in data.get("unused", [])]
        check("stale message reported", "Ghost key" in unused, unused)
        check("missing entries carry a location", all("file" in item and "line" in item for item in data.get("missing", [])), data.get("missing", [])[:2])

        # --- input audit ----------------------------------------------------
        # Define two actions through the tool itself, leave one declared but
        # unused, and leave one action named only by code.
        for name, key in (("move_left", "A"), ("jump", "Space"), ("unused_action", "U")):
            made = client.tool("project.input", {"action": "set", "name": name, "events": [{"type": "key", "keycode": key}]})
            check(f"input action {name} defined", made.get("ok") is True, made.get("message"))
        audit = client.tool("project.input", {"action": "audit"})
        adata = audit.get("data", {})
        check("input audit ok", audit.get("ok") is True, audit.get("message"))
        names = [item.get("name") for item in adata.get("missing", [])]
        check("undefined action reported", "dash_missing" in names, names)
        check("defined actions are not reported", "move_left" not in names and "jump" not in names, names)
        check("orphan action reported as unused", "unused_action" in [str(x) for x in adata.get("unused", [])], adata.get("unused"))
        hit = next((item for item in adata.get("missing", []) if item.get("name") == "dash_missing"), {})
        check("input finding names the file", str(hit.get("file", "")).endswith("player.gd"), hit)

        # --- orphan scan ----------------------------------------------------
        orphans = client.tool("resource.references", {"action": "orphans"})
        odata = orphans.get("data", {})
        check("orphan scan ok", orphans.get("ok") is True, orphans.get("message"))
        paths = [item.get("path") for item in odata.get("orphans", [])]
        check("unreferenced asset reported", "res://art/dead.png" in paths, paths)
        check("referenced asset not reported", "res://art/used.png" not in paths, paths)
        check("orphans carry their size", all("bytes" in item for item in odata.get("orphans", [])), odata.get("orphans", [])[:2])
        check("scan states its caveat", "caveat" in odata, list(odata.keys())[:6])

        # --- test discovery and run ----------------------------------------
        detect = client.tool("test.run", {"action": "detect"})
        ddata = detect.get("data", {})
        check("detect ok", detect.get("ok") is True, detect.get("message"))
        check("no framework means script runner", ddata.get("runner") == "script", ddata.get("runner"))
        check("test scripts discovered", int(ddata.get("script_count", 0)) >= 2, ddata.get("script_count"))
        check("runnable scripts discovered", int(ddata.get("runnable_count", 0)) == ddata.get("script_count"), ddata.get("runnable"))

        _write(project / "addons" / "gut" / "plugin.cfg", '[plugin]\nname="GUT"\ndescription="test runner"\nversion="9.0"\nscript="gut_plugin.gd"\n')
        gut = client.tool("test.run", {"action": "detect"})
        gdata = gut.get("data", {})
        check("gut detected once installed", gdata.get("runner") == "gut", gdata.get("runner"))
        check("gut command is offered", "gut_cmdln.gd" in str(gdata.get("command", "")), gdata.get("command"))

        every = client.tool("test.run", {"all": True})
        edata = every.get("data", {})
        check("all=true runs every script", int(edata.get("file_count", 0)) >= 2, edata.get("file_count"))
        check("passing file counted", int(edata.get("passed_files", 0)) >= 1, edata)
        check("failing file counted", int(edata.get("failed_files", 0)) >= 1, edata)
        check("aggregate verdict is false with a failure", edata.get("passed") is False, edata.get("passed"))
        by_path = {item.get("path"): item for item in edata.get("files", [])}
        check("broken test identified", by_path.get("res://test/broken.gd", {}).get("passed") is False, by_path.keys())
        check("smoke test identified", by_path.get("res://test/smoke.gd", {}).get("passed") is True, by_path.get("res://test/smoke.gd"))
    finally:
        _stop(proc, client)

    failed = 0
    for name, ok, detail in checks:
        if ok:
            print("G416_PASS=", name)
        else:
            failed += 1
            print("G416_FAIL=", name, " ", detail[:400])
    print(f"G416_TOTAL={len(checks)} G416_FAILED={failed}")
    if failed == 0 and not keep:
        shutil.rmtree(tmp, ignore_errors=True)
        if user_dir is not None:
            shutil.rmtree(user_dir, ignore_errors=True)
    else:
        print(f"G416_PROJECT={project}")
    return 1 if failed else 0


def main() -> int:
    parser = argparse.ArgumentParser(description="G416 scan probes")
    parser.add_argument("--exe", default=str(DEFAULT_EXE))
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=240.0)
    args = parser.parse_args()
    return run(Path(args.exe), args.keep, args.timeout)


if __name__ == "__main__":
    sys.exit(main())