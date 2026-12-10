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


def tile_cells(engine: V2Engine, node: str) -> list[dict]:
    return engine.tool("tilemap.query", {"node": node, "limit": 64})["data"]["used_cells"]

def tile_cells_layer(engine: V2Engine, node: str, layer: int) -> list[dict]:
    return engine.tool("tilemap.query", {"node": node, "layer": layer, "limit": 64})["data"]["used_cells"]


root = Path(tempfile.mkdtemp(prefix="g42-terrain-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g41-project", project)
    with V2Engine(exe=args.exe, project=project, token="g42") as engine:
        engine.tool("scene.open", {"path": "res://g41_terrain.tscn"})
        check("ground terrain starts with 2 cells", len(tile_cells(engine, "/root/Main/Ground")) == 2)
        check("ground2 starts empty", len(tile_cells(engine, "/root/Main/Ground2")) == 0)

        dry = engine.tool(
            "tilemap.mutate",
            {
                "node": "/root/Main/Ground2",
                "operations": [{
                    "op": "cells.terrain_connect",
                    "cells": [[0, 0], [1, 0], [2, 0], [3, 0]],
                    "terrain_set": 0,
                    "terrain": 0,
                }],
            },
            dry_run=True,
        )["data"]
        check("terrain dry-run reports operation", dry.get("terrain_operations") == 1, str(dry))
        check("terrain dry-run requests 4 cells", dry.get("terrain_cells_requested") == 4, str(dry))
        check("terrain dry-run changes cells", dry.get("cells_changed", 0) >= 4, str(dry))
        check("terrain dry-run leaves ground2 empty", len(tile_cells(engine, "/root/Main/Ground2")) == 0, str(dry))

        painted = engine.tool(
            "tilemap.mutate",
            {
                "node": "/root/Main/Ground2",
                "operations": [{
                    "op": "cells.terrain_connect",
                    "cells": [[0, 0], [1, 0], [2, 0], [3, 0]],
                    "terrain_set": 0,
                    "terrain": 0,
                }],
            },
        )["data"]
        check("terrain paint records undo", painted.get("undo_recorded") is True, str(painted))
        check("terrain paint changed at least 4", painted.get("cells_changed", 0) >= 4, str(painted))
        after = tile_cells(engine, "/root/Main/Ground2")
        check("terrain paint fills 4 cells", len(after) >= 4, str(after))
        check("terrain tiles use source 0", all(cell.get("source_id") == 0 for cell in after), str(after))

        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        check("terrain undo clears ground2", len(tile_cells(engine, "/root/Main/Ground2")) == 0)
        engine.tool("editor.undo", {"mode": "redo", "steps": 1, "agent_only": True})
        check("terrain redo restores ground2", len(tile_cells(engine, "/root/Main/Ground2")) >= 4)
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})

        path_dry = engine.tool(
            "tilemap.mutate",
            {
                "node": "/root/Main/Ground2",
                "operations": [{
                    "op": "cells.terrain_path",
                    "path": [[0, 0], [0, 1], [1, 1], [1, 2]],
                    "terrain_set": 0,
                    "terrain": 0,
                }],
            },
            dry_run=True,
        )["data"]
        check("terrain path dry-run works", path_dry.get("terrain_operations") == 1, str(path_dry))
        check("terrain path requests 4", path_dry.get("terrain_cells_requested") == 4, str(path_dry))
        check("terrain path dry-run leaves ground2 empty", len(tile_cells(engine, "/root/Main/Ground2")) == 0, str(path_dry))

        path_painted = engine.tool(
            "tilemap.mutate",
            {
                "node": "/root/Main/Ground2",
                "operations": [{
                    "op": "cells.terrain_path",
                    "path": [[0, 0], [0, 1], [1, 1], [1, 2]],
                    "terrain_set": 0,
                    "terrain": 0,
                }],
            },
        )["data"]
        check("terrain path records undo", path_painted.get("undo_recorded") is True, str(path_painted))
        check("terrain path fills cells", len(tile_cells(engine, "/root/Main/Ground2")) >= 4, str(path_painted))
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        check("terrain path undo clears ground2", len(tile_cells(engine, "/root/Main/Ground2")) == 0)

        multi = engine.tool(
            "tilemap.mutate",
            {
                "nodes": ["/root/Main/Ground", "/root/Main/Ground2"],
                "operations": [{
                    "op": "cells.terrain_connect",
                    "cells": [[0, 0], [1, 0], [2, 0], [3, 0]],
                    "terrain_set": 0,
                    "terrain": 0,
                }],
            },
        )["data"]
        check("terrain batch reports two targets", multi.get("target_count") == 2, str(multi))
        check("terrain batch records undo", multi.get("undo_recorded") is True, str(multi))
        check("terrain batch fills ground", len(tile_cells(engine, "/root/Main/Ground")) >= 4, str(multi))
        check("terrain batch fills ground2", len(tile_cells(engine, "/root/Main/Ground2")) >= 4, str(multi))
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        check("terrain batch undo restores ground", len(tile_cells(engine, "/root/Main/Ground")) == 2)
        check("terrain batch undo restores ground2", len(tile_cells(engine, "/root/Main/Ground2")) == 0)

        engine.tool("scene.open", {"path": "res://g42_legacy_terrain.tscn"})
        legacy_before = len(tile_cells(engine, "/root/Main/LegacyLayers"))
        check("legacy terrain starts with cells", legacy_before >= 1, str(legacy_before))
        legacy = engine.tool(
            "tilemap.mutate",
            {
                "node": "/root/Main/LegacyLayers",
                "layer": 0,
                "operations": [{
                    "op": "cells.terrain_connect",
                    "cells": [[0, 0], [1, 0], [2, 0], [3, 0]],
                    "terrain_set": 0,
                    "terrain": 0,
                }],
            },
        )["data"]
        check("legacy terrain paint records undo", legacy.get("undo_recorded") is True, str(legacy))
        check("legacy terrain paint fills layer 0", len(tile_cells(engine, "/root/Main/LegacyLayers")) >= 4, str(legacy))
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        check("legacy terrain undo restores layer 0", len(tile_cells(engine, "/root/Main/LegacyLayers")) == legacy_before)

        legacy_layer = engine.tool(
            "tilemap.mutate",
            {
                "node": "/root/Main/LegacyLayers",
                "layer": 1,
                "operations": [{
                    "op": "cells.terrain_path",
                    "path": [[0, 0], [0, 1], [1, 1]],
                    "terrain_set": 0,
                    "terrain": 0,
                }],
            },
        )["data"]
        check("legacy terrain layer 1 records undo", legacy_layer.get("undo_recorded") is True, str(legacy_layer))
        check("legacy terrain layer 1 fills", len(tile_cells_layer(engine, "/root/Main/LegacyLayers", 1)) >= 3, str(legacy_layer))
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        check("legacy terrain layer 1 undo restores", len(tile_cells_layer(engine, "/root/Main/LegacyLayers", 1)) == 0)

        engine.tool("scene.open", {"path": "res://g41_terrain.tscn"})

        bad_set = structured_error(
            engine,
            "tilemap.mutate",
            {"node": "/root/Main/Ground2", "operations": [{"op": "cells.terrain_connect", "cells": [[0, 0]], "terrain_set": 9, "terrain": 0}]},
            dry_run=True,
        )
        check("bad terrain set rejected", bad_set.get("code") == "invalid_params", str(bad_set))
        bad_terrain = structured_error(
            engine,
            "tilemap.mutate",
            {"node": "/root/Main/Ground2", "operations": [{"op": "cells.terrain_connect", "cells": [[0, 0]], "terrain_set": 0, "terrain": 9}]},
            dry_run=True,
        )
        check("bad terrain rejected", bad_terrain.get("code") == "invalid_params", str(bad_terrain))
        mixed = structured_error(
            engine,
            "tilemap.mutate",
            {"node": "/root/Main/Ground2", "operations": [
                {"op": "cell.set", "x": 5, "y": 5, "source_id": 0, "atlas": [0, 0]},
                {"op": "cells.terrain_connect", "cells": [[0, 0]], "terrain_set": 0, "terrain": 0},
            ]},
            dry_run=True,
        )
        check("terrain operation must be alone", mixed.get("code") == "invalid_params", str(mixed))
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G42_RESULT passed={passed} failed={failed}")
sys.exit(0 if failed == 0 else 1)



