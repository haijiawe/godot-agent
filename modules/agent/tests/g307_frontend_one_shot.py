"""G307: one call has to be enough to move a visible front-end control, and
dialogs must be reachable.

G306 proved the surfaces switch when the caller passes a node path. That is two
round trips: query, then act. This probe passes only a visible label, the way a
model reading the screen would, and checks that:
- a tab title selects the right tab on its own
- an editor dialog can be found and dismissed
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
sys.path.insert(0, str(HERE.parent / "benchmarks"))

from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

PROJECT_TEXT = """config_version=5

[application]

config/name="G307 One Shot"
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
    reply = tool(engine, "editor.ui_query", {"action": "query", "query": title,
                                             "kind": "tab_bar", "limit": 20})
    for node in reply.get("data", {}).get("nodes", []):
        if node.get("kind") == "tab_bar" and title in (node.get("tabs") or []):
            return node
    return {}


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()

    root = Path(tempfile.mkdtemp(prefix="g307-oneshot-"))
    project = root / "project"
    project.mkdir(parents=True)
    (project / "project.godot").write_text(PROJECT_TEXT, encoding="utf-8")

    checks: list[tuple[str, bool, object]] = []
    try:
        with V2Engine(exe=args.exe, project=project, token="g307", headless=False, timeout=90.0) as engine:
            tool(engine, "editor.view", {"action": "main_screen", "name": "3D"}, confirm=True)

            # 1. a bare tab title is enough to move the bottom dock
            for title, index in [("Debugger", 1), ("Output", 0), ("Shader Editor", 4)]:
                result = tool(engine, "editor.ui_edit", {"action": "select", "target": title}, confirm=True)
                after = tab_bar(engine, "Output")
                checks.append((f"oneshot_{title.replace(' ', '_').lower()}",
                               bool(result.get("ok")) and after.get("current_tab") == index,
                               {"ok": result.get("ok"), "code": result.get("code"),
                                "current_tab": after.get("current_tab"), "expected": index}))

            # 2. dialogs are visible to the agent, and closable without touching data
            probe = tool(engine, "editor.ui_act", {"action": "menubar", "target": "__probe__",
                                                   "value": ""}, confirm=True)
            menus = probe.get("data", {}).get("menus", [])
            print("MENUS", menus)

            opened = None
            for title in menus:
                for item in ["项目设置...", "项目设置", "Project Settings...", "Project Settings"]:
                    result = tool(engine, "editor.ui_act", {"action": "menubar", "target": title,
                                                            "value": item}, confirm=True)
                    if result.get("ok"):
                        opened = result
                        break
                if opened:
                    break
            checks.append(("menubar_item_activated", bool(opened),
                           opened.get("data", {}) if opened else probe.get("data", {})))

            time.sleep(1.0)
            dialogs = tool(engine, "editor.ui_query", {"action": "dialogs", "limit": 10})
            dialog_nodes = dialogs.get("data", {}).get("nodes", [])
            checks.append(("dialog_open", bool(opened and opened.get("ok")) and bool(dialog_nodes),
                           {"open": opened.get("data", {}) if opened else None,
                            "dialogs": [d.get("title") or d.get("name") for d in dialog_nodes]}))

            # A modal lives in its own OS window, so space=screen can capture it but
            # also picks up whatever the user brought to the front. Keep the default
            # window shot for the archived evidence and let the assertion above
            # prove the dialog exists.
            shot = tool(engine, "editor.view", {"action": "screenshot", "space": "window",
                                               "save_to": "user://agent/g307.png"})
            checks.append(("dialog_screenshot", bool(shot.get("ok")), shot.get("data", {}).get("path")))

            closed = None
            if dialog_nodes:
                closed = tool(engine, "editor.ui_act", {"action": "dialog",
                                                       "target": dialog_nodes[0]["path"],
                                                       "value": "cancel"}, confirm=True)
            time.sleep(0.5)
            still = tool(engine, "editor.ui_query", {"action": "dialogs", "limit": 10})
            checks.append(("dialog_closed",
                           bool(closed and closed.get("ok")) and not still.get("data", {}).get("nodes"),
                           {"close": closed.get("data", {}) if closed else None,
                            "remaining": [d.get("name") for d in still.get("data", {}).get("nodes", [])]}))
    finally:
        if not args.keep:
            shutil.rmtree(root, ignore_errors=True)

    passed = 0
    for name, ok, detail in checks:
        print(f"{'PASS' if ok else 'FAIL'} {name}: {json.dumps(detail, ensure_ascii=False, default=str)[:260]}")
        passed += 1 if ok else 0
    print(f"{passed}/{len(checks)} PASS")
    return 0 if passed == len(checks) else 1


if __name__ == "__main__":
    raise SystemExit(main())
