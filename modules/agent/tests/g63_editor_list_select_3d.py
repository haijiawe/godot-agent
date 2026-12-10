"""G63: editor.view exposes the 3D list-select tool mode."""
from __future__ import annotations

import argparse
import shutil
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
parser.add_argument("--headful", action="store_true", help="run with a real window")
args = parser.parse_args()

passed = 0
failed = 0


def check(name: str, condition: bool, detail: object = "") -> None:
    global passed, failed
    if condition:
        passed += 1
        print(f"PASS {name}")
    else:
        failed += 1
        print(f"FAIL {name} {detail}")


def view(engine: V2Engine, action: str, **extra: object) -> dict:
    return engine.tool("editor.view", {"action": action, **extra})["data"]


def tool_error(engine: V2Engine, name: str, arguments: dict) -> dict:
    reply = engine.call("tools/call", {"name": name, "arguments": arguments, "dry_run": False})
    return reply["result"]["structuredContent"]


def tool_dry(engine: V2Engine, name: str, arguments: dict) -> dict:
    reply = engine.call("tools/call", {"name": name, "arguments": arguments, "dry_run": True})
    return reply["result"]["structuredContent"]


root = Path(tempfile.mkdtemp(prefix="g63-list-select-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g61-project", project)
    with V2Engine(exe=args.exe, project=project, token="g63", headless=not args.headful) as engine:
        names = {tool["name"] for tool in engine.call("tools/list", {})["result"]["tools"]}
        check("tool count is at least 59", len(names) >= 59, len(names))

        opened = engine.tool("scene.open", {"path": "res://g61_3d.tscn"})["data"]
        check("3D scene opens", opened.get("path") == "res://g61_3d.tscn", str(opened))
        initial = view(engine, "state")
        check("main screen is 3D", initial.get("space") == "3d", str(initial))
        check("initial 3D tool mode is transform", initial.get("tool_mode_3d") == "transform", str(initial))

        selected = view(engine, "tool_mode", name="list_select")
        check("list_select switches", selected.get("applied") is True, str(selected))
        check("list_select reports current", selected.get("current") == "list_select", str(selected))
        check("list_select keeps 3D space", selected.get("space") == "3d", str(selected))

        state = view(engine, "state")
        check("state reads list_select", state.get("tool_mode_3d") == "list_select", str(state))

        again = view(engine, "tool_mode", name="list_select")
        check("list_select is idempotent", again.get("applied") is True and again.get("current") == "list_select", str(again))

        moved = view(engine, "tool_mode", name="move")
        check("move still works", moved.get("applied") is True and moved.get("current") == "move", str(moved))

        view(engine, "tool_mode", name="list_select")
        dry = tool_dry(engine, "editor.view", {"action": "tool_mode", "name": "transform"})["data"]
        check("dry run reports requested mode", dry.get("current") == "transform", str(dry))
        check("dry run does not apply", dry.get("applied") is False, str(dry))
        check("dry run leaves list_select", view(engine, "state").get("tool_mode_3d") == "list_select")

        invalid = tool_error(engine, "editor.view", {"action": "tool_mode", "name": "nope"})
        supported = (invalid.get("data") or {}).get("supported") or []
        check("invalid mode is rejected", invalid.get("ok") is False, str(invalid))
        check("supported lists list_select", "list_select" in supported, str(supported))

        restored = view(engine, "tool_mode", name="select")
        check("select restores", restored.get("applied") is True and restored.get("current") == "select", str(restored))
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"\n{passed} passed, {failed} failed")
sys.exit(1 if failed else 0)
