#!/usr/bin/env python3
"""G414: scene.validate resolves node paths in scripts against the scene tree.

A rename or a delete inside a scene does not touch `$Path`, `get_node("...")`,
`%Unique` or `[connection]`, so the breakage only appears at runtime. The probe
builds a small project with one good and several broken references and drives a
real headless editor over the external bridge:

  * a path that resolves is not reported, a path that does not is reported with
    file, line, kind and the node it was resolved from;
  * a path that crosses an instanced sub-scene is counted as unresolved instead
    of being reported as a violation (the sub-scene is not loaded);
  * `%UniqueName` is judged against `unique_name_in_owner`;
  * `[connection]` endpoints are judged too;
  * the staged session overlay is what gets validated, not the on-disk copy.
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
TOKEN = "g414-scene-validate-token"
PROJECT_NAME = "g414-scene-validate"

PROJECT_GODOT = """; Engine configuration file.
config_version=5

[application]

config/name="g414-scene-validate"
config/features=PackedStringArray("4.8")
run/main_scene="res://main.tscn"
"""

PLAYER_GD = """extends Node2D

func _ready() -> void:
\t$Body.position = Vector2.ZERO
\t$Ghost.position = Vector2.ZERO
\tvar deep = $HUD/Label
\tget_node("Body")
\thas_node("Nope")
\t# $CommentOnly is not code
\tprint("$NotAPath")
"""

MAIN_TSCN = """[gd_scene load_steps=3 format=3]

[ext_resource type="Script" path="res://player.gd" id="1_p"]
[ext_resource type="PackedScene" path="res://hud.tscn" id="2_h"]

[node name="Main" type="Node2D"]
script = ExtResource("1_p")

[node name="HUD" parent="." instance=ExtResource("2_h")]

[node name="Body" type="StaticBody2D" parent="."]

[connection signal="pressed" from="HUD/Button" to="Body" method="_on_pressed"]
[connection signal="pressed" from="Body" to="Missing" method="_on_missing"]
"""

HUD_TSCN = """[gd_scene format=3]

[node name="HUD" type="Control"]

[node name="Label" type="Label" parent="."]

[node name="Button" type="Button" parent="."]
"""

PLAIN_GD = """extends Control

func _ready() -> void:
\tvar title = %Title
\tprint(title)
"""

PLAIN_TSCN = """[gd_scene load_steps=2 format=3]

[ext_resource type="Script" path="res://plain.gd" id="1_p"]

[node name="Plain" type="Control"]
script = ExtResource("1_p")

[node name="Label" type="Label" parent="."]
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


def _violations(result: dict) -> list[dict]:
    return [item for item in result.get("data", {}).get("violations", []) if isinstance(item, dict)]


def _find(items: list[dict], **fields: object) -> dict | None:
    for item in items:
        if all(str(item.get(key)) == str(value) for key, value in fields.items()):
            return item
    return None


def run(exe: Path, keep: bool, timeout: float) -> int:
    tmp = Path(tempfile.mkdtemp(prefix="g414-scene-validate-"))
    project = tmp / "project"
    project.mkdir(parents=True)
    _write(project / "project.godot", PROJECT_GODOT)
    _write(project / "player.gd", PLAYER_GD)
    _write(project / "main.tscn", MAIN_TSCN)
    _write(project / "hud.tscn", HUD_TSCN)
    _write(project / "plain.gd", PLAIN_GD)
    _write(project / "plain.tscn", PLAIN_TSCN)

    appdata = os.environ.get("APPDATA")
    user_dir = Path(appdata) / "Godot" / "app_userdata" / PROJECT_NAME if appdata else None
    if user_dir is not None:
        shutil.rmtree(user_dir, ignore_errors=True)

    checks: list[tuple[str, bool, str]] = []

    def check(name: str, condition: bool, detail: object = "") -> None:
        checks.append((name, bool(condition), str(detail)))

    log = tmp / "g414.log"
    proc, client = _boot(exe, project, log, timeout)
    try:
        result = client.tool("scene.validate", {})
        check("validate ok", result.get("ok") is True, result.get("message"))
        data = result.get("data", {})
        check("scenes scanned", int(data.get("scenes_scanned", 0)) >= 2, data.get("scenes_scanned"))

        hits = _violations(result)
        ghost = _find(hits, kind="$", path="Ghost")
        check("broken $ path reported", ghost is not None, hits[:3])
        if ghost is not None:
            check("violation carries the scene", ghost.get("scene") == "res://main.tscn", ghost.get("scene"))
            check("violation carries the script", ghost.get("script") == "res://player.gd", ghost.get("script"))
            lines = PLAYER_GD.splitlines()
            line = int(ghost.get("line", 0))
            check(
                "line points at the path",
                line > 0 and "Ghost" in lines[line - 1],
                (line, lines[line - 1] if 0 < line <= len(lines) else ""),
            )

        check("get_node literal is judged", _find(hits, kind="has_node", path="Nope") is not None, hits[:4])
        check("resolving path is silent", _find(hits, path="Body") is None, hits[:4])
        check("comment and string are not scanned", _find(hits, path="CommentOnly") is None and _find(hits, path="NotAPath") is None, hits[:4])

        missing_conn = _find(hits, kind="connection.to", path="Missing")
        check("dead connection endpoint reported", missing_conn is not None, hits[:4])

        unique = _find(hits, kind="%", path="%Title")
        check("missing unique name reported", unique is not None, hits[:4])

        check(
            "instanced sub-scene path is not a violation",
            _find(hits, path="HUD/Label") is None,
            hits[:4],
        )
        check("instanced paths counted", int(data.get("unresolved_via_instance", 0)) >= 1, data.get("unresolved_via_instance"))

        # The staged overlay, not the disk copy, is what gets validated.
        fix = client.tool(
            "workspace.write",
            {
                "path": "res://player.gd",
                "content": PLAYER_GD.replace('\t$Ghost.position = Vector2.ZERO\n', ""),
                "overwrite": True,
            },
        )
        check("staged script write ok", fix.get("ok") is True, fix.get("message"))
        after = client.tool("scene.validate", {"path": "res://main.tscn"})
        check("staged text removes the violation", _find(_violations(after), path="Ghost") is None, _violations(after)[:3])
        check(
            "staged text keeps the rest",
            _find(_violations(after), kind="has_node", path="Nope") is not None,
            _violations(after)[:3],
        )

        clean = client.tool("scene.validate", {"path": "res://hud.tscn"})
        check("clean scene has no violations", _violations(clean) == [], _violations(clean))
        check("clean scene still counts", int(clean.get("data", {}).get("scenes_scanned", 0)) == 1, clean.get("data", {}).get("scenes_scanned"))
    finally:
        _stop(proc, client)

    failed = 0
    for name, ok, detail in checks:
        if ok:
            print("G414_PASS=", name)
        else:
            failed += 1
            print("G414_FAIL=", name, " ", detail[:400])
    print(f"G414_TOTAL={len(checks)} G414_FAILED={failed}")
    if failed == 0 and not keep:
        shutil.rmtree(tmp, ignore_errors=True)
        if user_dir is not None:
            shutil.rmtree(user_dir, ignore_errors=True)
    else:
        print(f"G414_PROJECT={project}")
    return 1 if failed else 0


def main() -> int:
    parser = argparse.ArgumentParser(description="G414 scene validate probe")
    parser.add_argument("--exe", default=str(DEFAULT_EXE))
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=240.0)
    args = parser.parse_args()
    return run(Path(args.exe), args.keep, args.timeout)


if __name__ == "__main__":
    sys.exit(main())