"""One-off: open a scene tree context menu and capture the editor window."""

from __future__ import annotations

import json
import os
import shutil
import sys
import tempfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = Path(r"D:\godot-master\godot-master")
sys.path.insert(0, str(REPO / "modules" / "agent" / "benchmarks"))

from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

PROJECT = """config_version=5

[application]

config/name="G310 Shot"
"""
SCENE = """[gd_scene format=3]

[node name="Main" type="Node2D"]

[node name="Player" type="Sprite2D" parent="."]
position = Vector2(32, 48)
"""


def tool(engine, name, arguments, confirm=False):
    params = {"name": name, "arguments": arguments}
    if confirm:
        params["confirm"] = True
    reply = engine.call("tools/call", params)
    return reply["result"]["structuredContent"]


root = Path(tempfile.mkdtemp(prefix="g310-shot-"))
project = root / "project"
project.mkdir(parents=True)
(project / "project.godot").write_text(PROJECT, encoding="utf-8")
(project / "main.tscn").write_text(SCENE, encoding="utf-8")

with V2Engine(exe=DEFAULT_EXE, project=project, token="shot", headless=False, timeout=90.0) as engine:
    tool(engine, "editor.open", {"path": "res://main.tscn"}, confirm=True)
    tool(engine, "editor.view", {"action": "main_screen", "name": "2D"}, confirm=True)
    time.sleep(1.0)
    nodes = tool(engine, "editor.ui_query", {"action": "query", "limit": 1000})["data"]["nodes"]
    tree = next(n for n in nodes if n.get("kind") == "tree" and "SceneTreeEditor" in n.get("path", ""))
    opened = tool(engine, "editor.ui_act", {"action": "context", "target": tree["path"],
                                            "value": "Player"}, confirm=True)
    print("MENU", json.dumps([m.get("item_count") for m in opened.get("data", {}).get("menus", [])]))
    time.sleep(0.05)
    shot = tool(engine, "editor.view", {"action": "screenshot", "space": "window",
                                        "save_to": "user://agent/context.png"})
    print("SHOT", json.dumps({k: shot.get("data", {}).get(k) for k in ("ok", "bytes")}))
    # A PopupMenu is its own OS window, so only the screen capture can show it,
    # and the editor has to be in front for that capture to be usable.
    try:
        import ctypes
        from ctypes import wintypes

        user32 = ctypes.windll.user32
        found = []

        @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
        def _enum(hwnd, _):
            buf = ctypes.create_unicode_buffer(512)
            user32.GetWindowTextW(hwnd, buf, 512)
            if "G310 Shot" in buf.value:
                found.append(hwnd)
            return True

        user32.EnumWindows(_enum, 0)
        if found:
            user32.ShowWindow(found[0], 9)
            user32.SetForegroundWindow(found[0])
            time.sleep(0.4)
    except Exception as exc:  # noqa: BLE001
        print("ACTIVATE_FAILED", exc)
    screen = tool(engine, "editor.view", {"action": "screenshot", "space": "screen",
                                          "save_to": "user://agent/context_screen.png"})
    print("SHOT_SCREEN", json.dumps(screen.get("data", {}).get("bytes")))

user_png = Path(os.environ["APPDATA"]) / "Godot" / "app_userdata" / "G310 Shot" / "agent" / "context.png"
dest = Path(r"D:\godot-master\dsh2-shots\agent-context-menu.png")
if user_png.exists():
    shutil.copy2(user_png, dest)
    print("SAVED", dest, dest.stat().st_size)
else:
    print("MISSING", user_png)

screen_png = Path(os.environ["APPDATA"]) / "Godot" / "app_userdata" / "G310 Shot" / "agent" / "context_screen.png"
screen_dest = Path(r"D:\godot-master\dsh2-shots\agent-context-menu-screen.png")
if screen_png.exists():
    shutil.copy2(screen_png, screen_dest)
    print("SAVED_SCREEN", screen_dest, screen_dest.stat().st_size)

shutil.rmtree(root, ignore_errors=True)
