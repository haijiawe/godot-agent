#!/usr/bin/env python3
"""G76 acceptance: the tool-surface completion batch over the real external bridge.

Covers project/export (read paths + project creation), resource reference graph
and safe relocation/deletion, navigation/physics/world/particles, theme and
localization resources, runtime.stats, the Git read/commit tools and the
GDScript symbol renamer.
"""

from __future__ import annotations

import argparse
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


def raw_tool(engine: V2Engine, name: str, args: dict, *, dry_run: bool = False, confirm: bool = False) -> dict:
    params = {"name": name, "arguments": args, "dry_run": dry_run}
    if confirm:
        params["confirm"] = True
    reply = engine.call("tools/call", params)
    if "error" in reply:
        return {"ok": False, "code": "rpc_error", "message": str(reply["error"]), "data": {}}
    return reply["result"]["structuredContent"]


def find_git() -> str:
    """The git instance the engine should use, or "" when this host has none.

    The engine's git tools run a child process, so they only work when `git` is
    reachable from the editor's own environment. This host keeps git outside
    PATH, which used to read as "git executable is not available" and looked
    like a product bug; resolve it here and hand it over through
    GIT_EXECUTABLE, which git_service.cpp already honors.
    """
    candidates = [
        os.environ.get("GIT_EXECUTABLE", ""),
        shutil.which("git") or "",
        shutil.which("git.exe") or "",
        r"D:\Dev\Git\cmd\git.exe",
        r"D:\Dev\Git\bin\git.exe",
    ]
    for candidate in candidates:
        if candidate and Path(candidate).is_file():
            return candidate
    return ""


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    args = parser.parse_args()

    git_path = find_git()
    if not git_path:
        print("PROBE_SKIP=no git executable on PATH (the git.* tools cannot be exercised)")
        return 0
    os.environ["GIT_EXECUTABLE"] = git_path
    print(f"G76_GIT={git_path}")

    # resolve() expands Windows 8.3 short names in %TEMP% (ADMINI~1) so the path
    # compares equal to `git rev-parse --show-toplevel`.
    root = Path(tempfile.mkdtemp(prefix="g76-tools-")).resolve()
    project = root / "project"
    created = root / "created-project"
    try:
        shutil.copytree(
            REPO / "tests" / "fixtures" / "g76-project", project, ignore=shutil.ignore_patterns(".godot", "*.uid")
        )
        with V2Engine(exe=args.exe, project=project, token="g76tools", headless=True) as engine:
            print(f"EDITOR_LOG={engine.log_path}")
            names = {item["name"] for item in engine.call("tools/list", {})["result"]["tools"]}
            expected = [
                "project.query",
                "project.plugin",
                "project.setting",
                "export.preset",
                "export.run",
                "project.input",
                "project.autoload",
                "resource.references",
                "resource.relocate",
                "resource.delete",
                "navigation.query",
                "navigation.bake",
                "physics.query",
                "physics.mutate",
                "world.query",
                "world.mutate",
                "particles.query",
                "particles.mutate",
                "theme.query",
                "theme.mutate",
                "localization.query",
                "localization.mutate",
                "tileset.mutate",
                "mesh_library.mutate",
                "workspace.batch",
                "runtime.stats",
                "test.run",
                "debug.state",
                "debug.control",
                "git.status",
                "git.diff",
                "git.log",
                "git.commit",
                "script.rename_symbol",
                "script.format",
            ]
            missing = [name for name in expected if name not in names]
            check("all G76 tools are registered", not missing, missing)
            # A floor, not an exact count: the surface grows every time a tool is
            # added (175 as of docs/333) and an exact number only means the probe
            # has to be edited for a change that is not a regression.
            check("tool count is at least 130", len(names) >= 130, len(names))

            debug_state = engine.tool("debug.state", {})["data"]
            check("debug.state sees the debugger", debug_state.get("available") is True, debug_state)
            check("debug.state starts without a session", debug_state.get("active") is False, debug_state)
            debug_dry = engine.tool(
                "debug.control",
                {
                    "action": "breakpoints_set",
                    "path": "res://scripts/actor.gd",
                    "lines": [3],
                },
                dry_run=True,
            )["data"]
            check("debug.control dry-run does not apply", debug_dry.get("applied") is False, debug_dry)
            debug_set = engine.tool(
                "debug.control",
                {
                    "action": "breakpoints_set",
                    "path": "res://scripts/actor.gd",
                    "lines": [3],
                },
            )["data"]
            check(
                "debug.control sets breakpoints",
                debug_set.get("applied") is True and debug_set.get("lines") == [3],
                debug_set,
            )
            debug_clear = engine.tool(
                "debug.control",
                {
                    "action": "breakpoints_clear",
                    "path": "res://scripts/actor.gd",
                },
            )["data"]
            check("debug.control clears breakpoints", debug_clear.get("applied") is True, debug_clear)
            debug_start = engine.tool(
                "debug.control",
                {
                    "action": "start",
                    "uri": "tcp://127.0.0.1:6021",
                },
            )["data"]
            check("debug.control starts the debug server", debug_start.get("applied") is True, debug_start)
            check("debug.control reports the server uri", "6021" in str(debug_start.get("server_uri", "")), debug_start)
            debug_stop = engine.tool("debug.control", {"action": "stop"})["data"]
            check("debug.control stops the debug server", debug_stop.get("applied") is True, debug_stop)

            opened = engine.tool("scene.open", {"path": "res://main.tscn"})
            check(
                "main scene opens",
                opened["data"].get("opened") is True or opened["data"].get("path", "").endswith("main.tscn"),
                opened,
            )

            input_list = engine.tool("project.input", {"action": "list"})["data"]
            check("project.input lists the map", isinstance(input_list.get("actions"), list), input_list)
            input_dry = engine.tool(
                "project.input",
                {
                    "action": "set",
                    "name": "g78_jump",
                    "deadzone": 0.25,
                    "events": [{"type": "key", "keycode": "Space", "pressed": True}],
                },
                dry_run=True,
            )["data"]
            check(
                "project.input dry-run previews a new action",
                input_dry.get("would_set") is True and input_dry.get("created") is True,
                input_dry,
            )
            check(
                "project.input dry-run leaves the map",
                not any(
                    item.get("name") == "g78_jump"
                    for item in engine.tool("project.input", {"action": "list"})["data"].get("actions", [])
                ),
                input_dry,
            )
            input_set = engine.tool(
                "project.input",
                {
                    "action": "set",
                    "name": "g78_jump",
                    "deadzone": 0.25,
                    "events": [{"type": "key", "keycode": "Space", "pressed": True}],
                },
            )["data"]
            check(
                "project.input creates an action",
                input_set.get("created") is True and input_set.get("saved") is True,
                input_set,
            )
            input_get = engine.tool("project.input", {"action": "get", "name": "g78_jump"})["data"]
            check("project.input reads the action back", input_get.get("deadzone") == 0.25, input_get)
            check("project.input reads the event back", input_get.get("event_count") == 1, input_get)
            check("project.input keeps the key name", input_get["events"][0].get("keycode_name") == "Space", input_get)
            input_doc = (project / "project.godot").read_text(encoding="utf-8")
            check("project.input persists to project.godot", "g78_jump" in input_doc, input_doc)
            input_merge = engine.tool(
                "project.input",
                {
                    "action": "set",
                    "name": "g78_jump",
                    "merge": True,
                    "events": [{"type": "key", "keycode": "Enter", "pressed": True}],
                },
            )["data"]
            check("project.input merge appends an event", input_merge.get("event_count") == 2, input_merge)
            input_erase = engine.tool("project.input", {"action": "erase", "name": "g78_jump"})["data"]
            check("project.input erases the action", input_erase.get("erased") is True, input_erase)
            input_after = raw_tool(engine, "project.input", {"action": "get", "name": "g78_jump"})
            check("project.input reports a missing action", input_after.get("code") == "not_found", input_after)

            autoload_dry = engine.tool(
                "project.autoload",
                {
                    "action": "set",
                    "name": "G78Actor",
                    "path": "res://scripts/actor.gd",
                    "enabled": True,
                },
                dry_run=True,
            )["data"]
            check(
                "project.autoload dry-run previews",
                autoload_dry.get("would_set") is True and autoload_dry.get("created") is True,
                autoload_dry,
            )
            autoload_set = engine.tool(
                "project.autoload",
                {
                    "action": "set",
                    "name": "G78Actor",
                    "path": "res://scripts/actor.gd",
                    "enabled": True,
                },
            )["data"]
            check(
                "project.autoload registers a singleton",
                autoload_set.get("saved") is True and autoload_set.get("created") is True,
                autoload_set,
            )
            autoload_get = engine.tool("project.autoload", {"action": "get", "name": "G78Actor"})["data"]
            check(
                "project.autoload reads it back",
                autoload_get.get("path") == "res://scripts/actor.gd" and autoload_get.get("enabled") is True,
                autoload_get,
            )
            autoload_doc = (project / "project.godot").read_text(encoding="utf-8")
            check(
                "project.autoload persists to project.godot",
                'G78Actor="*res://scripts/actor.gd"' in autoload_doc,
                autoload_doc,
            )
            autoload_bad = raw_tool(
                engine, "project.autoload", {"action": "set", "name": "G78Bad", "path": "res://missing.gd"}
            )
            check("project.autoload rejects a missing path", autoload_bad.get("code") == "invalid_params", autoload_bad)
            autoload_erase = engine.tool("project.autoload", {"action": "erase", "name": "G78Actor"})["data"]
            check("project.autoload erases the singleton", autoload_erase.get("erased") is True, autoload_erase)

            connected = engine.tool(
                "scene.mutate",
                {
                    "operations": [
                        {
                            "op": "connect",
                            "node": "/root/Main/Body",
                            "signal": "tree_exiting",
                            "target": "/root/Main",
                            "method": "print_tree",
                        }
                    ]
                },
            )["data"]
            check("scene.mutate connects a signal for the query", connected.get("applied") is True, connected)
            signal_query = engine.tool("scene.query", {"include_connections": True})["data"]
            check("scene.query returns live connections", signal_query.get("connection_count") == 1, signal_query)
            check(
                "scene.query names the signal and target",
                signal_query["connections"][0].get("signal") == "tree_exiting"
                and signal_query["connections"][0].get("to") == "/root/Main",
                signal_query,
            )
            saved_signal = engine.tool("scene.save", {"path": "res://main.tscn", "overwrite": True}, confirm=True)[
                "data"
            ]
            check("scene.save persists the connection", saved_signal.get("saved") is True, saved_signal)
            packed_query = engine.tool("scene.query", {"scene_path": "res://main.tscn", "include_connections": True})[
                "data"
            ]
            check("scene.query reads packed connections", packed_query.get("connection_count") == 1, packed_query)
            check(
                "scene.query maps the packed target",
                packed_query["connections"][0].get("to") == "/root/Main",
                packed_query,
            )

            project_data = engine.tool("project.query", {})["data"]
            check("project.query reads name", project_data.get("project_name") == "G76 Tools", project_data)
            check("project.query sees the addon", project_data.get("plugin_count") == 1, project_data)
            enabled = engine.tool(
                "project.plugin", {"action": "enable", "plugin": "res://addons/g76_probe/plugin.cfg"}
            )["data"]
            check("project.plugin enables the addon", enabled.get("enabled") is True, enabled)
            check("project.plugin asks for restart", enabled.get("restart_required") is True, enabled)

            preset_list = engine.tool("export.preset", {"action": "list"})["data"]
            check("export.preset starts empty", preset_list.get("count") == 0, preset_list)
            preset = engine.tool(
                "export.preset",
                {
                    "action": "upsert",
                    "name": "Linux",
                    "platform": "Linux",
                    "export_path": "build/g76.x86_64",
                    "runnable": True,
                },
            )["data"]
            check("export.preset writes a preset", preset.get("name") == "Linux", preset)
            preset_text = (project / "export_presets.cfg").read_text(encoding="utf-8")
            check("export.preset writes export_presets.cfg", 'name="Linux"' in preset_text, preset_text)
            project_after_preset = engine.tool("project.query", {})["data"]
            check(
                "project.query sees the export preset",
                project_after_preset.get("export_preset_count") == 1,
                project_after_preset,
            )
            preset_dry = engine.tool(
                "export.preset",
                {
                    "action": "upsert",
                    "name": "Linux",
                    "export_path": "build/dry-run.x86_64",
                },
                dry_run=True,
            )["data"]
            check(
                "export.preset dry-run previews the change",
                preset_dry.get("export_path") == "build/dry-run.x86_64",
                preset_dry,
            )
            preset_after_dry = engine.tool("export.preset", {"action": "list"})["data"]
            check(
                "export.preset dry-run leaves the live preset",
                preset_after_dry["presets"][0].get("export_path") == "build/g76.x86_64",
                preset_after_dry,
            )
            export_dry = engine.tool("export.run", {"name": "Linux"}, dry_run=True)["data"]
            check("export.run dry-run resolves the preset", export_dry.get("preset") == "Linux", export_dry)
            export_guard = raw_tool(engine, "export.run", {"name": "Linux"})
            check("export.run asks for confirmation", export_guard.get("code") == "confirmation_required", export_guard)

            created_result = engine.tool(
                "project.setting",
                {
                    "action": "create",
                    "path": str(created),
                    "name": "Created G76",
                    "renderer": "gl_compatibility",
                    "main_scene": "scenes/main.tscn",
                },
                confirm=True,
            )["data"]
            check(
                "project.setting action=create writes a project", created_result.get("created") is True, created_result
            )
            check("project.setting action=create writes project.godot", (created / "project.godot").is_file(), created)
            check(
                "project.setting action=create honors main_scene", (created / "scenes" / "main.tscn").is_file(), created
            )
            created_project = (created / "project.godot").read_text(encoding="utf-8")
            check(
                "project.setting action=create points at main_scene",
                'run/main_scene="res://scenes/main.tscn"' in created_project,
                created_project,
            )
            created_run = subprocess.run(
                [str(engine.exe), "--headless", "--path", str(created), "--quit-after", "2"],
                capture_output=True,
                text=True,
                timeout=60,
            )
            created_output = created_run.stdout + created_run.stderr
            check(
                "project.setting action=create output starts as a game",
                created_run.returncode == 0 and "PROJECT_READY" in created_output,
                created_output[-800:],
            )
            semantic_hover = engine.tool(
                "workspace.symbols",
                {
                    "action": "hover",
                    "path": "res://scripts/actor.gd",
                    "line": 8,
                    "column": 9,
                },
            )["data"]
            check(
                "workspace.symbols hover returns the identifier",
                semantic_hover.get("token") == "health",
                semantic_hover,
            )
            check(
                "workspace.symbols hover returns the declaration",
                semantic_hover.get("kind") == "variable"
                and semantic_hover.get("definitions", [{}])[0].get("line") == 3,
                semantic_hover,
            )
            semantic_definition = engine.tool(
                "workspace.symbols",
                {
                    "action": "definition",
                    "path": "res://scripts/actor.gd",
                    "line": 8,
                    "column": 9,
                },
            )["data"]
            check(
                "workspace.symbols definition points at the local variable",
                semantic_definition.get("definitions", [{}])[0].get("path") == "res://scripts/actor.gd"
                and semantic_definition.get("definitions", [{}])[0].get("line") == 3,
                semantic_definition,
            )
            semantic_references = engine.tool(
                "workspace.symbols",
                {
                    "action": "references",
                    "path": "res://scripts/actor.gd",
                    "line": 8,
                    "column": 9,
                    "scope": "project",
                    "max_results": 50,
                },
            )["data"]
            check(
                "workspace.symbols references find every code use",
                semantic_references.get("count") == 4,
                semantic_references,
            )
            check(
                "workspace.symbols references mark declarations",
                sum(1 for item in semantic_references.get("references", []) if item.get("declaration")) == 2,
                semantic_references,
            )
            check(
                "workspace.symbols references skip comments and strings",
                all(
                    "#" not in str(item.get("preview", "")) and '"health"' not in str(item.get("preview", ""))
                    for item in semantic_references.get("references", [])
                ),
                semantic_references,
            )
            semantic_completion = engine.tool(
                "workspace.symbols",
                {
                    "action": "completion",
                    "path": "res://scripts/actor.gd",
                    "line": 8,
                    "column": 10,
                    "max_results": 30,
                },
            )["data"]
            check(
                "workspace.symbols completion returns the local symbol",
                any(item.get("name") == "health" for item in semantic_completion.get("candidates", [])),
                semantic_completion,
            )
            tileset_path = "res://probe_tileset.tres"
            tileset_dry = engine.tool(
                "tileset.mutate",
                {
                    "path": tileset_path,
                    "operations": [
                        {"action": "create", "tile_size": [16, 16]},
                        {"action": "add_atlas", "source_id": 0},
                    ],
                },
                dry_run=True,
            )["data"]
            check("tileset.mutate dry-run does not save", tileset_dry.get("saved") is False, tileset_dry)
            check(
                "tileset.mutate dry-run previews one source", int(tileset_dry.get("source_count", 0)) == 1, tileset_dry
            )
            tileset = engine.tool(
                "tileset.mutate",
                {
                    "path": tileset_path,
                    "operations": [
                        {"action": "create", "tile_size": [16, 16]},
                        {"action": "add_atlas", "source_id": 0},
                        {"action": "add_tile", "source_id": 0, "atlas": [0, 0]},
                    ],
                },
            )["data"]
            check(
                "tileset.mutate creates and saves an atlas",
                tileset.get("saved") is True and int(tileset.get("source_count", 0)) == 1,
                tileset,
            )
            check("tileset.mutate writes the resource file", (project / "probe_tileset.tres").exists(), tileset)
            tileset_edit = engine.tool(
                "tileset.mutate",
                {
                    "path": tileset_path,
                    "operations": [{"action": "set_tile_shape", "shape": 1}],
                },
            )["data"]
            check("tileset.mutate edits an existing tileset", tileset_edit.get("saved") is True, tileset_edit)
            tileset_deep = engine.tool(
                "tileset.mutate",
                {
                    "path": tileset_path,
                    "operations": [
                        {"action": "add_occlusion_layer"},
                        {"action": "add_physics_layer", "collision_layer": 3, "collision_mask": 5},
                        {"action": "add_navigation_layer", "layers": 2},
                        {"action": "add_terrain_set", "mode": 0},
                        {"action": "add_terrain", "terrain_set": 0, "name": "Grass", "color": "#3a7d44"},
                        {"action": "add_custom_data_layer", "name": "kind", "type": "string"},
                        {"action": "add_alternative", "source_id": 0, "atlas": [0, 0]},
                        {
                            "action": "set_tile_terrain",
                            "source_id": 0,
                            "atlas": [0, 0],
                            "terrain_set": 0,
                            "terrain": 0,
                            "peering_bits": {"right_side": 0},
                        },
                        {
                            "action": "set_tile_physics",
                            "source_id": 0,
                            "atlas": [0, 0],
                            "layer": 0,
                            "polygons": [[[0, 0], [16, 0], [16, 16], [0, 16]]],
                        },
                        {
                            "action": "set_tile_navigation",
                            "source_id": 0,
                            "atlas": [0, 0],
                            "layer": 0,
                            "polygon": [[0, 0], [16, 0], [16, 16], [0, 16]],
                        },
                        {
                            "action": "set_tile_occlusion",
                            "source_id": 0,
                            "atlas": [0, 0],
                            "layer": 0,
                            "polygon": [[0, 0], [16, 0], [16, 16], [0, 16]],
                        },
                        {
                            "action": "set_tile_animation",
                            "source_id": 0,
                            "atlas": [0, 0],
                            "columns": 2,
                            "frames": [0.2, 0.2],
                            "speed": 6.0,
                            "mode": 0,
                        },
                        {
                            "action": "set_tile_custom_data",
                            "source_id": 0,
                            "atlas": [0, 0],
                            "values": {"kind": "grass"},
                        },
                    ],
                },
            )["data"]
            deep_summary = tileset_deep.get("tile_set", {})
            check(
                "tileset.mutate reports deep layers",
                len(deep_summary.get("occlusion_layers", [])) == 1
                and len(deep_summary.get("physics_layers", [])) == 1
                and len(deep_summary.get("navigation_layers", [])) == 1,
                deep_summary,
            )
            check(
                "tileset.mutate reports terrain sets",
                deep_summary.get("terrain_sets", [{}])[0].get("terrains", [{}])[0].get("name") == "Grass",
                deep_summary,
            )
            check(
                "tileset.mutate reports custom data",
                deep_summary.get("custom_data_layers", [{}])[0].get("name") == "kind",
                deep_summary,
            )
            check(
                "tileset.mutate creates an alternative",
                int(deep_summary.get("sources", [{}])[0].get("alternative_count", 0)) >= 1,
                deep_summary,
            )
            check("tileset.mutate saves deep edits", tileset_deep.get("saved") is True, tileset_deep)
            tileset_handle = engine.tool(
                "engine.object",
                {
                    "action": "attach",
                    "kind": "resource",
                    "path": tileset_path,
                },
            )["data"].get("handle")
            tileset_query = engine.tool(
                "engine.object",
                {
                    "action": "call",
                    "kind": "resource",
                    "handle": tileset_handle,
                    "method": "get_terrains_count",
                    "args": [0],
                },
            )["data"]
            check("tileset.mutate persists terrain", tileset_query.get("result") == 1, tileset_query)
            tileset_animation = engine.tool(
                "engine.object",
                {
                    "action": "call",
                    "kind": "resource",
                    "handle": tileset_handle,
                    "method": "get_source",
                    "args": [0],
                },
            )["data"]
            check(
                "tileset.mutate keeps the atlas source", tileset_animation.get("result") is not None, tileset_animation
            )
            sprite_path = "res://probe_sprite_frames.tres"
            sprite = engine.tool(
                "sprite_frames.mutate",
                {
                    "path": sprite_path,
                    "operations": [
                        {"action": "create"},
                        {"action": "add_animation", "animation": "idle", "speed": 6.0, "loop": "linear"},
                        {"action": "add_frame", "animation": "idle", "texture": "res://icon.svg", "duration": 0.25},
                        {"action": "add_frame", "animation": "idle", "texture": "res://icon.svg", "duration": 0.5},
                    ],
                },
            )["data"]
            sprite_summary = sprite.get("sprite_frames", {})
            sprite_anim = next(
                (item for item in sprite_summary.get("animations", []) if item.get("name") == "idle"), {}
            )
            check(
                "sprite_frames.mutate creates an animation",
                sprite.get("saved") is True and sprite_anim.get("name") == "idle",
                sprite,
            )
            check("sprite_frames.mutate adds two frames", sprite_anim.get("frame_count") == 2, sprite_summary)
            check(
                "sprite_frames.mutate keeps frame durations",
                sprite_anim.get("frames", [{}, {}])[1].get("duration") == 0.5,
                sprite_summary,
            )
            sprite_edit = engine.tool(
                "sprite_frames.mutate",
                {
                    "path": sprite_path,
                    "operations": [{"action": "set_animation", "animation": "idle", "speed": 8.0, "loop": "none"}],
                },
            )["data"]
            sprite_edit_anim = next(
                (
                    item
                    for item in sprite_edit.get("sprite_frames", {}).get("animations", [])
                    if item.get("name") == "idle"
                ),
                {},
            )
            check(
                "sprite_frames.mutate edits an existing resource",
                sprite_edit.get("saved") is True and sprite_edit_anim.get("loop") == "none",
                sprite_edit,
            )

            library = engine.tool(
                "mesh_library.mutate",
                {
                    "path": "res://probe_meshlib.tres",
                    "operations": [
                        {"action": "create"},
                        {"action": "add_item", "id": 7, "name": "Crate"},
                    ],
                },
            )["data"]
            check(
                "mesh_library.mutate creates an item",
                library.get("saved") is True and int(library.get("item_count", 0)) == 1,
                library,
            )
            check("mesh_library.mutate reports the item id", library.get("items") == [7], library)
            check("mesh_library.mutate writes the resource file", (project / "probe_meshlib.tres").exists(), library)
            tree = engine.tool("workspace.read", {"path": "res://", "mode": "tree", "depth": 2})["data"]
            tree_paths = [item.get("path") for item in tree.get("entries", [])]
            check("workspace.read lists a project tree", int(tree.get("count", 0)) > 0, tree)
            check("workspace.read tree finds the scene", "res://main.tscn" in tree_paths, tree_paths)
            check(
                "workspace.read tree marks directories", any(item.get("dir") for item in tree.get("entries", [])), tree
            )
            batch_dry = engine.tool(
                "workspace.batch",
                {
                    "operations": [{"action": "copy", "from": "res://main.tscn", "to": "res://batch_copy.tscn"}],
                },
                dry_run=True,
            )["data"]
            check("workspace.batch dry-run plans a copy", batch_dry.get("completed") == 1, batch_dry)
            check("workspace.batch dry-run leaves the file", not (project / "batch_copy.tscn").exists(), batch_dry)
            batch_copy = engine.tool(
                "workspace.batch",
                {
                    "operations": [{"action": "copy", "from": "res://main.tscn", "to": "res://batch_copy.tscn"}],
                },
                confirm=True,
            )["data"]
            check(
                "workspace.batch copies a file",
                batch_copy.get("completed") == 1 and (project / "batch_copy.tscn").exists(),
                batch_copy,
            )
            batch_move = engine.tool(
                "workspace.batch",
                {
                    "operations": [{"action": "move", "from": "res://batch_copy.tscn", "to": "res://batch_moved.tscn"}],
                },
                confirm=True,
            )["data"]
            check(
                "workspace.batch moves a file",
                (project / "batch_moved.tscn").exists() and not (project / "batch_copy.tscn").exists(),
                batch_move,
            )
            batch_delete = engine.tool(
                "workspace.batch",
                {
                    "operations": [{"action": "delete", "from": "res://batch_moved.tscn"}],
                },
                confirm=True,
            )["data"]
            check(
                "workspace.batch deletes a file",
                batch_delete.get("completed") == 1 and not (project / "batch_moved.tscn").exists(),
                batch_delete,
            )

            refs = engine.tool("resource.references", {"path": "res://env.tres"})["data"]
            ref_paths = {item["path"] for item in refs.get("references", [])}
            check("resource.references finds main.tscn", "res://main.tscn" in ref_paths, refs)

            deps = engine.tool("resource.references", {"path": "res://main.tscn", "direction": "dependencies"})["data"]
            dep_paths = {item["path"] for item in deps.get("dependencies", [])}
            check("resource.references walks forward dependencies", "res://env.tres" in dep_paths, deps)
            check(
                "dependency walk reports the source edge",
                any(
                    item.get("via") == "res://main.tscn" and item.get("path") == "res://env.tres"
                    for item in deps.get("dependencies", [])
                ),
                deps,
            )
            directory_deps = engine.tool(
                "resource.references", {"path": "res://", "direction": "dependencies", "recursive": True, "depth": 3}
            )["data"]
            directory_paths = {item["path"] for item in directory_deps.get("dependencies", [])}
            check(
                "recursive dependency walk covers the project",
                "res://network_probe.gd" in directory_paths,
                directory_deps,
            )
            bad_direction = raw_tool(
                engine, "resource.references", {"path": "res://main.tscn", "direction": "sideways"}
            )
            check(
                "resource.references rejects an unknown direction",
                bad_direction.get("code") == "invalid_params",
                bad_direction,
            )

            relocate_guard = raw_tool(
                engine,
                "resource.relocate",
                {
                    "from": "res://env.tres",
                    "to": "res://env_blocked.tres",
                    "update_references": False,
                },
                confirm=True,
            )
            check(
                "resource.relocate refuses unreviewed references",
                relocate_guard.get("code") == "references_exist",
                relocate_guard,
            )
            check("resource.relocate guard leaves the asset", (project / "env.tres").is_file(), relocate_guard)
            delete_guard = raw_tool(engine, "resource.delete", {"path": "res://env.tres"}, confirm=True)
            check(
                "resource.delete refuses a referenced asset",
                delete_guard.get("code") == "references_exist",
                delete_guard,
            )
            check("resource.delete guard leaves the asset", (project / "env.tres").is_file(), delete_guard)

            moved_ref = engine.tool(
                "resource.relocate",
                {
                    "from": "res://env.tres",
                    "to": "res://env_moved.tres",
                    "update_references": True,
                },
                confirm=True,
            )["data"]
            check("resource.relocate moves a referenced asset", moved_ref.get("moved") is True, moved_ref)
            main_after_move = (project / "main.tscn").read_text(encoding="utf-8")
            check(
                "resource.relocate rewrites the scene reference",
                "res://env_moved.tres" in main_after_move,
                main_after_move,
            )
            moved_refs = engine.tool("resource.references", {"path": "res://env_moved.tres"})["data"]
            moved_ref_paths = {item["path"] for item in moved_refs.get("references", [])}
            check("resource.references follows the moved path", "res://main.tscn" in moved_ref_paths, moved_refs)
            moved_back = engine.tool(
                "resource.relocate",
                {
                    "from": "res://env_moved.tres",
                    "to": "res://env.tres",
                    "update_references": True,
                },
                confirm=True,
            )["data"]
            check("resource.relocate reverses the move", moved_back.get("moved") is True, moved_back)
            main_after_back = (project / "main.tscn").read_text(encoding="utf-8")
            check(
                "resource.relocate restores the scene reference", "res://env.tres" in main_after_back, main_after_back
            )

            (project / "ui" / "scratch.txt").write_text("scratch\n", encoding="utf-8")
            relocated = engine.tool(
                "resource.relocate",
                {
                    "from": "res://ui/scratch.txt",
                    "to": "res://ui/scratch_moved.txt",
                    "update_references": True,
                },
                confirm=True,
            )["data"]
            check("resource.relocate moves the file", relocated.get("moved") is True, relocated)
            check("resource.relocate removes the old path", not (project / "ui" / "scratch.txt").exists(), relocated)
            check("resource.relocate creates the new path", (project / "ui" / "scratch_moved.txt").is_file(), relocated)

            deleting = engine.tool(
                "resource.delete", {"path": "res://ui/scratch_moved.txt", "force": True}, confirm=True
            )["data"]
            check("resource.delete removes the moved file", deleting.get("deleted") is True, deleting)
            check("resource.delete removes it from disk", not (project / "ui" / "scratch_moved.txt").exists(), deleting)

            nav = engine.tool("navigation.query", {})["data"]
            check("navigation.query finds the region", nav.get("region_count") == 1, nav)
            nav_item = nav.get("regions", [{}])[0]
            check("navigation.query reports a 3D region", nav_item.get("kind") == "3d", nav_item)
            check("navigation.query finds the agent", nav.get("agent_count") == 1, nav)
            baked = engine.tool("navigation.bake", {"node": nav_item.get("node")}, dry_run=True)["data"]
            check("navigation.bake dry-run plans a bake", baked.get("would_bake") is True, baked)
            baked_live = engine.tool("navigation.bake", {"node": nav_item.get("node")})["data"]
            check("navigation.bake commits a baked mesh", baked_live.get("baked") is True, baked_live)
            check("navigation.bake produces polygons", int(baked_live.get("after_polygons", 0)) > 0, baked_live)
            nav_after_bake = engine.tool("navigation.query", {})["data"]
            nav_region_after = nav_after_bake.get("regions", [{}])[0]
            check(
                "navigation.query reads the baked polygons",
                int(nav_region_after.get("polygons", 0)) > 0,
                nav_region_after,
            )
            nav_path = engine.tool(
                "navigation.query",
                {
                    "action": "path",
                    "node": nav_item.get("node"),
                    "from": [-1.0, 1.0, 0.0],
                    "to": [1.0, 1.0, 0.0],
                },
            )["data"]
            check("navigation.query returns a path", int(nav_path.get("point_count", 0)) >= 2, nav_path)
            check("navigation.query reaches the target", nav_path.get("reached") is True, nav_path)

            physics = engine.tool("physics.query", {})["data"]
            check("physics.query finds the body", physics.get("count") == 1, physics)
            body = physics.get("bodies", [{}])[0]
            check("physics.query reads layer", body.get("layer") == 3, body)
            check("physics.query reads the shape", len(body.get("shapes", [])) == 1, body)
            ray = engine.tool(
                "physics.query",
                {
                    "action": "ray",
                    "from": [0.0, 0.0, 5.0],
                    "to": [0.0, 0.0, -5.0],
                },
            )["data"]
            check("physics.query ray hits the body", ray.get("hit") is True, ray)
            check("physics.query ray names the collider", ray.get("collider") == body.get("node"), ray)
            check(
                "physics.query ray reports the hit point",
                abs(float(ray.get("position", [0, 0, 0])[2]) - 1.0) < 0.01,
                ray,
            )
            point_3d = engine.tool(
                "physics.query",
                {
                    "action": "point",
                    "position": [0.0, 0.0, 0.0],
                },
            )["data"]
            check(
                "physics.query point finds the body",
                any(hit.get("collider") == body.get("node") for hit in point_3d.get("hits", [])),
                point_3d,
            )
            shape_3d = engine.tool(
                "physics.query",
                {
                    "action": "shape",
                    "node": body.get("shapes", [{}])[0].get("node"),
                },
            )["data"]
            check(
                "physics.query shape finds the body",
                any(hit.get("collider") == body.get("node") for hit in shape_3d.get("hits", [])),
                shape_3d,
            )
            cast_3d = engine.tool(
                "physics.query",
                {
                    "action": "cast_motion",
                    "node": "/root/Main/Probe",
                    "motion": [0.0, 0.0, -10.0],
                },
            )["data"]
            check("physics.query cast_motion hits the body", cast_3d.get("hit") is True, cast_3d)
            check(
                "physics.query cast_motion reports a safe fraction",
                0.0 <= float(cast_3d.get("safe", -1)) < 1.0,
                cast_3d,
            )
            mutated = engine.tool(
                "physics.mutate",
                {
                    "operations": [
                        {"node": body.get("node"), "layer": 7, "mask": 9},
                        {"node": body.get("shapes", [{}])[0].get("node"), "disabled": True},
                    ]
                },
            )["data"]
            check("physics.mutate commits changes", mutated.get("mutated") is True, mutated)
            physics2 = engine.tool("physics.query", {})["data"]
            body2 = physics2.get("bodies", [{}])[0]
            check("physics.mutate changed the layer", body2.get("layer") == 7, body2)
            check("physics.mutate changed the shape flag", body2.get("shapes", [{}])[0].get("disabled") is True, body2)

            opened_2d = engine.tool("scene.open", {"path": "res://main2d.tscn"})
            check(
                "2D scene opens",
                opened_2d["data"].get("opened") is True or opened_2d["data"].get("path", "").endswith("main2d.tscn"),
                opened_2d,
            )
            sprite_bind = engine.tool(
                "sprite_frames.mutate",
                {
                    "path": sprite_path,
                    "node": "/root/Main2D/Anim",
                    "animation": "idle",
                    "operations": [{"action": "set_animation", "animation": "idle", "speed": 8.0}],
                },
            )["data"]
            check("sprite_frames.mutate binds an AnimatedSprite2D", sprite_bind.get("node_bound") is True, sprite_bind)
            sprite_node_handle = engine.tool(
                "engine.object",
                {
                    "action": "attach",
                    "kind": "node",
                    "path": "/root/Main2D/Anim",
                },
            )["data"].get("handle")
            sprite_node = engine.tool(
                "engine.object",
                {
                    "action": "call",
                    "kind": "node",
                    "handle": sprite_node_handle,
                    "method": "get_animation",
                },
            )["data"]
            check("sprite_frames.mutate selects the bound animation", sprite_node.get("result") == "idle", sprite_node)
            nav_2d = engine.tool("navigation.query", {})["data"]
            check("navigation.query finds the 2D region", nav_2d.get("region_count") == 1, nav_2d)
            nav_2d_item = nav_2d.get("regions", [{}])[0]
            check("navigation.query reports a 2D region", nav_2d_item.get("kind") == "2d", nav_2d_item)
            check("navigation.query reads the 2D polygons", int(nav_2d_item.get("polygons", 0)) > 0, nav_2d_item)
            nav_2d_path = engine.tool(
                "navigation.query",
                {
                    "action": "path",
                    "node": nav_2d_item.get("node"),
                    "from": [-1.0, 0.0],
                    "to": [1.0, 0.0],
                },
            )["data"]
            check("navigation.query returns a 2D path", int(nav_2d_path.get("point_count", 0)) >= 2, nav_2d_path)
            check("navigation.query reaches the 2D target", nav_2d_path.get("reached") is True, nav_2d_path)
            ray_2d = engine.tool(
                "physics.query",
                {
                    "action": "ray",
                    "dimension": "2d",
                    "from": [0.0, 5.0],
                    "to": [0.0, -5.0],
                },
            )["data"]
            check("physics.query 2D ray hits the body", ray_2d.get("hit") is True, ray_2d)
            check("physics.query 2D ray names the collider", ray_2d.get("collider") == "/root/Main2D/Body", ray_2d)
            check(
                "physics.query 2D ray reports the hit point",
                abs(float(ray_2d.get("position", [0, 0])[1]) - 1.0) < 0.01,
                ray_2d,
            )
            point_2d = engine.tool(
                "physics.query",
                {
                    "action": "point",
                    "position": [0.0, 0.0],
                },
            )["data"]
            check(
                "physics.query 2D point finds the body",
                any(hit.get("collider") == "/root/Main2D/Body" for hit in point_2d.get("hits", [])),
                point_2d,
            )
            shape_2d = engine.tool(
                "physics.query",
                {
                    "action": "shape",
                    "node": "/root/Main2D/Body/Shape",
                },
            )["data"]
            check(
                "physics.query 2D shape finds the body",
                any(hit.get("collider") == "/root/Main2D/Body" for hit in shape_2d.get("hits", [])),
                shape_2d,
            )
            cast_2d = engine.tool(
                "physics.query",
                {
                    "action": "cast_motion",
                    "node": "/root/Main2D/Probe",
                    "motion": [0.0, -10.0],
                },
            )["data"]
            check("physics.query 2D cast_motion hits the body", cast_2d.get("hit") is True, cast_2d)
            check(
                "physics.query 2D cast_motion reports a safe fraction",
                0.0 <= float(cast_2d.get("safe", -1)) < 1.0,
                cast_2d,
            )

            reopened = engine.tool("scene.open", {"path": "res://main.tscn"})
            check(
                "3D scene reopens after 2D checks",
                reopened["data"].get("opened") is True or reopened["data"].get("path", "").endswith("main.tscn"),
                reopened,
            )

            world = engine.tool("world.query", {})["data"]
            check("world.query finds the environment", world.get("environment_count") == 1, world)
            check("world.query finds the light", world.get("light_count") == 1, world)
            world_dry = engine.tool(
                "world.mutate",
                {
                    "operations": [
                        {"node": world.get("lights", [{}])[0].get("node"), "properties": {"light_energy": 2.0}},
                    ]
                },
                dry_run=True,
            )["data"]
            check("world.mutate dry-run reports one light change", world_dry.get("light_changes") == 1, world_dry)
            light_node = world.get("lights", [{}])[0].get("node")
            world_write = engine.tool(
                "world.mutate",
                {
                    "operations": [
                        {"node": light_node, "properties": {"light_energy": 2.5}},
                    ]
                },
            )["data"]
            check("world.mutate commits a light change", world_write.get("mutated") is True, world_write)
            world_after = engine.tool("world.query", {})["data"]
            light_after = next(item for item in world_after.get("lights", []) if item.get("node") == light_node)
            check(
                "world.mutate changes light energy", abs(float(light_after.get("energy", 0)) - 2.5) < 0.001, light_after
            )

            particles = engine.tool("particles.query", {})["data"]
            check("particles.query finds the emitter", particles.get("count") == 1, particles)
            particle_item = particles.get("particles", [{}])[0]
            check("particles.query reads amount", particle_item.get("amount") == 16, particle_item)
            particle_dry = engine.tool(
                "particles.mutate",
                {
                    "operations": [
                        {"node": particle_item.get("node"), "properties": {"emitting": True}},
                    ]
                },
                dry_run=True,
            )["data"]
            check("particles.mutate dry-run plans one change", particle_dry.get("count") == 1, particle_dry)
            particle_write = engine.tool(
                "particles.mutate",
                {
                    "operations": [
                        {"node": particle_item.get("node"), "properties": {"emitting": True}},
                    ]
                },
            )["data"]
            check("particles.mutate commits the change", particle_write.get("mutated") is True, particle_write)
            particles_after = engine.tool("particles.query", {})["data"]
            particle_after = next(
                item for item in particles_after.get("particles", []) if item.get("node") == particle_item.get("node")
            )
            check("particles.mutate changes emitting", particle_after.get("emitting") is True, particle_after)

            theme = engine.tool("theme.query", {"path": "res://ui/theme.tres"})["data"]
            check("theme.query sees the Button type", "Button" in theme.get("types", []), theme)
            theme_mutated = engine.tool(
                "theme.mutate",
                {
                    "path": "res://ui/theme.tres",
                    "save": True,
                    "operations": [{"kind": "color.set", "type": "Button", "name": "font_color", "value": "#102030ff"}],
                },
            )["data"]
            check("theme.mutate applies an operation", theme_mutated.get("operations") == 1, theme_mutated)
            check("theme.mutate saves the resource", theme_mutated.get("saved") is True, theme_mutated)
            theme2 = engine.tool("theme.query", {"path": "res://ui/theme.tres"})["data"]
            check("theme.mutate is visible on readback", theme2.get("types", []).count("Button") == 1, theme2)
            check(
                "theme.mutate persists the color", "102030" in str(theme2.get("values", {}).get("Button", {})), theme2
            )

            locale = engine.tool("localization.query", {"include_messages": True})["data"]
            check("localization.query sees a locale", bool(locale.get("locale")), locale)
            check("localization.query sees one translation", locale.get("translation_count") == 1, locale)
            locale_dry = engine.tool(
                "localization.mutate",
                {
                    "operations": [
                        {"kind": "message.set", "path": "res://locale/en.tres", "key": "WORLD", "value": "World"},
                    ]
                },
                dry_run=True,
            )["data"]
            check("localization.mutate dry-run reports the message", locale_dry.get("count") == 1, locale_dry)
            locale_write = engine.tool(
                "localization.mutate",
                {
                    "operations": [
                        {"kind": "message.set", "path": "res://locale/en.tres", "key": "WORLD", "value": "World"},
                    ]
                },
            )["data"]
            check("localization.mutate writes a message", locale_write.get("count") == 1, locale_write)
            locale_after = engine.tool("localization.query", {"include_messages": True})["data"]
            en_entry = next(
                item for item in locale_after.get("translations", []) if item.get("path") == "res://locale/en.tres"
            )
            check("localization.query reads the new message", "WORLD" in en_entry.get("messages", []), en_entry)

            test_result = engine.tool("test.run", {"path": "res://scripts/test_sample.gd"})["data"]
            check("test.run reports a pass", test_result.get("passed") is True, test_result)
            test_fail = engine.tool("test.run", {"path": "res://scripts/test_fail.gd"})["data"]
            check(
                "test.run reports a failure",
                test_fail.get("passed") is False and test_fail.get("failed") == 1,
                test_fail,
            )
            check("test.run keeps failure details", "boom" in test_fail.get("failures", []), test_fail)

            rename_dry = engine.tool(
                "script.rename_symbol",
                {
                    "old": "health",
                    "new": "vitality",
                    "paths": ["res://scripts"],
                },
                dry_run=True,
            )["data"]
            check("script.rename_symbol dry-run finds code identifiers", rename_dry.get("occurrences") == 4, rename_dry)
            rename = engine.tool(
                "script.rename_symbol",
                {
                    "old": "health",
                    "new": "vitality",
                    "paths": ["res://scripts"],
                },
                confirm=True,
            )["data"]
            check("script.rename_symbol writes files", rename.get("renamed") is True, rename)
            actor_text = (project / "scripts" / "actor.gd").read_text(encoding="utf-8")
            helper_text = (project / "scripts" / "helper.gd").read_text(encoding="utf-8")
            check("script.rename_symbol replaces code", "var vitality := 10" in actor_text, actor_text)
            check("script.rename_symbol replaces every file", "var vitality := 5" in helper_text, helper_text)
            check("script.rename_symbol leaves strings alone", '"health"' in actor_text, actor_text)
            check("script.rename_symbol leaves comments alone", "# health stays" in actor_text, actor_text)

            format_path = project / "scripts" / "format_sample.gd"
            format_before = format_path.read_text(encoding="utf-8")
            format_dry = engine.tool(
                "script.format",
                {
                    "paths": ["res://scripts/format_sample.gd"],
                },
                dry_run=True,
            )["data"]
            check("script.format dry-run reports a change", format_dry.get("changed_files") == 1, format_dry)
            check(
                "script.format dry-run keeps the source",
                format_path.read_text(encoding="utf-8") == format_before,
                format_dry,
            )
            format_guard = raw_tool(
                engine,
                "script.format",
                {
                    "paths": ["res://scripts/format_sample.gd"],
                },
            )
            check(
                "script.format asks for confirmation", format_guard.get("code") == "confirmation_required", format_guard
            )
            format_live = engine.tool(
                "script.format",
                {
                    "paths": ["res://scripts/format_sample.gd"],
                },
                confirm=True,
            )["data"]
            check("script.format writes the source", format_live.get("formatted") is True, format_live)
            format_after = format_path.read_text(encoding="utf-8")
            check("script.format removes trailing whitespace", "String:   \n" not in format_after, format_after)
            check("script.format collapses blank lines", "\n\n\n\n" not in format_after, format_after)
            check(
                "script.format keeps one final newline",
                format_after.endswith("\n") and not format_after.endswith("\n\n"),
                repr(format_after[-4:]),
            )

            git = git_path
            subprocess.run([git, "init"], cwd=project, check=True, capture_output=True)
            subprocess.run([git, "config", "user.email", "g76@example.invalid"], cwd=project, check=True)
            subprocess.run([git, "config", "user.name", "G76 Test"], cwd=project, check=True)
            subprocess.run([git, "add", "."], cwd=project, check=True)
            subprocess.run([git, "commit", "-m", "fixture"], cwd=project, check=True, capture_output=True)
            status = engine.tool("git.status", {})["data"]
            check("git.status reads a clean tree", status.get("clean") is True, status)
            log = engine.tool("git.log", {"limit": 5})["data"]
            check("git.log reads the fixture commit", log.get("count") == 1, log)
            (project / "scripts" / "actor.gd").write_text(actor_text + "\n# changed\n", encoding="utf-8")
            diff = engine.tool("git.diff", {"paths": ["res://scripts/actor.gd"]})["data"]
            check("git.diff reports the change", "changed" in diff.get("diff", ""), diff)
            committed = engine.tool(
                "git.commit",
                {
                    "message": "G76 commit",
                    "paths": ["res://scripts/actor.gd", "res://scripts/helper.gd"],
                },
                confirm=True,
            )["data"]
            check("git.commit creates a commit", committed.get("committed") is True, committed)
            status2 = engine.tool("git.status", {})["data"]
            check("git.status is clean after commit", status2.get("clean") is True, status2)

            started = engine.tool(
                "runtime.run",
                {
                    "action": "start",
                    "scene": "res://main.tscn",
                    "timeout_ms": 20000,
                },
            )["data"]
            run_id = str(started.get("run_id", ""))
            check("runtime.run starts a game", bool(run_id), started)
            status_text = ""
            deadline = time.monotonic() + 20
            while time.monotonic() < deadline:
                query = engine.tool("runtime.run", {"action": "query", "run_id": run_id})["data"]
                status_text = str(query.get("status", ""))
                if status_text in {"ready", "exited", "stopped", "timeout"}:
                    break
                time.sleep(0.1)
            stats = raw_tool(engine, "runtime.stats", {"run_id": run_id})
            check("runtime.stats answers", stats.get("ok") is True, stats)
            check("runtime.stats reports nodes", int(stats.get("data", {}).get("nodes", 0)) > 0, stats)
            net = stats.get("data", {}).get("multiplayer", {})
            xr = stats.get("data", {}).get("xr", {})
            check("runtime.stats reports multiplayer identity", isinstance(net.get("unique_id"), (int, float)), net)
            check("runtime.stats reports XR interfaces", int(xr.get("interface_count", -1)) >= 0, xr)
            profile = raw_tool(engine, "runtime.stats", {"run_id": run_id, "frames": 30})
            check("runtime.stats frames>0 answers", profile.get("ok") is True, profile)
            profile_data = profile.get("data", {})
            check("runtime.stats frames>0 samples frames", int(profile_data.get("samples", 0)) > 0, profile)
            fps = profile_data.get("metrics", {}).get("fps", {})
            check("runtime.stats frames>0 aggregates fps", float(fps.get("avg", 0.0)) > 0.0, profile)
            script_start = raw_tool(engine, "runtime.stats", {"run_id": run_id, "action": "script_start"})
            check(
                "runtime.stats starts the script profiler",
                script_start.get("ok") is True and script_start.get("data", {}).get("active") is True,
                script_start,
            )
            script_repeat = raw_tool(engine, "runtime.stats", {"run_id": run_id, "action": "script_start"})
            check(
                "runtime.stats reports an already active profiler",
                script_repeat.get("data", {}).get("already_active") is True,
                script_repeat,
            )
            engine.tool("runtime.wait", {"run_id": run_id, "mode": "frames", "frames": 20})
            script_profile = raw_tool(engine, "runtime.stats", {"run_id": run_id, "action": "script_stop"})
            script_data = script_profile.get("data", {})
            check(
                "runtime.stats stops the script profiler",
                script_profile.get("ok") is True and script_data.get("active") is False,
                script_profile,
            )
            check(
                "runtime.stats samples GDScript functions",
                int(script_data.get("function_count", 0)) > 0,
                script_profile,
            )
            check(
                "runtime.stats names the profiled function",
                any("tick" in str(item.get("signature", "")) for item in script_data.get("functions", [])),
                script_profile,
            )
            engine.tool("runtime.run", {"action": "query", "run_id": run_id, "stop": True})

            print(f"RESULT passed={PASSED} failed={FAILED}")
            return 0 if FAILED == 0 else 1
    finally:
        shutil.rmtree(root, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
