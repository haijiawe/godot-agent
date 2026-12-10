"""G31 TileMap deterministic random fill.

The fixture has a 2x1 ground layer. The test clears it, fills a rectangle from
a two-tile pool with a fixed seed, checks determinism and every resulting cell,
checks probability 0, erase tiles, undo, and the validation boundary.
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


def call(engine: V2Engine, operations: list[dict], *, dry_run: bool = False) -> dict:
    reply = engine.call(
        "tools/call",
        {"name": "tilemap.mutate", "arguments": {"node": "/root/Main/Ground", "operations": operations}, "dry_run": dry_run},
    )
    if "error" in reply:
        return {"code": "rpc_error", "message": str(reply["error"]), "data": {}}
    return reply.get("result", {}).get("structuredContent", {})


def mutate(engine: V2Engine, operations: list[dict], *, dry_run: bool = False) -> dict:
    result = call(engine, operations, dry_run=dry_run)
    if result.get("code") != "ok":
        raise RuntimeError(f"tilemap.mutate: {result.get('code')}: {result.get('message')} {result.get('data')}")
    return result.get("data", {})


def query(engine: V2Engine) -> dict:
    return engine.tool("tilemap.query", {"node": "/root/Main/Ground"})["data"]


def cells(engine: V2Engine) -> list[tuple[int, int, int, int, int]]:
    return sorted(
        (int(cell["x"]), int(cell["y"]), int(cell["source_id"]), int(cell["atlas"][0]), int(cell["atlas"][1]))
        for cell in query(engine).get("used_cells", [])
    )


TILES = [
    {"source_id": 0, "atlas": [0, 0]},
    {"source_id": 0, "atlas": [1, 0]},
]


def random_fill(*, seed: int = 123, probability: float = 1.0, tiles: list[dict] | None = None) -> dict:
    return {
        "op": "cells.random_fill",
        "rect": [0, 0, 8, 8],
        "tiles": TILES if tiles is None else tiles,
        "seed": seed,
        "probability": probability,
    }


root = Path(tempfile.mkdtemp(prefix="g31-tilemap-random-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g15-project", project)
    with V2Engine(exe=args.exe, project=project, token="g31") as engine:
        names = {tool["name"] for tool in engine.call("tools/list", {})["result"]["tools"]}
        check("tool count stays at least 59", len(names) >= 59, len(names))
        opened = engine.tool("scene.open", {"path": "res://g15_scene.tscn"})
        check("scene opens", str(opened.get("data", {}).get("path", "")).endswith("g15_scene.tscn"), str(opened))
        check("initial layer has two cells", query(engine).get("total_used_cells") == 2, str(query(engine)))

        mutate(engine, [{"op": "layer.clear"}])
        check("layer clear removes initial cells", query(engine).get("total_used_cells") == 0, str(query(engine)))

        dry = mutate(engine, [random_fill(probability=0.5)], dry_run=True)
        check("random fill dry run reports changed", dry.get("changed") is True, str(dry))
        check("random fill dry run keeps live empty", query(engine).get("total_used_cells") == 0, str(query(engine)))

        applied = mutate(engine, [random_fill(probability=0.5)])
        check("random fill applies", applied.get("changed") is True, str(applied))
        total = query(engine).get("total_used_cells")
        check("random fill count matches total", applied.get("cells_changed") == total, str(applied))
        check("random fill skipped count matches area", applied.get("cells_skipped") == 64 - total, str(applied))
        check("random fill stays inside rect", all(0 <= x < 8 and 0 <= y < 8 for x, y, *_ in cells(engine)), str(cells(engine)))
        check("random fill only uses source 0", all(source == 0 for _, _, source, _, _ in cells(engine)), str(cells(engine)))
        check("random fill only uses pool atlas", all((ax, ay) in {(0, 0), (1, 0)} for _, _, _, ax, ay in cells(engine)), str(cells(engine)))

        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        check("undo random fill restores empty layer", query(engine).get("total_used_cells") == 0, str(query(engine)))
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        check("undo layer clear restores two cells", query(engine).get("total_used_cells") == 2, str(query(engine)))
        engine.tool("editor.undo", {"mode": "redo", "steps": 1, "agent_only": True})
        check("redo layer clear is empty", query(engine).get("total_used_cells") == 0, str(query(engine)))

        mutate(engine, [random_fill(seed=123, probability=1.0)])
        first = cells(engine)
        check("deterministic fill uses whole rect", len(first) == 64, str(len(first)))
        mutate(engine, [{"op": "layer.clear"}, random_fill(seed=123, probability=1.0)])
        second = cells(engine)
        check("same seed produces identical cells", first == second, f"{first[:4]} vs {second[:4]}")
        mutate(engine, [{"op": "layer.clear"}, random_fill(seed=999, probability=1.0)])
        third = cells(engine)
        check("different seed changes layout", first != third, f"{first[:4]} vs {third[:4]}")

        mutate(engine, [{"op": "layer.clear"}])
        empty = mutate(engine, [random_fill(seed=1, probability=0.0)])
        check("probability zero changes nothing", empty.get("changed") is False, str(empty))
        check("probability zero fills no cells", query(engine).get("total_used_cells") == 0, str(query(engine)))
        check("probability zero reports skips", empty.get("cells_skipped") == 64, str(empty))

        mutate(engine, [random_fill(seed=7, probability=1.0, tiles=[{"source_id": 0, "atlas": [0, 0]}])])
        check("fill before erase has 64 cells", query(engine).get("total_used_cells") == 64, str(query(engine)))
        erase = mutate(engine, [random_fill(seed=7, probability=1.0, tiles=[{"source_id": -1}])])
        check("erase tile applies", erase.get("changed") is True, str(erase))
        check("erase tile reports erased cells", erase.get("cells_erased") == 64, str(erase))
        check("erase tile leaves layer empty", query(engine).get("total_used_cells") == 0, str(query(engine)))

        for label, operation in [
            ("missing tiles", {"op": "cells.random_fill", "rect": [0, 0, 2, 2]}),
            ("empty tiles", random_fill(tiles=[])),
            ("bad probability", random_fill(probability=1.5)),
            ("negative probability", random_fill(probability=-0.1)),
            ("negative seed", random_fill(seed=-1)),
            ("oversized rect", {"op": "cells.random_fill", "rect": [0, 0, 65, 65], "tiles": TILES}),
            ("non-object tile", random_fill(tiles=[3])),
            ("missing atlas", random_fill(tiles=[{"source_id": 0}])),
            ("unknown source", random_fill(tiles=[{"source_id": 99, "atlas": [0, 0]}])),
        ]:
            result = call(engine, [operation])
            check(f"{label} is rejected", result.get("code") in {"invalid_params", "not_found", "too_large"}, str(result))
        check("rejections leave layer empty", query(engine).get("total_used_cells") == 0, str(query(engine)))
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G31_RESULT passed={passed} failed={failed}")
sys.exit(0 if failed == 0 else 1)
