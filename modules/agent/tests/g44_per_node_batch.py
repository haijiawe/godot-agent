"""G44 per-node TileMap/GridMap batches.

`targets` lets one mutate call carry different operations for each node while
still validating every target before writing and recording one undo action.
"""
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
args = parser.parse_args()

passed = 0
failed = 0


def check(name: str, condition: bool, detail: str = "") -> None:
    global passed, failed
    if condition:
        passed += 1
        print(f"PASS {name}")
    else:
        failed += 1
        print(f"FAIL {name} {detail}")


def structured_error(engine: V2Engine, name: str, arguments: dict, *, dry_run: bool = False) -> dict:
    reply = engine.call("tools/call", {"name": name, "arguments": arguments, "dry_run": dry_run})
    if "error" in reply:
        return {"code": "rpc_error", "message": str(reply["error"])}
    return reply.get("result", {}).get("structuredContent", {})


def tile_count(engine: V2Engine, node: str) -> int:
    return engine.tool("tilemap.query", {"node": node})["data"]["total_used_cells"]


def grid_count(engine: V2Engine, node: str) -> int:
    return engine.tool("gridmap.query", {"node": node})["data"]["total_used_cells"]


root = Path(tempfile.mkdtemp(prefix="g44-per-node-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g41-project", project)
    with V2Engine(exe=args.exe, project=project, token="g44") as engine:
        names = {tool["name"] for tool in engine.call("tools/list", {})["result"]["tools"]}
        check("tool count is at least 59", len(names) >= 59, len(names))
        engine.tool("scene.open", {"path": "res://g41_scene.tscn"})

        check("ground starts with 2 cells", tile_count(engine, "/root/Main/Ground") == 2)
        check("ground2 starts empty", tile_count(engine, "/root/Main/Ground2") == 0)

        tile_targets = [
            {
                "node": "/root/Main/Ground",
                "operations": [{"op": "cells.fill", "rect": [20, 20, 2, 1], "source_id": 0, "atlas": [1, 0]}],
            },
            {
                "node": "/root/Main/Ground2",
                "operations": [
                    {"op": "cell.set", "x": 30, "y": 30, "source_id": 0, "atlas": [0, 0]},
                    {"op": "cell.set", "x": 30, "y": 31, "source_id": 0, "atlas": [0, 0]},
                ],
            },
        ]
        dry = engine.tool("tilemap.mutate", {"targets": tile_targets}, dry_run=True)["data"]
        check("tile targets dry-run reports both", dry.get("target_count") == 2, str(dry))
        check("tile targets dry-run is per-node", dry.get("batch_mode") == "per_node", str(dry))
        check("tile targets dry-run reports 3 operations", dry.get("operation_count") == 3, str(dry))
        check("tile targets dry-run reports 4 cells", dry.get("cells_changed") == 4, str(dry))
        check("tile targets dry-run leaves ground", tile_count(engine, "/root/Main/Ground") == 2, str(dry))
        check("tile targets dry-run leaves ground2", tile_count(engine, "/root/Main/Ground2") == 0, str(dry))

        tiled = engine.tool("tilemap.mutate", {"targets": tile_targets})["data"]
        check("tile targets apply", tiled.get("undo_recorded") is True, str(tiled))
        check("tile targets apply 4 cells", tiled.get("cells_changed") == 4, str(tiled))
        check("ground gained 2 cells", tile_count(engine, "/root/Main/Ground") == 4, str(tiled))
        check("ground2 gained 2 cells", tile_count(engine, "/root/Main/Ground2") == 2, str(tiled))

        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        check("tile targets undo restores ground", tile_count(engine, "/root/Main/Ground") == 2)
        check("tile targets undo restores ground2", tile_count(engine, "/root/Main/Ground2") == 0)
        engine.tool("editor.undo", {"mode": "redo", "steps": 1, "agent_only": True})
        check("tile targets redo restores ground", tile_count(engine, "/root/Main/Ground") == 4)
        check("tile targets redo restores ground2", tile_count(engine, "/root/Main/Ground2") == 2)
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})

        grid_targets = [
            {
                "node": "/root/Main/Blocks",
                "operations": [{"op": "cells.fill", "min": [5, 0, 0], "max": [6, 0, 0], "item": 1, "orientation": 0}],
            },
            {
                "node": "/root/Main/Blocks2",
                "operations": [{"op": "cell.set", "x": 7, "y": 0, "z": 0, "item": 0, "orientation": 0}],
            },
        ]
        grid_dry = engine.tool("gridmap.mutate", {"targets": grid_targets}, dry_run=True)["data"]
        check("grid targets dry-run reports both", grid_dry.get("target_count") == 2, str(grid_dry))
        check("grid targets dry-run reports 2 operations", grid_dry.get("operation_count") == 2, str(grid_dry))
        check("grid targets dry-run reports 3 cells", grid_dry.get("cells_changed") == 3, str(grid_dry))
        check("grid dry-run leaves blocks", grid_count(engine, "/root/Main/Blocks") == 2)
        check("grid dry-run leaves blocks2", grid_count(engine, "/root/Main/Blocks2") == 0)

        gridded = engine.tool("gridmap.mutate", {"targets": grid_targets})["data"]
        check("grid targets apply", gridded.get("undo_recorded") is True, str(gridded))
        check("grid targets apply 3 cells", gridded.get("cells_changed") == 3, str(gridded))
        check("blocks gained 2 cells", grid_count(engine, "/root/Main/Blocks") == 4, str(gridded))
        check("blocks2 gained 1 cell", grid_count(engine, "/root/Main/Blocks2") == 1, str(gridded))

        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        check("grid targets undo restores blocks", grid_count(engine, "/root/Main/Blocks") == 2)
        check("grid targets undo restores blocks2", grid_count(engine, "/root/Main/Blocks2") == 0)
        engine.tool("editor.undo", {"mode": "redo", "steps": 1, "agent_only": True})
        check("grid targets redo restores blocks2", grid_count(engine, "/root/Main/Blocks2") == 1)
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})

        engine.tool("scene.open", {"path": "res://g41_terrain.tscn"})
        check("terrain ground starts with 2 cells", tile_count(engine, "/root/Main/Ground") == 2)
        check("terrain ground2 starts empty", tile_count(engine, "/root/Main/Ground2") == 0)
        terrain_targets = [
            {
                "node": "/root/Main/Ground2",
                "operations": [{
                    "op": "cells.terrain_connect",
                    "cells": [[0, 0], [1, 0], [2, 0], [3, 0]],
                    "terrain_set": 0,
                    "terrain": 0,
                }],
            },
            {
                "node": "/root/Main/Ground",
                "operations": [{"op": "cell.set", "x": 8, "y": 8, "source_id": 0, "atlas": [0, 0]}],
            },
        ]
        terrain = engine.tool("tilemap.mutate", {"targets": terrain_targets})["data"]
        check("per-node terrain reports one terrain op", terrain.get("terrain_operations") == 1, str(terrain))
        check("per-node terrain changes 5 cells", terrain.get("cells_changed") == 5, str(terrain))
        check("per-node terrain fills ground2", tile_count(engine, "/root/Main/Ground2") == 4, str(terrain))
        check("per-node terrain adds ground cell", tile_count(engine, "/root/Main/Ground") == 3, str(terrain))
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        check("per-node terrain undo restores ground", tile_count(engine, "/root/Main/Ground") == 2)
        check("per-node terrain undo restores ground2", tile_count(engine, "/root/Main/Ground2") == 0)

        conflict = structured_error(
            engine,
            "tilemap.mutate",
            {"targets": tile_targets, "operations": [{"op": "cell.erase", "x": 1, "y": 1}]},
            dry_run=True,
        )
        check("targets cannot mix with operations", conflict.get("code") == "invalid_params", str(conflict))

        empty = structured_error(engine, "tilemap.mutate", {"targets": []}, dry_run=True)
        check("empty targets is invalid", empty.get("code") == "invalid_params", str(empty))

        duplicate = structured_error(
            engine,
            "tilemap.mutate",
            {"targets": [tile_targets[0], tile_targets[0]]},
            dry_run=True,
        )
        check("duplicate targets rejected", duplicate.get("code") == "invalid_params", str(duplicate))

        missing = structured_error(
            engine,
            "tilemap.mutate",
            {
                "targets": [
                    tile_targets[0],
                    {"node": "/root/Main/Missing", "operations": [{"op": "cell.erase", "x": 1, "y": 1}]},
                ]
            },
            dry_run=True,
        )
        check("missing target fails before write", missing.get("code") == "not_found", str(missing))
        check("failed targets leave ground", tile_count(engine, "/root/Main/Ground") == 2)

        bad_grid = structured_error(
            engine,
            "gridmap.mutate",
            {"targets": [{"node": "/root/Main/Blocks", "layer": 1, "operations": [{"op": "cells.clear"}]}]},
            dry_run=True,
        )
        check("grid targets reject layer", bad_grid.get("code") == "invalid_params", str(bad_grid))

        bad_second = structured_error(
            engine,
            "tilemap.mutate",
            {
                "targets": [
                    tile_targets[0],
                    {"node": "/root/Main/Ground2", "operations": [{"op": "nope"}]},
                ]
            },
            dry_run=True,
        )
        check("bad second target fails whole call", bad_second.get("code") == "invalid_params", str(bad_second))
        check("bad second target leaves ground", tile_count(engine, "/root/Main/Ground") == 2)
        check("bad second target leaves ground2", tile_count(engine, "/root/Main/Ground2") == 0)
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G44_RESULT passed={passed} failed={failed}")
sys.exit(0 if failed == 0 else 1)
