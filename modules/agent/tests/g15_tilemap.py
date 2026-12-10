"""G15 high-level tilemap and gridmap tools: query, batch mutation, undo/redo.

The fixture is copied to a temp directory so scene.save can be exercised without
touching the checked-in scenes. The fixture contains both a TileMapLayer and a
legacy TileMap, plus a GridMap with a two-item MeshLibrary.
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
    reply = engine.call(
        "tools/call",
        {"name": name, "arguments": arguments, "dry_run": dry_run},
    )
    if "error" in reply:
        return {"code": "rpc_error", "message": str(reply["error"])}
    return reply.get("result", {}).get("structuredContent", {})


def cell2(cells: list[dict], x: int, y: int) -> dict:
    for cell in cells:
        if cell.get("x") == x and cell.get("y") == y:
            return cell
    return {}


def cell3(cells: list[dict], x: int, y: int, z: int) -> dict:
    for cell in cells:
        if cell.get("x") == x and cell.get("y") == y and cell.get("z") == z:
            return cell
    return {}


root = Path(tempfile.mkdtemp(prefix="g15-tilemap-test-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g15-project", project)
    with V2Engine(exe=args.exe, project=project, token="g15") as engine:
        tools = engine.call("tools/list", {})["result"]["tools"]
        names = {tool["name"] for tool in tools}
        check("tools list has tilemap.query", "tilemap.query" in names, sorted(names))
        check("tools list has tilemap.mutate", "tilemap.mutate" in names, sorted(names))
        check("tools list has gridmap.query", "gridmap.query" in names, sorted(names))
        check("tools list has gridmap.mutate", "gridmap.mutate" in names, sorted(names))
        check("tools list has at least 59 tools", len(names) >= 59, len(names))

        opened = engine.tool("scene.open", {"path": "res://g15_scene.tscn"})
        check("scene opens", opened.get("data", {}).get("path", "").endswith("g15_scene.tscn"), str(opened))
        version = engine.tool("scene.query", {"root": "/root/Main", "depth": 1})["data"]["scene_version"]

        tile_query = engine.tool("tilemap.query", {"node": "/root/Main/Ground"})["data"]
        check("tile query class", tile_query["class"] == "TileMapLayer", str(tile_query))
        check("tile query logical node", tile_query["node"] == "/root/Main/Ground", str(tile_query))
        check("tile query layer default", tile_query["layer"] == 0, str(tile_query))
        check("tile query layer count", tile_query["layers_count"] == 1, str(tile_query))
        check("tile query used count", tile_query["total_used_cells"] == 2, str(tile_query))
        check("tile query returns two cells", tile_query["used_cell_count"] == 2, str(tile_query))
        check("tile query scene version", tile_query["scene_version"] == version, str(tile_query))
        check("tile cell 0,0 source", cell2(tile_query["used_cells"], 0, 0).get("source_id") == 0, str(tile_query))
        check("tile cell 0,0 atlas", cell2(tile_query["used_cells"], 0, 0).get("atlas") == [0, 0], str(tile_query))
        check("tile cell 2,1 atlas", cell2(tile_query["used_cells"], 2, 1).get("atlas") == [1, 0], str(tile_query))
        tile_set = tile_query["tile_set"]
        check("tile set has one source", tile_set["source_count"] == 1, str(tile_set))
        check("tile set size", tile_set["tile_size"] == [16, 16], str(tile_set))
        check("tile set source tiles", tile_set["sources"][0]["tiles"] == [[0, 0], [1, 0]], str(tile_set))
        check("tile set is not truncated", tile_query["tile_set_truncated"] is False, str(tile_query))

        filtered = engine.tool(
            "tilemap.query",
            {"node": "/root/Main/Ground", "rect": [0, 0, 2, 1]},
        )["data"]
        check("tile rect filters total", filtered["total_used_cells"] == 1, str(filtered))
        check("tile rect keeps 0,0", cell2(filtered["used_cells"], 0, 0) != {}, str(filtered))
        bad_rect = structured_error(
            engine,
            "tilemap.query",
            {"node": "/root/Main/Ground", "rect": [2147483000, 0, 2, 1]},
        )
        check(
            "tile query rejects overflowing rect",
            bad_rect.get("code") == "invalid_params" and "coordinate range" in bad_rect.get("message", ""),
            str(bad_rect),
        )

        limited = engine.tool("tilemap.query", {"node": "/root/Main/Ground", "limit": 1})
        check("tile limit truncates cells", limited["data"]["used_cell_count"] == 1, str(limited))
        check("tile limit keeps total", limited["data"]["total_used_cells"] == 2, str(limited))
        check("tile limit flags truncation", limited["data"]["truncated"] is True, str(limited))
        check("tile limit warns", bool(limited.get("warnings")), str(limited))

        no_tileset = engine.tool(
            "tilemap.query",
            {"node": "/root/Main/Ground", "include_tileset": False},
        )["data"]
        check("tile query can omit tileset", "tile_set" not in no_tileset, str(no_tileset))

        wrong_node = structured_error(engine, "tilemap.query", {"node": "/root/Main/Blocks"})
        check("tile query rejects gridmap", wrong_node.get("code") == "invalid_params", str(wrong_node))
        bad_layer = structured_error(engine, "tilemap.query", {"node": "/root/Main/Ground", "layer": 1})
        check("tile layer query rejects nonzero", bad_layer.get("code") == "invalid_params", str(bad_layer))

        dry = engine.tool(
            "tilemap.mutate",
            {
                "node": "/root/Main/Ground",
                "operations": [{"op": "cell.set", "x": 1, "y": 0, "source_id": 0, "atlas": [0, 0]}],
                "base_version": version,
            },
            dry_run=True,
        )["data"]
        check("tile dry run reports one set", dry["cells_set"] == 1, str(dry))
        check("tile dry run would change", dry["changed"] is True, str(dry))
        check("tile dry run records no undo", dry["undo_recorded"] is False, str(dry))
        unchanged = engine.tool("tilemap.query", {"node": "/root/Main/Ground"})["data"]
        check("tile dry run leaves two cells", unchanged["total_used_cells"] == 2, str(unchanged))

        mutated = engine.tool(
            "tilemap.mutate",
            {
                "node": "/root/Main/Ground",
                "operations": [
                    {"op": "cell.set", "x": 1, "y": 0, "source_id": 0, "atlas": [0, 0]},
                    {"op": "cell.erase", "x": 2, "y": 1},
                ],
                "base_version": version,
            },
        )["data"]
        check("tile mutate reports two changes", mutated["cells_changed"] == 2, str(mutated))
        check("tile mutate reports one set", mutated["cells_set"] == 1, str(mutated))
        check("tile mutate reports one erase", mutated["cells_erased"] == 1, str(mutated))
        check("tile mutate records undo", mutated["undo_recorded"] is True, str(mutated))
        check("tile mutate reports undo sequence", mutated["undo_seq"] > 0, str(mutated))
        changed = engine.tool("tilemap.query", {"node": "/root/Main/Ground"})["data"]
        check("tile mutation adds 1,0", cell2(changed["used_cells"], 1, 0).get("source_id") == 0, str(changed))
        check("tile mutation removes 2,1", cell2(changed["used_cells"], 2, 1) == {}, str(changed))

        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        undone = engine.tool("tilemap.query", {"node": "/root/Main/Ground"})["data"]
        check("tile undo restores 2,1", cell2(undone["used_cells"], 2, 1).get("atlas") == [1, 0], str(undone))
        check("tile undo drops 1,0", cell2(undone["used_cells"], 1, 0) == {}, str(undone))
        engine.tool("editor.undo", {"mode": "redo", "steps": 1, "agent_only": True})
        redone = engine.tool("tilemap.query", {"node": "/root/Main/Ground"})["data"]
        check("tile redo adds 1,0", cell2(redone["used_cells"], 1, 0).get("source_id") == 0, str(redone))
        check("tile redo removes 2,1", cell2(redone["used_cells"], 2, 1) == {}, str(redone))

        filled = engine.tool(
            "tilemap.mutate",
            {
                "node": "/root/Main/Ground",
                "operations": [{"op": "cells.fill", "rect": [4, 4, 3, 2], "source_id": 0, "atlas": [1, 0]}],
            },
        )["data"]
        check("tile fill reports six cells", filled["cells_set"] == 6, str(filled))
        filled_query = engine.tool(
            "tilemap.query",
            {"node": "/root/Main/Ground", "rect": [4, 4, 3, 2]},
        )["data"]
        check("tile fill writes six cells", filled_query["total_used_cells"] == 6, str(filled_query))
        check("tile fill atlas", cell2(filled_query["used_cells"], 5, 5).get("atlas") == [1, 0], str(filled_query))
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        check(
            "tile fill undo removes cells",
            engine.tool("tilemap.query", {"node": "/root/Main/Ground"})["data"]["total_used_cells"] == 2,
        )

        cleared = engine.tool(
            "tilemap.mutate",
            {"node": "/root/Main/Ground", "operations": [{"op": "layer.clear"}]},
        )["data"]
        check("tile clear reports two erased", cleared["cells_erased"] == 2, str(cleared))
        check(
            "tile clear leaves no cells",
            engine.tool("tilemap.query", {"node": "/root/Main/Ground"})["data"]["total_used_cells"] == 0,
        )
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        restored = engine.tool("tilemap.query", {"node": "/root/Main/Ground"})["data"]
        check("tile clear undo restores cells", restored["total_used_cells"] == 2, str(restored))

        erased = engine.tool(
            "tilemap.mutate",
            {
                "node": "/root/Main/Ground",
                "operations": [{"op": "cell.set", "x": 0, "y": 0, "source_id": -1}],
            },
        )["data"]
        check("tile set source -1 erases", erased["cells_erased"] == 1, str(erased))
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})

        bad_source = structured_error(
            engine,
            "tilemap.mutate",
            {
                "node": "/root/Main/Ground",
                "operations": [{"op": "cell.set", "x": 9, "y": 9, "source_id": 99, "atlas": [0, 0]}],
            },
        )
        check("tile mutate rejects unknown source", bad_source.get("code") == "invalid_params", str(bad_source))
        bad_atlas = structured_error(
            engine,
            "tilemap.mutate",
            {
                "node": "/root/Main/Ground",
                "operations": [{"op": "cell.set", "x": 9, "y": 9, "source_id": 0, "atlas": [9, 9]}],
            },
        )
        check("tile mutate rejects unknown atlas", bad_atlas.get("code") == "invalid_params", str(bad_atlas))
        bad_op = structured_error(
            engine,
            "tilemap.mutate",
            {"node": "/root/Main/Ground", "operations": [{"op": "bogus"}]},
        )
        check("tile mutate rejects unknown op", bad_op.get("code") == "invalid_params", str(bad_op))
        current = engine.tool("tilemap.query", {"node": "/root/Main/Ground"})["data"]["scene_version"]
        bad_version = structured_error(
            engine,
            "tilemap.mutate",
            {"node": "/root/Main/Ground", "operations": [], "base_version": current + 1},
        )
        check("tile mutate rejects stale base version", bad_version.get("code") == "conflict", str(bad_version))
        too_many = structured_error(
            engine,
            "tilemap.mutate",
            {
                "node": "/root/Main/Ground",
                "operations": [{"op": "cell.erase", "x": 0, "y": 0}] * 257,
            },
        )
        check("tile mutate caps operation count", too_many.get("code") == "too_large", str(too_many))
        too_large = structured_error(
            engine,
            "tilemap.mutate",
            {
                "node": "/root/Main/Ground",
                "operations": [{"op": "cells.fill", "rect": [0, 0, 4097, 1], "source_id": 0, "atlas": [0, 0]}],
            },
        )
        check("tile mutate caps fill area", too_large.get("code") == "too_large", str(too_large))
        huge_rect = structured_error(
            engine,
            "tilemap.mutate",
            {
                "node": "/root/Main/Ground",
                "operations": [{"op": "cells.fill", "rect": [2147483000, 0, 2, 1], "source_id": 0, "atlas": [0, 0]}],
            },
        )
        check(
            "tile mutate rejects overflowing fill coords",
            huge_rect.get("code") == "invalid_params" and "coordinate range" in huge_rect.get("message", ""),
            str(huge_rect),
        )

        engine.tool(
            "tilemap.mutate",
            {
                "node": "/root/Main/Ground",
                "operations": [{"op": "cell.set", "x": 5, "y": 5, "source_id": 0, "atlas": [0, 0]}],
            },
        )
        engine.tool(
            "gridmap.mutate",
            {
                "node": "/root/Main/Blocks",
                "operations": [{"op": "cell.set", "x": 5, "y": 0, "z": 5, "item": 1, "orientation": 0}],
            },
        )

        grid_query = engine.tool("gridmap.query", {"node": "/root/Main/Blocks"})["data"]
        check("grid query class", grid_query["class"] == "GridMap", str(grid_query))
        check("grid query logical node", grid_query["node"] == "/root/Main/Blocks", str(grid_query))
        check("grid query cell size", grid_query["cell_size"] == [1.0, 1.0, 1.0], str(grid_query))
        check("grid query octant size", grid_query["octant_size"] == 8, str(grid_query))
        check("grid query used cells", grid_query["total_used_cells"] == 3, str(grid_query))
        check("grid cell item 0", cell3(grid_query["used_cells"], 0, 0, 0).get("item") == 0, str(grid_query))
        check("grid cell item 1", cell3(grid_query["used_cells"], 1, 0, 0).get("item") == 1, str(grid_query))
        check("grid cell 5,0,5", cell3(grid_query["used_cells"], 5, 0, 5).get("item") == 1, str(grid_query))
        library = grid_query["mesh_library"]
        check("grid library has two items", library["item_count"] == 2, str(library))
        check("grid library names", [item["name"] for item in library["items"]] == ["box", "sphere"], str(library))

        grid_filtered = engine.tool(
            "gridmap.query",
            {"node": "/root/Main/Blocks", "item": 1},
        )["data"]
        check("grid item filter", grid_filtered["total_used_cells"] == 2, str(grid_filtered))
        grid_bounded = engine.tool(
            "gridmap.query",
            {"node": "/root/Main/Blocks", "min": [0, 0, 0], "max": [1, 0, 0]},
        )["data"]
        check("grid bounds filter", grid_bounded["total_used_cells"] == 2, str(grid_bounded))
        grid_limited = engine.tool(
            "gridmap.query",
            {"node": "/root/Main/Blocks", "limit": 1},
        )
        check("grid limit truncates", grid_limited["data"]["used_cell_count"] == 1, str(grid_limited))
        check("grid limit flags truncation", grid_limited["data"]["truncated"] is True, str(grid_limited))
        no_library = engine.tool(
            "gridmap.query",
            {"node": "/root/Main/Blocks", "include_library": False},
        )["data"]
        check("grid query can omit library", "mesh_library" not in no_library, str(no_library))
        grid_wrong = structured_error(engine, "gridmap.query", {"node": "/root/Main/Ground"})
        check("grid query rejects tilemap", grid_wrong.get("code") == "invalid_params", str(grid_wrong))
        one_bound = structured_error(
            engine,
            "gridmap.query",
            {"node": "/root/Main/Blocks", "min": [0, 0, 0]},
        )
        check("grid bounds require both ends", one_bound.get("code") == "invalid_params", str(one_bound))

        grid_dry = engine.tool(
            "gridmap.mutate",
            {
                "node": "/root/Main/Blocks",
                "operations": [{"op": "cell.set", "x": 0, "y": 1, "z": 0, "item": 1, "orientation": 4}],
            },
            dry_run=True,
        )["data"]
        check("grid dry run reports one set", grid_dry["cells_set"] == 1, str(grid_dry))
        check("grid dry run records no undo", grid_dry["undo_recorded"] is False, str(grid_dry))
        check(
            "grid dry run leaves cells",
            engine.tool("gridmap.query", {"node": "/root/Main/Blocks"})["data"]["total_used_cells"] == 3,
        )

        grid_mutated = engine.tool(
            "gridmap.mutate",
            {
                "node": "/root/Main/Blocks",
                "operations": [
                    {"op": "cell.set", "x": 0, "y": 1, "z": 0, "item": 1, "orientation": 4},
                    {"op": "cell.erase", "x": 1, "y": 0, "z": 0},
                ],
            },
        )["data"]
        check("grid mutate reports two changes", grid_mutated["cells_changed"] == 2, str(grid_mutated))
        check("grid mutate records undo", grid_mutated["undo_recorded"] is True, str(grid_mutated))
        grid_changed = engine.tool("gridmap.query", {"node": "/root/Main/Blocks"})["data"]
        check("grid mutation adds cell", cell3(grid_changed["used_cells"], 0, 1, 0).get("orientation") == 4, str(grid_changed))
        check("grid mutation removes cell", cell3(grid_changed["used_cells"], 1, 0, 0) == {}, str(grid_changed))
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        grid_undone = engine.tool("gridmap.query", {"node": "/root/Main/Blocks"})["data"]
        check("grid undo restores item", cell3(grid_undone["used_cells"], 1, 0, 0).get("item") == 1, str(grid_undone))
        check("grid undo drops new cell", cell3(grid_undone["used_cells"], 0, 1, 0) == {}, str(grid_undone))
        engine.tool("editor.undo", {"mode": "redo", "steps": 1, "agent_only": True})
        grid_redone = engine.tool("gridmap.query", {"node": "/root/Main/Blocks"})["data"]
        check("grid redo restores new cell", cell3(grid_redone["used_cells"], 0, 1, 0).get("item") == 1, str(grid_redone))
        check("grid redo removes old cell", cell3(grid_redone["used_cells"], 1, 0, 0) == {}, str(grid_redone))

        grid_filled = engine.tool(
            "gridmap.mutate",
            {
                "node": "/root/Main/Blocks",
                "operations": [{"op": "cells.fill", "min": [2, 0, 0], "max": [3, 0, 0], "item": 0, "orientation": 0}],
            },
        )["data"]
        check("grid fill reports two cells", grid_filled["cells_set"] == 2, str(grid_filled))
        grid_filled_query = engine.tool("gridmap.query", {"node": "/root/Main/Blocks"})["data"]
        check("grid fill writes two cells", cell3(grid_filled_query["used_cells"], 2, 0, 0).get("item") == 0, str(grid_filled_query))
        check("grid fill writes second cell", cell3(grid_filled_query["used_cells"], 3, 0, 0).get("item") == 0, str(grid_filled_query))
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        check(
            "grid fill undo removes cells",
            engine.tool("gridmap.query", {"node": "/root/Main/Blocks"})["data"]["total_used_cells"] == 3,
        )

        grid_cleared = engine.tool(
            "gridmap.mutate",
            {"node": "/root/Main/Blocks", "operations": [{"op": "cells.clear"}]},
        )["data"]
        check("grid clear reports three erased", grid_cleared["cells_erased"] == 3, str(grid_cleared))
        check(
            "grid clear leaves no cells",
            engine.tool("gridmap.query", {"node": "/root/Main/Blocks"})["data"]["total_used_cells"] == 0,
        )
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        check(
            "grid clear undo restores cells",
            engine.tool("gridmap.query", {"node": "/root/Main/Blocks"})["data"]["total_used_cells"] == 3,
        )

        grid_erase = engine.tool(
            "gridmap.mutate",
            {
                "node": "/root/Main/Blocks",
                "operations": [{"op": "cell.set", "x": 0, "y": 0, "z": 0, "item": -1}],
            },
        )["data"]
        check("grid item -1 erases", grid_erase["cells_erased"] == 1, str(grid_erase))
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})

        bad_orientation = structured_error(
            engine,
            "gridmap.mutate",
            {"node": "/root/Main/Blocks", "operations": [{"op": "cell.set", "x": 9, "y": 9, "z": 9, "item": 0, "orientation": 24}]},
        )
        check("grid mutate rejects orientation", bad_orientation.get("code") == "invalid_params", str(bad_orientation))
        bad_item = structured_error(
            engine,
            "gridmap.mutate",
            {"node": "/root/Main/Blocks", "operations": [{"op": "cell.set", "x": 9, "y": 9, "z": 9, "item": 99}]},
        )
        check("grid mutate rejects unknown item", bad_item.get("code") == "invalid_params", str(bad_item))
        grid_bad_version = structured_error(
            engine,
            "gridmap.mutate",
            {"node": "/root/Main/Blocks", "operations": [], "base_version": 999999},
        )
        check("grid mutate rejects stale base version", grid_bad_version.get("code") == "conflict", str(grid_bad_version))
        grid_too_large = structured_error(
            engine,
            "gridmap.mutate",
            {
                "node": "/root/Main/Blocks",
                "operations": [{"op": "cells.fill", "min": [0, 0, 0], "max": [16, 16, 16], "item": 0}],
            },
        )
        check("grid mutate caps fill volume", grid_too_large.get("code") == "too_large", str(grid_too_large))
        grid_huge_fill = structured_error(
            engine,
            "gridmap.mutate",
            {
                "node": "/root/Main/Blocks",
                "operations": [{"op": "cells.fill", "min": [1000001, 0, 0], "max": [1000001, 0, 0], "item": 0}],
            },
        )
        check(
            "grid mutate rejects out-of-range fill bounds",
            grid_huge_fill.get("code") == "invalid_params" and "coordinate range" in grid_huge_fill.get("message", ""),
            str(grid_huge_fill),
        )

        engine.tool(
            "scene.save",
            {"path": "res://g15_saved.tscn", "overwrite": False},
            confirm=True,
        )
        engine.tool("scene.open", {"path": "res://g15_saved.tscn"})
        saved_tiles = engine.tool("tilemap.query", {"node": "/root/Main/Ground"})["data"]
        check("saved scene keeps tile count", saved_tiles["total_used_cells"] == 3, str(saved_tiles))
        check("saved scene keeps tile 5,5", cell2(saved_tiles["used_cells"], 5, 5).get("source_id") == 0, str(saved_tiles))
        saved_grid = engine.tool("gridmap.query", {"node": "/root/Main/Blocks"})["data"]
        check("saved scene keeps grid count", saved_grid["total_used_cells"] == 3, str(saved_grid))
        check("saved scene keeps grid 5,0,5", cell3(saved_grid["used_cells"], 5, 0, 5).get("item") == 1, str(saved_grid))

        engine.tool("scene.open", {"path": "res://g15_legacy.tscn"})
        legacy = engine.tool("tilemap.query", {"node": "/root/Main/Legacy"})["data"]
        check("legacy TileMap class", legacy["class"] == "TileMap", str(legacy))
        check("legacy layer count", legacy["layers_count"] == 1, str(legacy))
        check("legacy layer name", legacy["layer_name"] == "Layer0", str(legacy))
        check("legacy cell", cell2(legacy["used_cells"], 1, 1).get("atlas") == [1, 0], str(legacy))
        legacy_bad_layer = structured_error(engine, "tilemap.query", {"node": "/root/Main/Legacy", "layer": 1})
        check("legacy layer out of range", legacy_bad_layer.get("code") == "invalid_params", str(legacy_bad_layer))
        legacy_mutated = engine.tool(
            "tilemap.mutate",
            {
                "node": "/root/Main/Legacy",
                "operations": [{"op": "cell.set", "layer": 0, "x": 3, "y": 3, "source_id": 0, "atlas": [0, 0]}],
            },
        )["data"]
        check("legacy mutation records undo", legacy_mutated["undo_recorded"] is True, str(legacy_mutated))
        check(
            "legacy mutation adds cell",
            cell2(engine.tool("tilemap.query", {"node": "/root/Main/Legacy"})["data"]["used_cells"], 3, 3).get("source_id") == 0,
        )
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        check(
            "legacy undo removes cell",
            cell2(engine.tool("tilemap.query", {"node": "/root/Main/Legacy"})["data"]["used_cells"], 3, 3) == {},
        )
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G15 tilemap/gridmap: {passed} passed, {failed} failed")
raise SystemExit(1 if failed else 0)
