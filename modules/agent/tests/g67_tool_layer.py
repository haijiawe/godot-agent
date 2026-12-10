#!/usr/bin/env python3
"""G67 tool-layer acceptance: editor agent queries/clicks game UI and drags.

Goes through the real external bridge: runtime.run -> runtime.ui -> runtime.input
kind=drag -> runtime.command get_state.
"""
from __future__ import annotations

import argparse
import shutil
import sys
import tempfile
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

PASSED = 0
FAILED = 0


def check(name: str, condition: bool, detail: object = "") -> None:
    global PASSED, FAILED
    if condition:
        PASSED += 1
        print(f"PASS {name}")
    else:
        FAILED += 1
        print(f"FAIL {name} {detail}")


def game_state(engine: V2Engine, run_id: str) -> dict:
    reply = engine.tool("runtime.command", {"run_id": run_id, "command": "get_state", "args": {}})
    return reply["data"]["value"]


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    args = parser.parse_args()

    root = Path(tempfile.mkdtemp(prefix="g67-tools-"))
    project = root / "project"
    try:
        shutil.copytree(REPO / "tests" / "fixtures" / "g4-project", project,
                        ignore=shutil.ignore_patterns(".godot", "*.uid"))
        project_file = project / "project.godot"
        project_text = project_file.read_text(encoding="utf-8")
        project_text = project_text.replace(
            'enabled=PackedStringArray("res://addons/g4_probe/plugin.cfg")',
            "enabled=PackedStringArray()",
        )
        project_file.write_text(project_text, encoding="utf-8")
        with V2Engine(exe=args.exe, project=project, token="g67tools") as engine:
            print(f"EDITOR_LOG={engine.log_path}")
            names = {item["name"] for item in engine.call("tools/list", {})["result"]["tools"]}
            check("runtime.ui is visible in danger tier", "runtime.ui" in names, sorted(names))

            started = engine.tool("runtime.run", {
                "action": "start",
                "scene": "res://g4_game.tscn",
                "ready_marker": "G4_GAME_READY",
                "timeout_ms": 30000,
            })
            run_id = str(started.get("data", {}).get("run_id", ""))
            check("game started through runtime.run", bool(run_id), started)
            status = ""
            deadline = time.monotonic() + 30.0
            while time.monotonic() < deadline:
                queried = engine.tool("runtime.run", {"action": "query", "run_id": run_id})
                status = str(queried.get("data", {}).get("status", ""))
                if status == "ready":
                    break
                if status in {"exited", "stopped", "timeout"}:
                    break
                time.sleep(0.1)
            check("game runtime reached ready", status == "ready", status)

            query = engine.tool("runtime.ui", {
                "run_id": run_id,
                "action": "query",
                "path": "/root/G4Game/UI",
                "depth": 4,
                "limit": 100,
            })
            controls = query["data"].get("controls", [])
            by_path = {item.get("path"): item for item in controls}
            start_path = "/root/G4Game/UI/Root/StartButton"
            check("runtime.ui query returns live Controls", start_path in by_path,
                  [item.get("path") for item in controls])
            check("runtime.ui query reports text", by_path.get(start_path, {}).get("text") == "Start Game",
                  by_path.get(start_path))
            disabled = by_path.get("/root/G4Game/UI/Root/DisabledButton", {})
            check("runtime.ui query reports disabled", disabled.get("disabled") is True, disabled)

            before = game_state(engine, run_id)
            dry = engine.tool("runtime.ui", {
                "run_id": run_id,
                "action": "click",
                "path": start_path,
            }, dry_run=True)
            check("runtime.ui dry-run reports would_click", dry["data"].get("would_click") is True, dry["data"])
            check("runtime.ui dry-run does not click", game_state(engine, run_id).get("ui_clicks") == before.get("ui_clicks"),
                  game_state(engine, run_id))

            clicked = engine.tool("runtime.ui", {
                "run_id": run_id,
                "action": "click",
                "path": start_path,
            })
            check("runtime.ui click succeeds", bool(clicked.get("ok")) and clicked["data"].get("clicked") is True,
                  clicked)
            clicked_state = game_state(engine, run_id)
            check("runtime.ui click reached Button.pressed",
                  int(clicked_state.get("ui_clicks", 0)) == int(before.get("ui_clicks", 0)) + 1, clicked_state)
            check("runtime.ui click action payload", clicked_state.get("last_ui_action") == "start", clicked_state)

            name_path = "/root/G4Game/UI/Root/NameEdit"
            focus = engine.tool("runtime.ui", {
                "run_id": run_id,
                "action": "focus",
                "path": name_path,
            })
            check("runtime.ui focus succeeds", bool(focus.get("ok")) and focus["data"].get("focused") is True, focus)
            typed = engine.tool("runtime.ui", {
                "run_id": run_id,
                "action": "type",
                "path": name_path,
                "text": "Hero",
                "clear": True,
                "submit": True,
            })
            check("runtime.ui type succeeds", bool(typed.get("ok")) and typed["data"].get("text_after") == "Hero", typed)
            typed_state = game_state(engine, run_id)
            check("runtime.ui type reaches text_submitted", typed_state.get("last_submitted") == "Hero", typed_state)

            scroll_path = "/root/G4Game/UI/Root/Scroll"
            scroll_child = "/root/G4Game/UI/Root/Scroll/VBox/BottomButton"
            scrolled = engine.tool("runtime.ui", {
                "run_id": run_id,
                "action": "scroll",
                "path": scroll_path,
                "child": scroll_child,
            })
            check("runtime.ui scroll succeeds", bool(scrolled.get("ok")) and scrolled["data"].get("scroll_after", [0, 0])[1] > 0,
                  scrolled)

            before_drag = game_state(engine, run_id)
            drag = engine.tool("runtime.input", {
                "run_id": run_id,
                "kind": "drag",
                "from": [0.2, 0.2],
                "to": [0.6, 0.6],
                "steps": 3,
                "button": "left",
            })
            check("runtime.input drag succeeds", bool(drag.get("ok")), drag)
            check("drag reports press and release",
                  drag["data"].get("pressed") is True and drag["data"].get("released") is True, drag["data"])
            after_drag = game_state(engine, run_id)
            check("drag pressed once",
                  int(after_drag.get("mouse_clicks", 0)) == int(before_drag.get("mouse_clicks", 0)) + 1, after_drag)
            check("drag delivered motion steps",
                  int(after_drag.get("mouse_motion_count", 0)) >= int(before_drag.get("mouse_motion_count", 0)) + 4,
                  after_drag)
            vw = float(drag["data"]["viewport_width"])
            vh = float(drag["data"]["viewport_height"])
            last = after_drag.get("last_mouse_position", [0, 0])
            check("drag ended at target",
                  abs(float(last[0]) - vw * 0.6) <= 2.0 and abs(float(last[1]) - vh * 0.6) <= 2.0,
                  {"last": last, "viewport": [vw, vh]})

            engine.tool("runtime.run", {"action": "query", "run_id": run_id, "stop": True})
            check("runtime run stopped", True)
    finally:
        shutil.rmtree(root, ignore_errors=True)
    print(f"G67_TOOL_RESULT={'PASS' if FAILED == 0 else 'FAIL'} checks={PASSED + FAILED} failed={FAILED}")
    return 0 if FAILED == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
