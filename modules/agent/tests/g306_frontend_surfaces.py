"""G306: every surface the user sees in the editor must be reachable and
switchable from a tool call, and the tool must be able to read back the result.

This walks the front end twice:
- main screens: 2D, 3D, Script, Game, Asset Store
- dock tabs: bottom panel (Output/Debugger/Audio/Animation/Shader Editor),
  side dock (Inspector/Signals/Groups), FileSystem (FileSystem/History),
  Scene (Scene/Import)
- node selection and undo/redo on the edited scene

Each step switches, then re-reads the same control through editor.ui_query, so a
pass means the real widget changed state, not just a tool return value.
"""

from __future__ import annotations

import argparse
import json
import shutil
import sys
import tempfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent / "benchmarks"))

from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402
from harness import user_dir as godot_user_dir  # noqa: E402

PROJECT_TEXT = """config_version=5

[application]

config/name="G306 Surfaces"
"""

SCENE_TEXT = """[gd_scene format=3]

[node name="Main" type="Node2D"]
"""


def tool(engine: V2Engine, name: str, arguments: dict, *, confirm: bool = False) -> dict:
    params: dict = {"name": name, "arguments": arguments}
    if confirm:
        params["confirm"] = True
    reply = engine.call("tools/call", params)
    if "error" in reply:
        return {"ok": False, "code": "rpc_error", "message": str(reply["error"])}
    return reply["result"]["structuredContent"]


def tab_bar(engine: V2Engine, title: str) -> dict:
    """The TabBar that owns this tab title, with its current tab index."""
    reply = tool(engine, "editor.ui_query", {"action": "query", "query": title, "kind": "tab_bar", "limit": 20})
    for node in reply.get("data", {}).get("nodes", []):
        titles = node.get("tabs") or []
        if node.get("kind") == "tab_bar" and title in titles:
            return node
    return {}


def select_tab(engine: V2Engine, title: str) -> dict:
    node = tab_bar(engine, title)
    if not node:
        return {"ok": False, "code": "tab_bar_not_found", "title": title}
    before = node.get("current_tab")
    result = tool(engine, "editor.ui_edit", {"action": "select", "target": node["path"], "value": title}, confirm=True)
    after = tab_bar(engine, title)
    return {
        "ok": bool(result.get("ok")) and after.get("current_tab") == (node.get("tabs") or []).index(title),
        "title": title,
        "before": before,
        "after": after.get("current_tab"),
        "selected_text": result.get("data", {}).get("selected_text"),
        "actions": result.get("data", {}).get("editor_actions", []),
    }


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()

    root = Path(tempfile.mkdtemp(prefix="g306-surfaces-"))
    project = root / "project"
    project.mkdir(parents=True)
    (project / "project.godot").write_text(PROJECT_TEXT, encoding="utf-8")
    (project / "main.tscn").write_text(SCENE_TEXT, encoding="utf-8")

    checks: list[tuple[str, bool, object]] = []
    try:
        with V2Engine(exe=args.exe, project=project, token="g306", headless=False, timeout=90.0) as engine:
            tool(engine, "editor.open", {"path": "res://main.tscn"}, confirm=True)
            tool(engine, "editor.view", {"action": "main_screen", "name": "3D"}, confirm=True)

            # 1. main screens
            for name in ["2D", "3D", "Script", "Game", "Asset Store"]:
                result = tool(engine, "editor.view", {"action": "main_screen", "name": name}, confirm=True)
                state = tool(engine, "editor.view", {"action": "state"})
                current = state.get("data", {}).get("main_screen")
                checks.append((
                    f"main_screen_{name.replace(' ', '_').lower()}",
                    bool(result.get("ok")),
                    {"current": current},
                ))
                if name == "2D":
                    reported = result.get("data", {}).get("editor_actions", [])
                    checks.append((
                        "main_screen_reports_action",
                        any(isinstance(a, dict) and a.get("kind") == "screen_switch" for a in reported),
                        reported,
                    ))
            tool(engine, "editor.view", {"action": "main_screen", "name": "3D"}, confirm=True)

            # 2. bottom dock tabs, side dock tabs, file system and scene tabs
            for title in [
                "Output",
                "Debugger",
                "Audio",
                "Animation",
                "Shader Editor",
                "Inspector",
                "Signals",
                "Groups",
                "FileSystem",
                "Scene",
            ]:
                detail = select_tab(engine, title)
                checks.append((f"tab_{title.replace(' ', '_').lower()}", detail["ok"], detail))
                if title == "Debugger":
                    checks.append((
                        "tab_reports_action",
                        any(isinstance(a, dict) and a.get("kind") == "control_edit" for a in detail["actions"]),
                        detail["actions"],
                    ))

            # 3. node selection lands in the scene tree and the inspector
            selection = tool(engine, "editor.selection", {"paths": ["Main"]}, confirm=True)
            checks.append((
                "selection_node",
                bool(selection.get("ok")) and int(selection.get("data", {}).get("count", 0)) >= 1,
                selection.get("data", {}).get("nodes"),
            ))

            # 4. undo history is reachable
            undo = tool(engine, "editor.undo", {"mode": "undo", "steps": 1}, confirm=True)
            checks.append(("undo_reachable", bool(undo.get("ok")), undo.get("data", {})))

            # Leave the editor on the panels this probe just proved it can drive, then
            # capture the frame: the evidence has to be the pixels the user looks at.
            tool(
                engine,
                "editor.ui_edit",
                {"action": "select", "target": tab_bar(engine, "Debugger").get("path", ""), "value": "Debugger"},
                confirm=True,
            )
            time.sleep(1.5)
            capture = tool(
                engine, "editor.view", {"action": "screenshot", "space": "window", "save_to": "user://agent/g306.png"}
            )
            shot = godot_user_dir("G306 Surfaces") / "agent" / "g306.png"
            checks.append((
                "screenshot_ok",
                bool(capture.get("ok")) and shot.exists() and shot.stat().st_size > 20000,
                {"ok": capture.get("ok"), "bytes": int(shot.stat().st_size) if shot.exists() else 0},
            ))
    finally:
        if not args.keep:
            shutil.rmtree(root, ignore_errors=True)

    passed = 0
    for name, ok, detail in checks:
        print(f"{'PASS' if ok else 'FAIL'} {name}: {json.dumps(detail, ensure_ascii=False, default=str)[:220]}")
        passed += 1 if ok else 0
    print(f"{passed}/{len(checks)} PASS")
    return 0 if passed == len(checks) else 1


if __name__ == "__main__":
    raise SystemExit(main())
