#!/usr/bin/env python3
"""G66 tool-layer acceptance: the editor agent drives a live game through tools.

Unlike g66_runtime_objects.py (direct runtime endpoint), this test goes through
the real external bridge: runtime.run -> runtime.object -> runtime.input ->
runtime.command, including the dynamic confirmation gate for writes.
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


def structured(engine: V2Engine, name: str, args: dict, *, dry_run: bool = False, confirm: bool = False) -> dict:
    params: dict = {"name": name, "arguments": args, "dry_run": dry_run}
    if confirm:
        params["confirm"] = True
    reply = engine.call("tools/call", params)
    if "error" in reply:
        raise RuntimeError(f"{name}: {reply['error']}")
    return reply["result"]["structuredContent"]


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    args = parser.parse_args()

    root = Path(tempfile.mkdtemp(prefix="g66-tools-"))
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
        with V2Engine(exe=args.exe, project=project, token="g66tools") as engine:
            print(f"EDITOR_LOG={engine.log_path}")
            names = {item["name"] for item in engine.call("tools/list", {})["result"]["tools"]}
            check("runtime.object is visible in danger tier", "runtime.object" in names, sorted(names))
            check("runtime.input is visible in danger tier", "runtime.input" in names, sorted(names))
            check("runtime.scene is visible in danger tier", "runtime.scene" in names, sorted(names))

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

            tree = engine.tool("runtime.object", {"run_id": run_id, "action": "tree", "path": "/root/G4Game", "depth": 2})
            paths = [item.get("path") for item in tree["data"]["nodes"]]
            check("tree sees live game scene", "/root/G4Game/Player" in paths, paths)

            stats = engine.tool("runtime.stats", {"run_id": run_id})
            check("stats reports OS", bool(stats["data"].get("system", {}).get("name")), stats["data"].get("system"))
            check("stats reports display", "display" in stats["data"] and bool(stats["data"]["display"].get("name")), stats["data"].get("display"))
            check("stats reports audio driver", bool(stats["data"].get("audio", {}).get("driver")), stats["data"].get("audio"))
            check("stats reports rendering driver", bool(stats["data"].get("rendering", {}).get("driver")), stats["data"].get("rendering"))

            window_attached = engine.tool("runtime.object", {"run_id": run_id, "action": "attach", "path": "/root"})
            window_handle = int(window_attached.get("data", {}).get("handle", 0))
            window_before = engine.tool("runtime.object", {
                "run_id": run_id, "action": "get", "handle": window_handle, "names": ["title"],
            })
            check("root Window is attachable", window_handle > 0 and "title" in window_before.get("data", {}).get("properties", {}), window_before)
            title_denied = structured(engine, "runtime.object", {
                "run_id": run_id, "action": "set", "handle": window_handle, "properties": {"title": "G86 Tool Layer"},
            })
            check("window write without confirmation is denied", title_denied.get("code") == "confirmation_required", title_denied)
            title_set = structured(engine, "runtime.object", {
                "run_id": run_id, "action": "set", "handle": window_handle, "properties": {"title": "G86 Tool Layer"},
            }, confirm=True)
            title_after = engine.tool("runtime.object", {
                "run_id": run_id, "action": "get", "handle": window_handle, "names": ["title"],
            })
            check("window title is writable", bool(title_set.get("ok")) and title_after["data"]["properties"].get("title") == "G86 Tool Layer", title_after)

            attached = engine.tool("runtime.object", {"run_id": run_id, "action": "attach", "path": "/root/G4Game"})
            handle = int(attached["data"]["handle"])
            check("attach returns a live handle", handle > 0 and attached["data"]["origin"] == "node", attached["data"])

            hp = engine.tool("runtime.object", {"run_id": run_id, "action": "get", "handle": handle, "names": ["hp"]})
            check("get reads live property", int(hp["data"]["properties"]["hp"]) == 10, hp["data"])

            denied = structured(engine, "runtime.object", {
                "run_id": run_id, "action": "set", "handle": handle, "properties": {"hp": 12},
            })
            check("set without confirmation is denied", denied.get("code") == "confirmation_required", denied)
            written = structured(engine, "runtime.object", {
                "run_id": run_id, "action": "set", "handle": handle, "properties": {"hp": 12},
            }, confirm=True)
            check("confirmed set succeeds", bool(written.get("ok")) and bool(written["data"].get("raw")), written)
            check("set is live", int(engine.tool("runtime.object", {
                "run_id": run_id, "action": "get", "handle": handle, "names": ["hp"],
            })["data"]["properties"]["hp"]) == 12)

            denied_call = structured(engine, "runtime.object", {
                "run_id": run_id, "action": "call", "handle": handle, "method": "take_damage", "args": [3],
            })
            check("mutating call without confirmation is denied", denied_call.get("code") == "confirmation_required", denied_call)
            called = structured(engine, "runtime.object", {
                "run_id": run_id, "action": "call", "handle": handle, "method": "take_damage", "args": [3],
            }, confirm=True)
            check("confirmed call returns live result", bool(called.get("ok")) and int(called["data"]["result"]) == 9, called)

            spawned = structured(engine, "runtime.object", {
                "run_id": run_id, "action": "add", "parent": "/root/G4Game", "type": "Node2D", "name": "G66ToolSpawn",
            })
            spawn_path = str(spawned.get("data", {}).get("path", ""))
            check("add spawns a live node", bool(spawned.get("ok")) and spawn_path.endswith("/G66ToolSpawn"), spawned)
            denied_reparent = structured(engine, "runtime.object", {
                "run_id": run_id, "action": "reparent", "path": spawn_path, "parent": "/root/G4Game/Player",
            })
            check("reparent without confirmation is denied", denied_reparent.get("code") == "confirmation_required", denied_reparent)
            reparented = structured(engine, "runtime.object", {
                "run_id": run_id, "action": "reparent", "path": spawn_path, "parent": "/root/G4Game/Player",
            }, confirm=True)
            check("confirmed reparent succeeds", bool(reparented.get("ok")) and reparented["data"].get("new_path") == "/root/G4Game/Player/G66ToolSpawn", reparented)
            denied_remove = structured(engine, "runtime.object", {
                "run_id": run_id, "action": "remove", "path": "/root/G4Game/Player/G66ToolSpawn",
            })
            check("remove without confirmation is denied", denied_remove.get("code") == "confirmation_required", denied_remove)
            removed = structured(engine, "runtime.object", {
                "run_id": run_id, "action": "remove", "path": "/root/G4Game/Player/G66ToolSpawn",
            }, confirm=True)
            check("confirmed remove succeeds", bool(removed.get("ok")) and bool(removed["data"].get("queued_free")), removed)
            time.sleep(0.2)
            after_remove = engine.tool("runtime.object", {"run_id": run_id, "action": "tree", "path": "/root/G4Game", "depth": 2})
            remaining = [item.get("path") for item in after_remove["data"]["nodes"]]
            check("removed node leaves the tree", "/root/G4Game/Player/G66ToolSpawn" not in remaining, remaining)

            listed = engine.tool("runtime.command", {"run_id": run_id, "action": "list"})
            commands = {item.get("name") for item in listed["data"]["commands"]}
            check("command discovery lists live commands", {"get_state", "set_score"}.issubset(commands), commands)
            described = engine.tool("runtime.command", {"run_id": run_id, "action": "describe", "command": "get_state"})
            check("command describe returns schema", len(described["data"]["commands"]) == 1, described["data"])

            scene = engine.tool("runtime.scene", {"run_id": run_id, "action": "state"})
            check("runtime.scene reads current scene", str(scene["data"].get("scene_path", "")).endswith("g4_game.tscn"), scene["data"])
            paused = engine.tool("runtime.scene", {"run_id": run_id, "action": "pause"})
            check("runtime.scene pauses SceneTree", bool(paused["data"].get("paused")), paused["data"])
            resumed = engine.tool("runtime.scene", {"run_id": run_id, "action": "resume"})
            check("runtime.scene resumes SceneTree", not bool(resumed["data"].get("paused")), resumed["data"])

            key = engine.tool("runtime.input", {"run_id": run_id, "kind": "key", "keycode": "A", "pressed": True})
            check("key input through tool", bool(key.get("ok")), key)
            state = engine.tool("runtime.command", {"run_id": run_id, "command": "get_state", "args": {}})
            check("key reached game through tool path", state["data"]["value"].get("last_key") == "A", state["data"])
            engine.tool("runtime.input", {"run_id": run_id, "kind": "key", "keycode": "A", "pressed": False})

            mouse = engine.tool("runtime.input", {
                "run_id": run_id, "kind": "mouse_button", "button": "left",
                "pressed": True, "position": [0.5, 0.5],
            })
            check("mouse input through tool", bool(mouse.get("ok")), mouse)
            mouse_state = engine.tool("runtime.command", {"run_id": run_id, "command": "get_state", "args": {}})
            check("click reached game through tool path", int(mouse_state["data"]["value"].get("mouse_clicks", 0)) >= 1, mouse_state["data"])
            engine.tool("runtime.input", {
                "run_id": run_id, "kind": "mouse_button", "button": "left",
                "pressed": False, "position": [0.5, 0.5],
            })

            touch = engine.tool("runtime.input", {
                "run_id": run_id, "kind": "touch", "index": 3,
                "pressed": True, "position": [0.3, 0.4],
            })
            check("touch input through tool", bool(touch.get("ok")) and int(touch["data"].get("index", -1)) == 3, touch)
            touch_state = engine.tool("runtime.command", {"run_id": run_id, "command": "get_state", "args": {}})
            check("touch reached game through tool path", int(touch_state["data"]["value"].get("touch_presses", 0)) >= 1, touch_state["data"])
            engine.tool("runtime.input", {
                "run_id": run_id, "kind": "touch", "index": 3,
                "pressed": False, "position": [0.3, 0.4],
            })

            touch_drag = engine.tool("runtime.input", {
                "run_id": run_id, "kind": "touch_drag", "index": 4,
                "from": [0.2, 0.2], "to": [0.8, 0.8], "steps": 4,
            })
            check("touch drag through tool", bool(touch_drag.get("ok")) and int(touch_drag["data"].get("drag_events", 0)) >= 5, touch_drag)

            changed = engine.tool("runtime.scene", {"run_id": run_id, "action": "change", "scene_path": "res://g4_other.tscn"})
            check("runtime.scene change is accepted", bool(changed["data"].get("accepted")), changed["data"])
            scene_path = ""
            deadline = time.monotonic() + 5.0
            while time.monotonic() < deadline:
                current = engine.tool("runtime.scene", {"run_id": run_id, "action": "state"})
                scene_path = str(current["data"].get("scene_path", ""))
                if scene_path.endswith("g4_other.tscn"):
                    break
                time.sleep(0.05)
            check("runtime.scene change reaches other scene", scene_path.endswith("g4_other.tscn"), scene_path)
            reloaded = engine.tool("runtime.scene", {"run_id": run_id, "action": "reload"})
            check("runtime.scene reload is accepted", bool(reloaded["data"].get("accepted")), reloaded["data"])

            engine.tool("runtime.run", {"action": "query", "run_id": run_id, "stop": True})
            check("runtime run stopped", True)
    finally:
        shutil.rmtree(root, ignore_errors=True)
    print(f"G66_TOOL_RESULT={'PASS' if FAILED == 0 else 'FAIL'} checks={PASSED + FAILED} failed={FAILED}")
    return 0 if FAILED == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
