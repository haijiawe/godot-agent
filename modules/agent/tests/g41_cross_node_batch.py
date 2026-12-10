"""G41 tilemap/gridmap cross-node batch.

One mutate call applies the same operations to every node in `nodes`, validates
all targets before writing, and records one undo action for all nodes.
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


root = Path(tempfile.mkdtemp(prefix="g41-cross-node-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g41-project", project)
    with V2Engine(exe=args.exe, project=project, token="g41") as engine:
        names = {tool["name"] for tool in engine.call("tools/list", {})["result"]["tools"]}
        check("tool count is at least 59", len(names) >= 59, len(names))
        engine.tool("scene.open", {"path": "res://g41_scene.tscn"})

        check("ground starts with 2 cells", tile_count(engine, "/root/Main/Ground") == 2)
        check("ground2 starts empty", tile_count(engine, "/root/Main/Ground2") == 0)
        check("blocks starts with 2 cells", grid_count(engine, "/root/Main/Blocks") == 2)
        check("blocks2 starts empty", grid_count(engine, "/root/Main/Blocks2") == 0)

        dry = engine.tool(
            "tilemap.mutate",
            {
                "nodes": ["/root/Main/Ground", "/root/Main/Ground2"],
                "operations": [{"op": "cells.fill", "rect": [4, 4, 2, 2], "source_id": 0, "atlas": [1, 0]}],
            },
            dry_run=True,
        )["data"]
        check("tile batch dry-run reports both targets", dry.get("target_count") == 2, str(dry))
        check("tile batch dry-run reports 8 cells", dry.get("cells_changed") == 8, str(dry))
        check("tile batch dry-run leaves ground", tile_count(engine, "/root/Main/Ground") == 2, str(dry))
        check("tile batch dry-run leaves ground2", tile_count(engine, "/root/Main/Ground2") == 0, str(dry))

        tiled = engine.tool(
            "tilemap.mutate",
            {
                "nodes": ["/root/Main/Ground", "/root/Main/Ground2"],
                "operations": [{"op": "cells.fill", "rect": [4, 4, 2, 2], "source_id": 0, "atlas": [1, 0]}],
            },
        )["data"]
        check("tile batch applies", tiled.get("undo_recorded") is True, str(tiled))
        check("tile batch changed 8", tiled.get("cells_changed") == 8, str(tiled))
        check("tile batch lists two nodes", len(tiled.get("nodes", [])) == 2, str(tiled))
        check("ground gained 4 cells", tile_count(engine, "/root/Main/Ground") == 6, str(tiled))
        check("ground2 gained 4 cells", tile_count(engine, "/root/Main/Ground2") == 4, str(tiled))

        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        check("tile batch undo restores ground", tile_count(engine, "/root/Main/Ground") == 2)
        check("tile batch undo restores ground2", tile_count(engine, "/root/Main/Ground2") == 0)
        engine.tool("editor.undo", {"mode": "redo", "steps": 1, "agent_only": True})
        check("tile batch redo restores ground", tile_count(engine, "/root/Main/Ground") == 6)
        check("tile batch redo restores ground2", tile_count(engine, "/root/Main/Ground2") == 4)
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})

        grid_dry = engine.tool(
            "gridmap.mutate",
            {
                "nodes": ["/root/Main/Blocks", "/root/Main/Blocks2"],
                "operations": [{"op": "cells.fill", "min": [0, 0, 0], "max": [1, 0, 0], "item": 0, "orientation": 0}],
            },
            dry_run=True,
        )["data"]
        check("grid batch dry-run reports both targets", grid_dry.get("target_count") == 2, str(grid_dry))
        check("grid batch dry-run reports 4 cells", grid_dry.get("cells_changed") == 4, str(grid_dry))
        check("grid batch dry-run leaves blocks", grid_count(engine, "/root/Main/Blocks") == 2)
        check("grid batch dry-run leaves blocks2", grid_count(engine, "/root/Main/Blocks2") == 0)

        gridded = engine.tool(
            "gridmap.mutate",
            {
                "nodes": ["/root/Main/Blocks", "/root/Main/Blocks2"],
                "operations": [{"op": "cells.fill", "min": [0, 0, 0], "max": [1, 0, 0], "item": 0, "orientation": 0}],
            },
        )["data"]
        check("grid batch applies", gridded.get("undo_recorded") is True, str(gridded))
        check("grid batch changed 4", gridded.get("cells_changed") == 4, str(gridded))
        check("blocks still has 2 cells after fill", grid_count(engine, "/root/Main/Blocks") == 2, str(gridded))
        check("blocks2 gained 2 cells", grid_count(engine, "/root/Main/Blocks2") == 2, str(gridded))

        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        check("grid batch undo restores blocks", grid_count(engine, "/root/Main/Blocks") == 2)
        check("grid batch undo restores blocks2", grid_count(engine, "/root/Main/Blocks2") == 0)
        engine.tool("editor.undo", {"mode": "redo", "steps": 1, "agent_only": True})
        check("grid batch redo restores blocks2", grid_count(engine, "/root/Main/Blocks2") == 2)
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})

        empty = structured_error(engine, "tilemap.mutate", {"nodes": [], "operations": []}, dry_run=True)
        check("empty nodes is invalid", empty.get("code") == "invalid_params", str(empty))
        bad_entry = structured_error(
            engine,
            "gridmap.mutate",
            {"nodes": ["/root/Main/Blocks", 3], "operations": []},
            dry_run=True,
        )
        check("non-string node is invalid", bad_entry.get("code") == "invalid_params", str(bad_entry))
        missing = structured_error(
            engine,
            "tilemap.mutate",
            {"nodes": ["/root/Main/Ground", "/root/Main/Missing"], "operations": []},
            dry_run=True,
        )
        check("missing node fails before write", missing.get("code") == "not_found", str(missing))
        check("failed tile batch leaves ground", tile_count(engine, "/root/Main/Ground") == 2)
        too_many = structured_error(
            engine,
            "gridmap.mutate",
            {"nodes": ["/root/Main/Blocks"] * 17, "operations": []},
            dry_run=True,
        )
        check("too many nodes is invalid", too_many.get("code") == "invalid_params", str(too_many))

        single = engine.tool(
            "tilemap.mutate",
            {"node": "/root/Main/Ground2", "operations": [{"op": "cell.set", "x": 9, "y": 9, "source_id": 0, "atlas": [0, 0]}]},
        )["data"]
        check("single node still works", single.get("target_count") == 1, str(single))
        check("single node writes one cell", tile_count(engine, "/root/Main/Ground2") == 1, str(single))
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G41_RESULT passed={passed} failed={failed}")
sys.exit(0 if failed == 0 else 1)
