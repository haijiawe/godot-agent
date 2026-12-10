"""G33 GridMap deterministic random fill.

Keeps the G15 fixture untouched and exercises only the new
`gridmap.mutate cells.random_fill` operation: seeded layout, item pool,
orientation, probability, random erase, dry-run and undo.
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


def grid(engine: V2Engine) -> dict:
    return engine.tool("gridmap.query", {"node": "/root/Main/Blocks", "limit": 4096})["data"]


def coords(data: dict) -> list[tuple[int, int, int, int, int]]:
    return sorted((cell["x"], cell["y"], cell["z"], cell["item"], cell["orientation"]) for cell in data["used_cells"])


root = Path(tempfile.mkdtemp(prefix="g33-gridmap-random-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g15-project", project)
    with V2Engine(exe=args.exe, project=project, token="g33") as engine:
        names = {tool["name"] for tool in engine.call("tools/list", {})["result"]["tools"]}
        check("tool count is at least 59", len(names) >= 59, len(names))
        engine.tool("scene.open", {"path": "res://g15_scene.tscn"})
        check("fixture starts with two grid cells", grid(engine)["total_used_cells"] == 2, str(grid(engine)))

        engine.tool("gridmap.mutate", {"node": "/root/Main/Blocks", "operations": [{"op": "cells.clear"}]})
        check("grid starts empty", grid(engine)["total_used_cells"] == 0, str(grid(engine)))

        first = engine.tool(
            "gridmap.mutate",
            {
                "node": "/root/Main/Blocks",
                "operations": [{
                    "op": "cells.random_fill",
                    "min": [0, 0, 0],
                    "max": [3, 0, 3],
                    "items": [{"item": 0, "orientation": 0}, {"item": 1, "orientation": 4}],
                    "probability": 1.0,
                    "seed": 7,
                }],
            },
        )["data"]
        check("random fill sets all sixteen cells", first["cells_set"] == 16, str(first))
        check("random fill skips none at probability one", first["cells_skipped"] == 0, str(first))
        check("random fill reports one undo", first["undo_recorded"] is True, str(first))
        first_layout = coords(grid(engine))
        check("random fill writes sixteen cells", len(first_layout) == 16, str(first_layout))
        check("random fill only uses pool items", all(item in (0, 1) for _, _, _, item, _ in first_layout), str(first_layout))
        check("item zero keeps orientation zero", all(ori == 0 for _, _, _, item, ori in first_layout if item == 0), str(first_layout))
        check("item one keeps orientation four", all(ori == 4 for _, _, _, item, ori in first_layout if item == 1), str(first_layout))

        engine.tool("gridmap.mutate", {"node": "/root/Main/Blocks", "operations": [{"op": "cells.clear"}]})
        second = engine.tool(
            "gridmap.mutate",
            {
                "node": "/root/Main/Blocks",
                "operations": [{
                    "op": "cells.random_fill",
                    "min": [0, 0, 0],
                    "max": [3, 0, 3],
                    "items": [{"item": 0, "orientation": 0}, {"item": 1, "orientation": 4}],
                    "probability": 1.0,
                    "seed": 7,
                }],
            },
        )["data"]
        check("same seed sets same count", second["cells_set"] == 16, str(second))
        check("same seed produces same layout", coords(grid(engine)) == first_layout, str(coords(grid(engine))))

        dry_before = coords(grid(engine))
        dry = engine.tool(
            "gridmap.mutate",
            {
                "node": "/root/Main/Blocks",
                "operations": [{
                    "op": "cells.random_fill",
                    "min": [8, 0, 8],
                    "max": [9, 0, 9],
                    "items": [{"item": 0}],
                    "seed": 1,
                }],
            },
            dry_run=True,
        )["data"]
        check("dry run reports would set four", dry["cells_set"] == 4, str(dry))
        check("dry run records no undo", dry["undo_recorded"] is False, str(dry))
        check("dry run leaves grid unchanged", coords(grid(engine)) == dry_before, str(grid(engine)))

        zero_probability = engine.tool(
            "gridmap.mutate",
            {
                "node": "/root/Main/Blocks",
                "operations": [{
                    "op": "cells.random_fill",
                    "min": [12, 0, 12],
                    "max": [13, 0, 13],
                    "items": [{"item": 0}],
                    "probability": 0.0,
                    "seed": 1,
                }],
            },
        )["data"]
        check("zero probability changes nothing", zero_probability["changed"] is False, str(zero_probability))
        check("zero probability counts skipped", zero_probability["cells_skipped"] == 4, str(zero_probability))

        engine.tool("gridmap.mutate", {"node": "/root/Main/Blocks", "operations": [{"op": "cells.clear"}]})
        engine.tool(
            "gridmap.mutate",
            {
                "node": "/root/Main/Blocks",
                "operations": [{"op": "cells.fill", "min": [0, 0, 0], "max": [7, 0, 7], "item": 0}],
            },
        )
        check("erase fixture has sixty four cells", grid(engine)["total_used_cells"] == 64, str(grid(engine)))
        erased = engine.tool(
            "gridmap.mutate",
            {
                "node": "/root/Main/Blocks",
                "operations": [{
                    "op": "cells.random_fill",
                    "min": [0, 0, 0],
                    "max": [7, 0, 7],
                    "items": [{"item": -1}],
                    "probability": 1.0,
                    "seed": 3,
                }],
            },
        )["data"]
        check("random erase reports sixty four", erased["cells_erased"] == 64, str(erased))
        check("random erase leaves no cells", grid(engine)["total_used_cells"] == 0, str(grid(engine)))
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        check("random erase undo restores cells", grid(engine)["total_used_cells"] == 64, str(grid(engine)))
        engine.tool("editor.undo", {"mode": "redo", "steps": 1, "agent_only": True})
        check("random erase redo clears cells", grid(engine)["total_used_cells"] == 0, str(grid(engine)))
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})

        engine.tool("gridmap.mutate", {"node": "/root/Main/Blocks", "operations": [{"op": "cells.clear"}]})
        before_bad = grid(engine)["total_used_cells"]
        bad_item = structured_error(
            engine,
            "gridmap.mutate",
            {
                "node": "/root/Main/Blocks",
                "operations": [{"op": "cells.random_fill", "min": [0, 0, 0], "max": [1, 0, 1], "items": [{"item": 99}]}],
            },
        )
        check("unknown item is rejected", bad_item.get("code") == "invalid_params", str(bad_item))
        check("rejected item leaves grid empty", grid(engine)["total_used_cells"] == before_bad, str(grid(engine)))

        bad_orientation = structured_error(
            engine,
            "gridmap.mutate",
            {
                "node": "/root/Main/Blocks",
                "operations": [{"op": "cells.random_fill", "min": [0, 0, 0], "max": [1, 0, 1], "items": [{"item": 0, "orientation": 24}]}],
            },
        )
        check("bad orientation is rejected", bad_orientation.get("code") == "invalid_params", str(bad_orientation))
        bad_bounds = structured_error(
            engine,
            "gridmap.mutate",
            {
                "node": "/root/Main/Blocks",
                "operations": [{"op": "cells.random_fill", "min": [2, 0, 0], "max": [1, 0, 1], "items": [{"item": 0}]}],
            },
        )
        check("inverted bounds are rejected", bad_bounds.get("code") == "invalid_params", str(bad_bounds))
        too_large = structured_error(
            engine,
            "gridmap.mutate",
            {
                "node": "/root/Main/Blocks",
                "operations": [{"op": "cells.random_fill", "min": [0, 0, 0], "max": [16, 16, 16], "items": [{"item": 0}]}],
            },
        )
        check("oversized volume is too_large", too_large.get("code") == "too_large", str(too_large))
        bad_probability = structured_error(
            engine,
            "gridmap.mutate",
            {
                "node": "/root/Main/Blocks",
                "operations": [{"op": "cells.random_fill", "min": [0, 0, 0], "max": [1, 0, 1], "items": [{"item": 0}], "probability": 1.5}],
            },
        )
        check("bad probability is rejected", bad_probability.get("code") == "invalid_params", str(bad_probability))
        bad_seed = structured_error(
            engine,
            "gridmap.mutate",
            {
                "node": "/root/Main/Blocks",
                "operations": [{"op": "cells.random_fill", "min": [0, 0, 0], "max": [1, 0, 1], "items": [{"item": 0}], "seed": -1}],
            },
        )
        check("negative seed is rejected", bad_seed.get("code") == "invalid_params", str(bad_seed))
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G33_RESULT passed={passed} failed={failed}")
sys.exit(0 if failed == 0 else 1)
