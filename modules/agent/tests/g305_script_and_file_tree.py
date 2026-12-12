"""G305: writing a script must open it in the script editor, and a written file
must appear in the file system tree.

G304 proved the scene tree changes; this covers the two panels that stayed inert:
- a fresh `res://main.gd` never showed up in the FileSystem dock
- the script editor stayed on its empty welcome page instead of opening the file

Both are single-write checks so a failure points at one code path.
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

config/name="G305 Script"
"""

SCRIPT_TEXT = """extends Node
## G305 probe: this file must appear in the file system tree and open in the
## script editor as soon as the agent writes it.

func _ready() -> void:
	print("g305")
"""


def tool(engine: V2Engine, name: str, arguments: dict, *, confirm: bool = False) -> dict:
    params: dict = {"name": name, "arguments": arguments}
    if confirm:
        params["confirm"] = True
    reply = engine.call("tools/call", params)
    if "error" in reply:
        return {"ok": False, "code": "rpc_error", "message": str(reply["error"])}
    return reply["result"]["structuredContent"]


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()

    root = Path(tempfile.mkdtemp(prefix="g305-script-"))
    project = root / "project"
    project.mkdir(parents=True)
    (project / "project.godot").write_text(PROJECT_TEXT, encoding="utf-8")

    checks: list[tuple[str, bool, object]] = []
    try:
        with V2Engine(exe=args.exe, project=project, token="g305", headless=False, timeout=90.0) as engine:
            write_result = tool(engine, "workspace.write", {
                "path": "res://main.gd",
                "content": SCRIPT_TEXT,
                "overwrite": True,
            }, confirm=True)
            checks.append(("write_ok", write_result.get("ok") is True, write_result.get("code")))

            actions = write_result.get("data", {}).get("editor_actions", [])
            script_actions = [a for a in actions if isinstance(a, dict) and a.get("kind") == "script_open"]
            checks.append(("script_open_reported", bool(script_actions), actions))
            checks.append(("script_open_ok", bool(script_actions) and bool(script_actions[0].get("ok")),
                           script_actions[0] if script_actions else {}))

            # The file system dock must list the new script: querying the tree is
            # the same data the dock renders, so a missing entry here means the
            # panel the user sees is empty too.
            files = tool(engine, "workspace.read", {"path": "res://", "mode": "tree", "depth": 1})
            names = [e.get("name", "") if isinstance(e, dict) else str(e)
                     for e in files.get("data", {}).get("entries", [])]
            checks.append(("file_tree_lists_script", "main.gd" in names, names))

            # Opening the tab is not enough: the editor keeps the 2D/3D view in
            # front and the script editor stays on its welcome page, which is exactly
            # what the user saw. The main screen has to follow the script.
            state = tool(engine, "editor.view", {"action": "state"})
            screen = str(state.get("data", {}).get("main_screen", ""))
            checks.append(("main_screen_is_script",
                           "cript" in screen.lower() or "脚本" in screen, screen))

            # The FileSystem dock rebuilds from the editor's file scan, not from the
            # write itself, so give the scan a frame or two before shooting it.
            time.sleep(2.5)
            capture = tool(engine, "editor.view", {"action": "screenshot", "space": "window",
                                                   "save_to": "user://agent/g305.png"})
            checks.append(("screenshot_ok", capture.get("ok") is True, capture.get("code")))
    finally:
        if not args.keep:
            shutil.rmtree(root, ignore_errors=True)

    passed = 0
    for name, ok, detail in checks:
        print(f"{'PASS' if ok else 'FAIL'} {name}: {json.dumps(detail, ensure_ascii=False, default=str)[:300]}")
        passed += 1 if ok else 0
    print(f"{passed}/{len(checks)} PASS")
    return 0 if passed == len(checks) else 1


if __name__ == "__main__":
    raise SystemExit(main())
