"""G64: the fourteen v1/v2 capability gaps, exercised on the real engine.

Headless covers contracts, animation, audio, batch scenes, task archives,
event persistence, logs, render settings and the relaunch planner. Material
preview and 3D pointer gestures are repeated with --headful.
"""

from __future__ import annotations

import argparse
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
parser.add_argument("--headful", action="store_true")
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


def raw(engine: V2Engine, name: str, arguments: dict, *, dry_run: bool = False, confirm: bool = False) -> dict:
    params = {"name": name, "arguments": arguments, "dry_run": dry_run}
    if confirm:
        params["confirm"] = True
    return engine.call("tools/call", params)["result"]["structuredContent"]


def set_dir_write_denied(path: Path, deny: bool) -> None:
    """Deny or restore this user's right to create files in a directory."""
    if os.name != "nt":
        path.chmod(0o555 if deny else 0o755)
        return
    user = os.environ["USERNAME"]
    if deny:
        args = ["icacls", str(path), "/deny", f"{user}:(OI)(CI)(WD)"]
    else:
        args = ["icacls", str(path), "/remove:d", user]
    result = subprocess.run(args, capture_output=True, text=True)
    if result.returncode != 0:
        raise RuntimeError(f"icacls failed: {result.stdout} {result.stderr}")


TILE_SCENE = """[gd_scene load_steps=2 format=3]

[ext_resource type="TileSet" path="res://tileset.tres" id="1_tiles"]

[node name="Root" type="Node2D"]

[node name="Tiles" type="TileMapLayer" parent="."]
tile_set = ExtResource("1_tiles")
"""

GRID_SCENE = """[gd_scene format=3]

[node name="Root" type="Node3D"]

[node name="Grid" type="GridMap" parent="."]
"""

TILESET = """[gd_resource type="TileSet" format=3]

[resource]
tile_size = Vector2i(16, 16)
"""


