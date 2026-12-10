"""G35 TileMap multi-layer batch.

`tilemap.mutate` already accepts a per-operation `layer`; G35 proves one call can
edit several legacy TileMap layers, that the whole batch is one undo action,
and that dry-run / bad-layer rejection do not touch any layer.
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


def layer(engine: V2Engine, index: int) -> dict:
    return engine.tool("tilemap.query", {"node": "/root/Main/LegacyLayers", "layer": index})["data"]


def cell_at(data: dict, x: int, y: int) -> dict:
    for cell in data["used_cells"]:
        if cell["x"] == x and cell["y"] == y:
            return cell
    return {}


root = Path(tempfile.mkdtemp(prefix="g35-tilemap-layers-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g15-project", project)
    with V2Engine(exe=args.exe, project=project, token="g35") as engine:
        names = {tool["name"] for tool in engine.call("tools/list", {})["result"]["tools"]}
        check("tool count is at least 59", len(names) >= 59, len(names))
        engine.tool("scene.open", {"path": "res://g35_layers.tscn"})

        ground = layer(engine, 0)
        decor = layer(engine, 1)
        overhead = layer(engine, 2)
        check("legacy node has three layers", ground["layers_count"] == 3, str(ground))
        check("layer 0 name", ground["layer_name"] == "Ground", str(ground))
        check("layer 1 name", decor["layer_name"] == "Decor", str(decor))
        check("layer 2 name", overhead["layer_name"] == "Overhead", str(overhead))
        check("layer 0 starts with one cell", ground["total_used_cells"] == 1, str(ground))
        check("layer 1 starts empty", decor["total_used_cells"] == 0, str(decor))
        check("layer 2 starts empty", overhead["total_used_cells"] == 0, str(overhead))

        operations = [
            {"op": "cell.set", "layer": 0, "x": 2, "y": 0, "source_id": 0, "atlas": [0, 0]},
            {"op": "cell.set", "layer": 1, "x": 2, "y": 1, "source_id": 0, "atlas": [1, 0]},
            {"op": "cell.set", "layer": 2, "x": 2, "y": 2, "source_id": 0, "atlas": [0, 0]},
        ]
        dry = engine.tool(
            "tilemap.mutate",
            {"node": "/root/Main/LegacyLayers", "operations": operations},
            dry_run=True,
        )["data"]
        check("dry-run reports three sets", dry["cells_set"] == 3, str(dry))
        check("dry-run reports no undo", dry["undo_recorded"] is False, str(dry))
        check("dry-run leaves layer 0", layer(engine, 0)["total_used_cells"] == 1, str(layer(engine, 0)))
        check("dry-run leaves layer 1", layer(engine, 1)["total_used_cells"] == 0, str(layer(engine, 1)))
        check("dry-run leaves layer 2", layer(engine, 2)["total_used_cells"] == 0, str(layer(engine, 2)))

        bad = structured_error(
            engine,
            "tilemap.mutate",
            {
                "node": "/root/Main/LegacyLayers",
                "operations": [
                    {"op": "cell.set", "layer": 0, "x": 3, "y": 0, "source_id": 0, "atlas": [0, 0]},
                    {"op": "cell.set", "layer": 3, "x": 0, "y": 0, "source_id": 0, "atlas": [0, 0]},
                ],
            },
        )
        check("layer 3 is rejected", bad.get("code") == "invalid_params", str(bad))
        check("rejected batch leaves layer 0", layer(engine, 0)["total_used_cells"] == 1, str(layer(engine, 0)))

        applied = engine.tool(
            "tilemap.mutate",
            {"node": "/root/Main/LegacyLayers", "operations": operations},
        )["data"]
        check("batch reports three sets", applied["cells_set"] == 3, str(applied))
        check("batch records one undo", applied["undo_recorded"] is True, str(applied))
        check("layer 0 got its cell", cell_at(layer(engine, 0), 2, 0).get("atlas") == [0, 0], str(layer(engine, 0)))
        check("layer 1 got its cell", cell_at(layer(engine, 1), 2, 1).get("atlas") == [1, 0], str(layer(engine, 1)))
        check("layer 2 got its cell", cell_at(layer(engine, 2), 2, 2).get("atlas") == [0, 0], str(layer(engine, 2)))

        undoed = engine.tool("editor.undo", {"mode": "undo"})["data"]
        check("undo succeeds", undoed.get("applied") is True and undoed.get("status") == "applied", str(undoed))
        check("undo restores layer 0", layer(engine, 0)["total_used_cells"] == 1, str(layer(engine, 0)))
        check("undo restores layer 1", layer(engine, 1)["total_used_cells"] == 0, str(layer(engine, 1)))
        check("undo restores layer 2", layer(engine, 2)["total_used_cells"] == 0, str(layer(engine, 2)))

        redoed = engine.tool("editor.undo", {"mode": "redo"})["data"]
        check("redo succeeds", redoed.get("applied") is True and redoed.get("status") == "applied", str(redoed))
        check("redo restores layer 0", cell_at(layer(engine, 0), 2, 0) != {}, str(layer(engine, 0)))
        check("redo restores layer 1", cell_at(layer(engine, 1), 2, 1) != {}, str(layer(engine, 1)))
        check("redo restores layer 2", cell_at(layer(engine, 2), 2, 2) != {}, str(layer(engine, 2)))
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G35_RESULT passed={passed} failed={failed}")
sys.exit(1 if failed else 0)
