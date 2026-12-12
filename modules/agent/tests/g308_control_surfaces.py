"""G308: the controls inside the panels, not just the panels.

G306/G307 proved the surfaces switch. This covers what lives on them:
- Tree selection (the scene tree and the file system are Trees, not nodes)
- numeric and toggle controls (inspector spin sliders, check boxes)

Each case writes through a visible label, then reads the widget back.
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

config/name="G308 Controls"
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


def first(engine: V2Engine, query: str, kind: str = "") -> dict:
    args = {"action": "query", "query": query, "limit": 30}
    if kind:
        args["kind"] = kind
    reply = tool(engine, "editor.ui_query", args)
    nodes = reply.get("data", {}).get("nodes", [])
    return nodes[0] if nodes else {}


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()

    root = Path(tempfile.mkdtemp(prefix="g308-controls-"))
    project = root / "project"
    project.mkdir(parents=True)
    (project / "project.godot").write_text(PROJECT_TEXT, encoding="utf-8")
    (project / "main.tscn").write_text(SCENE_TEXT, encoding="utf-8")

    checks: list[tuple[str, bool, object]] = []
    try:
        with V2Engine(exe=args.exe, project=project, token="g308", headless=False, timeout=90.0) as engine:
            tool(engine, "editor.open", {"path": "res://main.tscn"}, confirm=True)
            tool(engine, "editor.view", {"action": "main_screen", "name": "2D"}, confirm=True)
            time.sleep(0.5)

            # 1. the scene tree is a Tree control; its rows are items, not nodes
            tree = first(engine, "", "tree")
            print("TREE", tree.get("type"), tree.get("path"), tree.get("item_count"))
            if tree:
                result = tool(engine, "editor.ui_edit", {"action": "select", "target": tree["path"],
                                                        "value": "Player"}, confirm=True)
                after = first(engine, "", "tree")
                checks.append(("tree_select_item",
                               bool(result.get("ok")) and after.get("selected_text") == "Player",
                               {"ok": result.get("ok"), "code": result.get("code"),
                                "selected": after.get("selected_text")}))

            # 2. inspector numeric controls
            tool(engine, "editor.ui_edit", {"action": "select", "target": "Inspector"}, confirm=True)
            selected = tool(engine, "editor.selection", {"paths": ["Main/Player"]}, confirm=True)
            print("SEL", json.dumps(selected.get("data", {}), ensure_ascii=False)[:400])
            time.sleep(1.0)
            spins = tool(engine, "editor.ui_query", {"action": "query", "limit": 1000})
            ranges = [n for n in spins.get("data", {}).get("nodes", [])
                      if n.get("type") == "EditorSpinSlider"]
            print("RANGES", [(n.get("type"), n.get("value"), n.get("min"), n.get("max"),
                              n.get("path", "")[-40:]) for n in ranges][:8])
            from collections import Counter as _Counter
            print("TYPES", _Counter(n.get("type") for n in spins.get("data", {}).get("nodes", [])).most_common(12))
            print("MATCHED", spins.get("data", {}).get("matched"))
            if ranges:
                target = ranges[0]
                before = float(target.get("value"))
                # Edit a real inspector property, then put it back: the point is that
                # the widget accepts a value, not that the probe keeps the change.
                wanted = 40.0 if before != 40.0 else 24.0
                result = tool(engine, "editor.ui_edit", {"action": "set_value",
                                                        "target": target["path"],
                                                        "value": str(wanted)}, confirm=True)
                restored = tool(engine, "editor.ui_edit", {"action": "set_value",
                                                          "target": target["path"],
                                                          "value": str(before)}, confirm=True)
                checks.append(("range_set_value",
                               bool(result.get("ok")) and result.get("data", {}).get("value") == wanted
                               and bool(restored.get("ok")),
                               {"before": before, "after": result.get("data", {}).get("value"),
                                "wanted": wanted, "restored": restored.get("data", {}).get("value"),
                                "type": target.get("type")}))

            # 3. toggle controls
            toggles = [n for n in tool(engine, "editor.ui_query", {
                "action": "query", "kind": "button", "limit": 80}).get("data", {}).get("nodes", [])
                if n.get("toggle_mode")]
            print("TOGGLES", [(n.get("text"), n.get("pressed"), n.get("path", "")[-30:]) for n in toggles][:6])
            if toggles:
                target = toggles[0]
                result = tool(engine, "editor.ui_edit", {"action": "set_value",
                                                        "target": target["path"],
                                                        "value": "true"}, confirm=True)
                checks.append(("toggle_set_value",
                               bool(result.get("ok")) and result.get("data", {}).get("pressed") is True,
                               {"before": target.get("pressed"), "result": result.get("data", {})}))
    finally:
        if not args.keep:
            shutil.rmtree(root, ignore_errors=True)

    passed = 0
    for name, ok, detail in checks:
        print(f"{'PASS' if ok else 'FAIL'} {name}: {json.dumps(detail, ensure_ascii=False, default=str)[:240]}")
        passed += 1 if ok else 0
    print(f"{passed}/{len(checks)} PASS")
    return 0 if passed == len(checks) else 1


if __name__ == "__main__":
    raise SystemExit(main())
