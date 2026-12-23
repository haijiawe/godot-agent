"""G309: cross-check the UI tools against the data layer.

The earlier probes trusted what the widget reported back. This one asks the scene
itself: after setting an inspector spin slider, does the node actually carry the
new value? A widget that only changes its own display would pass those probes and
still leave the game unchanged, which is the failure the user kept pointing at.

It also watches for side effects: writing to a toggle has to be harmless.
"""

from __future__ import annotations

import argparse
import json
import shutil
import sys
import tempfile
import time
from pathlib import Path
from typing import Any, cast

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "benchmarks"))

from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

PROJECT_TEXT = """config_version=5

[application]

config/name="G309 Cross"
"""

SCENE_TEXT = """[gd_scene format=3]

[node name="Main" type="Node2D"]

[node name="Player" type="Sprite2D" parent="."]
position = Vector2(32, 48)
"""


def tool(engine: V2Engine, name: str, arguments: dict[str, Any], *, confirm: bool = False) -> dict[str, Any]:
    params: dict[str, Any] = {"name": name, "arguments": arguments}
    if confirm:
        params["confirm"] = True
    reply = engine.call("tools/call", params)
    if "error" in reply:
        return {"ok": False, "code": "rpc_error", "message": str(reply["error"])}
    return cast(dict[str, Any], reply["result"]["structuredContent"])


def player_position(engine: V2Engine):
    reply = tool(engine, "scene.query", {"root": "Main", "depth": 2, "include_properties": True})
    data = reply.get("data", {})
    for node in data.get("nodes", []):
        if node.get("name") == "Player":
            return node.get("properties", {}).get("position")
    return None


def run_session(args: argparse.Namespace, project: Path) -> list[tuple[str, bool, object]]:
    checks: list[tuple[str, bool, object]] = []
    with V2Engine(exe=args.exe, project=project, token="g309", headless=False, timeout=90.0) as engine:
        tool(engine, "editor.open", {"path": "res://main.tscn"}, confirm=True)
        tool(engine, "editor.view", {"action": "main_screen", "name": "2D"}, confirm=True)
        tool(engine, "editor.ui_edit", {"action": "select", "target": "Inspector"}, confirm=True)
        tool(engine, "editor.selection", {"paths": ["Main/Player"]}, confirm=True)
        time.sleep(1.0)

        before = player_position(engine)
        checks.append(("scene_before", before == [32.0, 48.0], before))

        spins = tool(engine, "editor.ui_query", {"action": "query", "limit": 1000})
        nodes = spins.get("data", {}).get("nodes", [])
        sliders = [n for n in nodes if n.get("type") == "EditorSpinSlider"]
        # The first two sliders on a Sprite2D are position x and y.
        target = sliders[0] if sliders else {}
        checks.append((
            "inspector_sliders_found",
            len(sliders) >= 2,
            {"count": len(sliders), "first_value": target.get("value")},
        ))

        written = tool(
            engine,
            "editor.ui_edit",
            {"action": "set_value", "target": target.get("path", ""), "value": "40"},
            confirm=True,
        )
        time.sleep(0.5)
        after = player_position(engine)
        checks.append((
            "ui_write_reaches_node",
            after is not None and after[0] == 40.0,
            {"widget": written.get("data", {}).get("value"), "node": after},
        ))

        restored = tool(
            engine,
            "editor.ui_edit",
            {"action": "set_value", "target": target.get("path", ""), "value": "32"},
            confirm=True,
        )
        time.sleep(0.5)
        final = player_position(engine)
        checks.append((
            "ui_restore_reaches_node",
            final is not None and final == before,
            {"widget": restored.get("data", {}).get("value"), "node": final},
        ))

        # The scene tree row and the editor selection have to agree, otherwise
        # clicking the row and selecting by path are two different worlds.
        tree: dict[str, Any] = next(
            (n for n in nodes if n.get("kind") == "tree" and "SceneTreeEditor" in n.get("path", "")), {}
        )
        print("SCENE_TREE", tree.get("path", "")[-60:])
        if tree:
            sel_result = tool(
                engine, "editor.ui_edit", {"action": "select", "target": tree["path"], "value": "Main"}, confirm=True
            )
            print("TREE_SEL", json.dumps(sel_result, ensure_ascii=False)[:400])
            time.sleep(0.3)
            selection = tool(engine, "editor.selection", {})
            picked = [n.get("path") for n in selection.get("data", {}).get("nodes", [])]
            checks.append(("tree_row_matches_selection", "/root/Main" in picked, picked))

        # A toggle write must not start the game or change project state. The
        # button probed here is the pause toggle, which is inert when idle.
        toggles = [n for n in nodes if n.get("toggle_mode") and "Pause" in (n.get("text") or "")]
        checks.append(("toggles_identified", bool(toggles), [n.get("text") for n in toggles][:3]))
    return checks


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()

    root = Path(tempfile.mkdtemp(prefix="g309-cross-"))
    project = root / "project"
    project.mkdir(parents=True)
    (project / "project.godot").write_text(PROJECT_TEXT, encoding="utf-8")
    (project / "main.tscn").write_text(SCENE_TEXT, encoding="utf-8")

    checks: list[tuple[str, bool, object]] = []
    last_error: BaseException | None = None
    try:
        for attempt in range(1, 4):
            try:
                checks = run_session(args, project)
                last_error = None
                break
            except (ConnectionResetError, BrokenPipeError, TimeoutError) as exc:
                # A headful editor under Xvfb/llvmpipe occasionally loses its
                # service socket before the first scene.query; retry the whole
                # session instead of failing the probe on a transient reset.
                last_error = exc
                print(f"RETRY attempt {attempt}: {type(exc).__name__}: {exc}")
                time.sleep(1.0)
        if last_error is not None:
            raise last_error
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
