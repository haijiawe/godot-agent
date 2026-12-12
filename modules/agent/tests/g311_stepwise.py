"""G311: five consecutive frontend actions, one capture after each.

Proves the point the user keeps asking about: every step the agent takes is a
real, visible change in the editor, not a state write that only reports success.
"""

from __future__ import annotations

import json
import os
import shutil
import sys
import tempfile
import time
from pathlib import Path

REPO = Path(r"D:\godot-master\godot-master")
sys.path.insert(0, str(REPO / "modules" / "agent" / "benchmarks"))

from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

PROJECT = """config_version=5

[application]

config/name="G311 Steps"
"""
SCENE = """[gd_scene format=3]

[node name="Main" type="Node2D"]

[node name="Player" type="Sprite2D" parent="."]
position = Vector2(32, 48)
"""
SCRIPT = """extends Node2D

func _ready() -> void:
\tprint("g311")
"""


def tool(engine, name, arguments, confirm=True):
    params = {"name": name, "arguments": arguments}
    if confirm:
        params["confirm"] = True
    reply = engine.call("tools/call", params)
    return reply["result"]["structuredContent"]


root = Path(tempfile.mkdtemp(prefix="g311-steps-"))
project = root / "project"
project.mkdir(parents=True)
(project / "project.godot").write_text(PROJECT, encoding="utf-8")
(project / "main.tscn").write_text(SCENE, encoding="utf-8")
(project / "main.gd").write_text(SCRIPT, encoding="utf-8")

results = []
with V2Engine(exe=DEFAULT_EXE, project=project, token="g311", headless=False, timeout=90.0) as engine:
    tool(engine, "editor.open", {"path": "res://main.tscn"})
    time.sleep(0.6)
    nodes = tool(engine, "editor.ui_query", {"action": "query", "limit": 1000})["data"]["nodes"]
    tree = next(n for n in nodes if n.get("kind") == "tree" and "SceneTreeEditor" in n.get("path", ""))
    dock = next(n for n in nodes if "TabBar" in n.get("path", "") and "Dock" in n.get("path", ""))

    steps = [
        ("1-script-screen", "editor.view", {"action": "main_screen", "name": "Script"}),
        ("2-open-script", "editor.open", {"path": "res://main.gd"}),
        ("3-debugger-dock", "editor.ui_edit", {"action": "select", "target": "Debugger", "value": "Debugger"}),
        ("4-select-player", "editor.ui_edit", {"action": "select", "target": tree["path"], "value": "Player"}),
        ("5-back-to-2d", "editor.view", {"action": "main_screen", "name": "2D"}),
    ]
    for tag, name, arguments in steps:
        reply = tool(engine, name, arguments)
        time.sleep(0.5)
        shot = tool(engine, "editor.view", {"action": "screenshot", "space": "window",
                                            "save_to": f"user://agent/step_{tag}.png"})
        results.append({"step": tag, "code": reply.get("code"),
                        "actions": [a.get("kind") for a in reply.get("data", {}).get("editor_actions", [])],
                        "editor_state": (reply.get("data", {}).get("editor_state") or None),
                        "bytes": shot.get("data", {}).get("bytes")})
        print(json.dumps(results[-1], ensure_ascii=False)[:200])

user_dir = Path(os.environ["APPDATA"]) / "Godot" / "app_userdata" / "G311 Steps" / "agent"
dest_dir = Path(r"D:\godot-master\dsh2-shots")
for tag, _, _ in steps:
    src = user_dir / f"step_{tag}.png"
    if src.exists():
        shutil.copy2(src, dest_dir / f"step-{tag}.png")
        print("SAVED", f"step-{tag}.png", src.stat().st_size)

shutil.rmtree(root, ignore_errors=True)