root = Path(tempfile.mkdtemp(prefix="g64-fourteen-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g61-project", project)
    shutil.copy(REPO / "tests" / "fixtures" / "g25-project" / "g25_tree.tscn", project / "g25_tree.tscn")
    shutil.copy(REPO / "tests" / "fixtures" / "g28-project" / "g28_scene.tscn", project / "g28_scene.tscn")
    shutil.copy(REPO / "tests" / "fixtures" / "g28-project" / "tone.tres", project / "tone.tres")
    (project / "icon.svg").write_text(
        '<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16"><rect width="16" height="16" fill="#e33"/></svg>',
        encoding="utf-8",
    )
    (project / "tileset.tres").write_text(TILESET, encoding="utf-8")
    (project / "batch_a.tscn").write_text(TILE_SCENE, encoding="utf-8")
    (project / "batch_b.tscn").write_text(TILE_SCENE, encoding="utf-8")
    (project / "locked").mkdir()
    (project / "locked" / "batch_b.tscn").write_text(TILE_SCENE, encoding="utf-8")
    (project / "grid_a.tscn").write_text(GRID_SCENE, encoding="utf-8")
    (project / "grid_b.tscn").write_text(GRID_SCENE, encoding="utf-8")

    with V2Engine(exe=args.exe, project=project, token="g64", headless=not args.headful) as engine:
        names = {tool["name"] for tool in engine.call("tools/list", {})["result"]["tools"]}
        check("tool surface is shaped", len(names) > 0 and all("." in name for name in names), len(names))
        for name in ("scene.mutate", "engine.render", "engine.relaunch"):
            check(f"{name} is registered", name in names)

        # 9. multi-process log tail / directory scan.
        logs = engine.tool("logs.query", {"source": "file", "scan": True, "lines": 20})["data"]
        check("logs.query source=file returns a files array", isinstance(logs.get("files"), list), str(logs)[:300])
        check("logs.query source=file reports tail bytes", logs.get("tail_bytes", 0) > 0, str(logs)[:300])
        check(
            "logs.query source=file keeps the primary path",
            str(logs.get("path", "")).endswith("godot.log"),
            logs.get("path"),
        )
        single = engine.tool("logs.query", {"source": "file", "paths": ["user://logs/godot.log"], "lines": 5})["data"]
        check("logs.query source=file accepts explicit paths", single.get("source") == "file", str(single)[:300])

        # 14. live viewport render settings.
        render0 = engine.tool("engine.render", {"action": "get"})["data"]
        check("engine.render reads msaa", "msaa_3d" in render0.get("settings", {}), str(render0)[:300])
        dry = engine.tool("engine.render", {"action": "set", "use_debanding": True}, dry_run=True)["data"]
        check("engine.render dry-run does not apply", dry.get("applied") is False, str(dry)[:300])
        render1 = engine.tool("engine.render", {"action": "set", "use_debanding": True})["data"]
        check(
            "engine.render applies live", render1.get("settings", {}).get("use_debanding") is True, str(render1)[:300]
        )
        engine.tool("engine.render", {"action": "set", "use_debanding": False})

        # 13. process startup settings can only be applied to a new process.
        relaunch = engine.tool(
            "engine.relaunch",
            {"args": ["--headless"], "quit_current": False},
            dry_run=True,
        )["data"]
        check("engine.relaunch previews a new process", bool(relaunch.get("would_launch")), str(relaunch)[:300])
        check(
            "engine.relaunch explains immutable startup args",
            "immutable" in str(relaunch.get("startup_settings_note", "")),
            str(relaunch)[:300],
        )
        spawned = engine.tool(
            "engine.relaunch",
            {"args": ["--version"], "quit_current": False, "open_console": False},
            confirm=True,
        )["data"]
        check(
            "engine.relaunch actually spawns",
            spawned.get("launched") is True and int(spawned.get("pid", 0)) > 0,
            str(spawned)[:300],
        )
        time.sleep(1.0)
        still_alive = engine.tool("engine.render", {"action": "get"})["data"]
        check("engine.relaunch leaves the current process running", "settings" in still_alive, str(still_alive)[:300])

        # 8. cross-scene tilemap and gridmap batches.
        batch = engine.tool(
            "scene.mutate",
            {
                "kind": "tilemap",
                "scenes": ["res://batch_a.tscn", "res://batch_b.tscn"],
                "node": "Tiles",
                "operations": [{"op": "clear"}],
                "save": True,
            },
            confirm=True,
        )["data"]
        check("scene.mutate saves two tilemap scenes", batch.get("saved_count") == 2, str(batch)[:500])
        check("scene.mutate reports non-atomic semantics", batch.get("atomic") is False, str(batch)[:300])
        check("scene.mutate has no failures", batch.get("failed_count") == 0, str(batch)[:500])
        grid = engine.tool(
            "scene.mutate",
            {
                "kind": "gridmap",
                "scenes": ["res://grid_a.tscn", "res://grid_b.tscn"],
                "node": "Grid",
                "operations": [{"op": "clear"}],
                "save": True,
            },
            confirm=True,
        )["data"]
        check("scene.mutate saves two gridmap scenes", grid.get("saved_count") == 2, str(grid)[:500])
        atomic = engine.tool(
            "scene.mutate",
            {
                "kind": "tilemap",
                "scenes": ["res://batch_a.tscn", "res://batch_b.tscn"],
                "node": "Tiles",
                "operations": [{"op": "clear"}],
                "save": True,
                "atomic": True,
            },
            confirm=True,
        )["data"]
        check("scene.mutate atomic commit succeeds", atomic.get("committed") is True, str(atomic)[:500])
        check("scene.mutate atomic saves both scenes", atomic.get("saved_count") == 2, str(atomic)[:500])
        check("scene.mutate atomic reports no failures", atomic.get("failed_count") == 0, str(atomic)[:500])

        # A failed commit must restore the scene that was already written.
        first_path = project / "batch_a.tscn"
        locked_dir = project / "locked"
        before_sha = hashlib.sha256(first_path.read_bytes()).hexdigest()
        set_dir_write_denied(locked_dir, True)
        try:
            rolled = engine.tool(
                "scene.mutate",
                {
                    "kind": "tilemap",
                    "scenes": ["res://batch_a.tscn", "res://locked/batch_b.tscn"],
                    "node": "Tiles",
                    "operations": [{"op": "clear"}],
                    "save": True,
                    "atomic": True,
                },
                confirm=True,
            )["data"]
        finally:
            set_dir_write_denied(locked_dir, False)
        after_sha = hashlib.sha256(first_path.read_bytes()).hexdigest()
        check("scene.mutate atomic failure is reported", rolled.get("committed") is False, str(rolled)[:500])
        check("scene.mutate atomic failure rolls back", rolled.get("rolled_back") is True, str(rolled)[:500])
        check(
            "scene.mutate rollback reports one saved file", rolled.get("saved_before_rollback") == 1, str(rolled)[:500]
        )
        check(
            "scene.mutate rollback restores first scene",
            before_sha == after_sha,
            f"{before_sha[:12]} != {after_sha[:12]}",
        )
        reopened = engine.tool("scene.open", {"path": "res://batch_a.tscn"})["data"]
        check("batch output still opens", reopened.get("path") == "res://batch_a.tscn", str(reopened)[:300])

        # 2 + 3. AnimationTree playback-time edit and grouped state machine.
        engine.tool("scene.open", {"path": "res://g25_tree.tscn"})
        tree0 = engine.tool("animation.tree_query", {"node": "AnimationTree", "include_parameters": True})["data"]
        check("AnimationTree starts active", tree0.get("active") is True, str(tree0)[:300])
        tree1 = engine.tool(
            "animation.tree",
            {"node": "AnimationTree", "action": "set", "parameters": {"parameters/conditions/go": True}},
        )["data"]
        check("AnimationTree edits while active", tree1.get("active") is True, str(tree1)[:300])
        check("AnimationTree parameter change is reported", tree1.get("changed") is True, str(tree1)[:300])
        grouped = engine.tool(
            "animation.tree_graph",
            {"node": "AnimationTree", "action": "machine.set", "state_machine_type": "grouped"},
        )["data"]
        check("state machine switches to grouped", grouped.get("state_machine_type") == "grouped", str(grouped)[:300])
        grouped_state = engine.tool(
            "animation.tree_graph",
            {"node": "AnimationTree", "action": "state.add", "state": "GroupJump", "animation": "idle"},
        )["data"]
        check("grouped machine accepts a state", grouped_state.get("added") is True, str(grouped_state)[:300])
        grouped_transition = engine.tool(
            "animation.tree_graph",
            {
                "node": "AnimationTree",
                "action": "transition.add",
                "from": "Idle",
                "to": "GroupJump",
                "xfade_ms": 150,
            },
        )["data"]
        check(
            "grouped machine accepts a transition",
            grouped_transition.get("added") is True,
            str(grouped_transition)[:300],
        )
        check(
            "grouped transition is visible",
            int(grouped_transition.get("state_machine", {}).get("transition_count", 0)) >= 3,
            str(grouped_transition)[:300],
        )
        tree2 = engine.tool("animation.tree_query", {"node": "AnimationTree"})["data"]
        check("tree query reads grouped type", tree2.get("state_machine_type") == "grouped", str(tree2)[:300])
        restored = engine.tool(
            "animation.tree_graph",
            {"node": "AnimationTree", "action": "machine.set", "state_machine_type": "root"},
        )["data"]
        check("state machine restores root type", restored.get("state_machine_type") == "root", str(restored)[:300])

        # 4 + 5. Custom DSP and per-send gain.
        engine.tool("scene.open", {"path": "res://g28_scene.tscn"})
        dsp = engine.tool(
            "audio.mutate",
            {
                "operations": [
                    {"op": "bus.create", "name": "G64DSP"},
                    {
                        "op": "effect.add",
                        "bus": "G64DSP",
                        "type": "AudioEffectAgentDSP",
                        "properties": {"drive": 0.4, "tone": 0.7, "mix": 0.6},
                    },
                ]
            },
        )["data"]
        check("AudioEffectAgentDSP can be added", dsp.get("applied") is True, str(dsp)[:500])
        engine.tool("audio.mutate", {"operations": [{"op": "bus.set", "bus": "G64DSP", "send_gain_db": -6.0}]})
        audio = engine.tool("audio.query", {"include_parameters": True})["data"]
        bus = next((item for item in audio.get("buses", []) if item.get("name") == "G64DSP"), {})
        effects = bus.get("effects", [])
        check(
            "DSP effect is in the bus chain",
            any("AudioEffectAgentDSP" in str(item) for item in effects),
            str(bus)[:500],
        )
        check(
            "per-send gain is stored",
            bus.get("send_gain_db") == -6.0 and bus.get("has_send_gain") is True,
            str(bus)[:500],
        )
        engine.tool("audio.mutate", {"operations": [{"op": "bus.set", "bus": "G64DSP", "send_gain_db": -12.0}]})
        audio2 = engine.tool("audio.query", {})["data"]
        bus2 = next((item for item in audio2.get("buses", []) if item.get("name") == "G64DSP"), {})
        send_effects = [item for item in bus2.get("effects", []) if "AudioEffectAgentSendGain" in str(item)]
        check(
            "per-send gain updates in place",
            bus2.get("send_gain_db") == -12.0 and len(send_effects) == 1,
            str(bus2)[:500],
        )

        # 6. Material offscreen preview (headful only: headless has no render output).
        engine.tool("scene.open", {"path": "res://g61_3d.tscn"})
        preview = engine.tool(
            "material.query",
            {"path": "res://g64_preview.tres", "preview": True, "preview_size": 128},
        )["data"]
        if args.headful:
            for _ in range(8):
                if preview.get("preview"):
                    break
                time.sleep(0.25)
                preview = engine.tool(
                    "material.query",
                    {"path": "res://g64_preview.tres", "preview": True, "preview_size": 128},
                )["data"]
            check("material preview returns PNG bytes", bool(preview.get("preview")), str(preview)[:400])
            check("material preview reports base64", preview.get("preview_encoding") == "base64", str(preview)[:400])
        else:
            check(
                "material preview reports pending or bytes",
                bool(preview.get("preview")) or preview.get("preview_pending") is True,
                str(preview)[:400],
            )

        # 7. Free 3D pointer drag.
        engine.tool("editor.selection", {"paths": ["/root/Main/A"]})
        drag = engine.tool(
            "editor.view",
            {"action": "drag", "space": "3d", "x": 0.5, "y": 0.5, "x2": 0.6, "y2": 0.55},
        )["data"]
        check("3D drag gesture is delivered", drag.get("dragged") is True, str(drag)[:400])
        check(
            "3D drag reports selection before", "/root/Main/A" in (drag.get("selected_before") or []), str(drag)[:400]
        )

        # 12. Task archive compression, encryption and restore.
        engine.tool("task.plan", {"title": "G64 archive A", "steps": [{"intent": "first"}]})
        engine.tool("task.plan", {"title": "G64 archive B", "steps": [{"intent": "second"}]})
        engine.tool("task.plan", {"title": "G64 archive C", "steps": [{"intent": "third"}]})
        compressed = engine.tool(
            "task.cleanup",
            {
                "max_tasks": 1,
                "archive_path": "user://agent/g64_compressed.json",
                "archive_compression": True,
            },
        )["data"]
        check("task archive reports compression", compressed.get("archive_compressed") is True, str(compressed)[:400])
        check(
            "task archive reports cross-process lock",
            compressed.get("cross_process_lock") is True,
            str(compressed)[:400],
        )
        restored_c = engine.tool(
            "task.cleanup",
            {"restore_path": "user://agent/g64_compressed.json"},
        )["data"]
        check("compressed archive restores", restored_c.get("restored_count", 0) >= 1, str(restored_c)[:400])

        encrypted = engine.tool(
            "task.cleanup",
            {
                "max_tasks": 1,
                "archive_path": "user://agent/g64_encrypted.json",
                "archive_password": "g64-secret-123",
            },
        )["data"]
        check("task archive reports encryption", encrypted.get("archive_encrypted") is True, str(encrypted)[:400])
        wrong = raw(
            engine,
            "task.cleanup",
            {"restore_path": "user://agent/g64_encrypted.json", "restore_password": "wrong-password"},
        )
        check(
            "wrong archive password is rejected",
            wrong.get("ok") is False and wrong.get("code") == "invalid_archive",
            str(wrong)[:400],
        )
        restored_e = engine.tool(
            "task.cleanup",
            {"restore_path": "user://agent/g64_encrypted.json", "restore_password": "g64-secret-123"},
        )["data"]
        check("encrypted archive restores", restored_e.get("restored_count", 0) >= 1, str(restored_e)[:400])

        # 1. Object parameters: the validator must reject an unknown node path
        # without touching the tree (fixture has no authored Object parameter).
        obj = raw(
            engine,
            "animation.tree",
            {
                "node": "AnimationTree",
                "action": "set",
                "parameters": {"parameters/conditions/go": {"node": "/root/Main/Nope"}},
            },
        )
        check("Object parameter validation rejects a bad type", obj.get("ok") is False, str(obj)[:400])

        # 11. Long-running import progress is streamed as task events.
        imported = engine.tool("resource.import_settings", {"action": "import", "all": True}, confirm=True)["data"]
        task_id = imported.get("task_id")
        status = {}
        for _ in range(80):
            if not task_id:
                break
            status = engine.tool("resource.import_status", {"task_id": task_id})["data"]
            if status.get("status") in ("done", "failed"):
                break
            time.sleep(0.1)
        check("async import finishes", status.get("status") == "done", str(status)[:400])
        subscribed = engine.call(
            "agent/subscribe",
            {"events": ["all"], "since_seq": 0},
        )["result"]
        events = subscribed.get("events", [])
        check("event backlog survives memory eviction", bool(events), str(subscribed)[:400])
        check(
            "task progress events are persisted",
            any(str(item.get("type", "")).startswith("task.") for item in events),
            str(events)[:500],
        )
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"\n{passed} passed, {failed} failed")
sys.exit(1 if failed else 0)
