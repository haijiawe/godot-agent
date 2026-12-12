"""G310: raw input surfaces - right click menus, typed keys and wheel scrolling.

Up to G309 the agent could reach every panel and control, but the three input
paths a user actually uses were still missing: opening a context menu, typing a
key (shortcuts, Escape, Enter) and scrolling a list. This probe exercises all
three against the real editor and reads the result back.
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

config/name="G310 Input"
"""

SCENE_TEXT = """[gd_scene format=3]

[node name="Main" type="Node2D"]

[node name="Player" type="Sprite2D" parent="."]
position = Vector2(32, 48)
"""


def tool(engine: V2Engine, name: str, arguments: dict, *, confirm: bool = False) -> dict:
    params: dict = {"name": name, "arguments": arguments}
    if confirm:
        params["confirm"] = True
    reply = engine.call("tools/call", params)
    if "error" in reply:
        return {"ok": False, "code": "rpc_error", "message": str(reply["error"])}
    return reply["result"]["structuredContent"]


def visible_popups(engine: V2Engine) -> list[dict]:
    reply = tool(engine, "editor.ui_query", {"action": "dialogs", "limit": 200, "include_menu_items": True})
    return reply.get("data", {}).get("nodes", [])


def find_tree(nodes: list[dict], marker: str) -> dict:
    return next((n for n in nodes if n.get("kind") == "tree" and marker in n.get("path", "")), {})


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()

    root = Path(tempfile.mkdtemp(prefix="g310-input-"))
    project = root / "project"
    project.mkdir(parents=True)
    (project / "project.godot").write_text(PROJECT_TEXT, encoding="utf-8")
    (project / "main.tscn").write_text(SCENE_TEXT, encoding="utf-8")

    checks: list[tuple[str, bool, object]] = []
    try:
        with V2Engine(exe=args.exe, project=project, token="g310", headless=False, timeout=90.0) as engine:
            tool(engine, "editor.open", {"path": "res://main.tscn"}, confirm=True)
            tool(engine, "editor.view", {"action": "main_screen", "name": "2D"}, confirm=True)
            time.sleep(1.0)

            nodes = tool(engine, "editor.ui_query", {"action": "query", "limit": 1000}).get("data", {}).get("nodes", [])
            tree = find_tree(nodes, "SceneTreeEditor")
            checks.append(("scene_tree_found", bool(tree), tree.get("path", "")[-50:]))

            # 1. Right click a scene tree row: the editor must build its own menu.
            context = tool(engine, "editor.ui_act", {"action": "context", "target": tree.get("path", ""),
                                                    "value": "Player"}, confirm=True)
            menus = context.get("data", {}).get("menus", [])
            checks.append(("context_opens_menu", bool(menus),
                           {"code": context.get("code"), "menus": [m.get("path", "")[-40:] for m in menus],
                            "items": [i.get("text") for i in (menus[0].get("items", []) if menus else [])][:8]}))

            # 2. The open menu has to be discoverable, otherwise the model cannot
            #    know what it may click next.
            popups = visible_popups(engine)
            checks.append(("menu_visible_in_query", bool(popups),
                           [{"path": n.get("path", "")[-40:], "items": n.get("item_count")} for n in popups][:3]))

            # 3. Escape must close it again - that is a real key event, not a state write.
            escape = tool(engine, "editor.ui_act", {"action": "key", "value": "Escape"}, confirm=True)
            time.sleep(0.4)
            still_open = visible_popups(engine)
            checks.append(("escape_closes_menu", not still_open,
                           {"key": escape.get("code"), "left": len(still_open)}))

            # 4. A key must reach a focused control: type into the inspector's
            #    search-free LineEdit and read the text back.
            lines = [n for n in nodes if n.get("type") == "LineEdit" and n.get("editable")]
            line = lines[0] if lines else {}
            if line:
                tool(engine, "editor.ui_edit", {"action": "focus", "target": line["path"]}, confirm=True)
                typed = tool(engine, "editor.ui_act", {"action": "key", "value": "A"}, confirm=True)
                time.sleep(0.3)
                after = tool(engine, "editor.ui_query", {"action": "query", "query": line.get("name", ""),
                                                        "limit": 50}).get("data", {}).get("nodes", [])
                text = next((n.get("text") for n in after if n.get("path") == line["path"]), None)
                checks.append(("key_types_into_focused", typed.get("code") == "ok" and bool(text),
                               {"key": typed.get("code"), "text": text}))
            else:
                checks.append(("key_types_into_focused", False, "no editable LineEdit"))

            # 5. Wheel: scrolling a list has to move its scrollbar. Only lists with
            #    overflow can move, so the first responsive one is the evidence.
            scrollables = [n for n in nodes if n.get("type") in ("ScrollContainer", "ItemList", "Tree")]
            moved = None
            for scroller in scrollables[:10]:
                down = tool(engine, "editor.ui_act", {"action": "scroll", "target": scroller["path"],
                                                     "value": "down"}, confirm=True)
                payload = down.get("data", {})
                before = payload.get("before")
                after_value = payload.get("after")
                if down.get("code") == "ok" and (before != after_value or payload.get("scrolled_to")):
                    moved = {"type": scroller.get("type"), "before": before, "after": after_value,
                             "scrolled_to": payload.get("scrolled_to"), "path": scroller.get("path", "")[-40:]}
                    break
            checks.append(("scroll_moves_list", moved is not None, moved or {"tried": len(scrollables[:10])}))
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
