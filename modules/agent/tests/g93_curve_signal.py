#!/usr/bin/env python3
"""G93: curve.mutate (Curve/Curve2D/Curve3D) and scene.signal emission."""

from __future__ import annotations

import argparse
import shutil
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402


def raw(engine: V2Engine, name: str, args: dict, *, dry_run: bool = False, confirm: bool = False) -> dict:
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
    parser.add_argument("--windowed", action="store_true")
    args = parser.parse_args()

    root = Path(tempfile.mkdtemp(prefix="g93-curve-signal-"))
    project = root / "project"
    failures: list[str] = []
    checks = 0

    def check(name: str, condition: bool, detail: object = "") -> None:
        nonlocal checks
        checks += 1
        if not condition:
            failures.append(f"{name}: {detail}")

    try:
        shutil.copytree(REPO / "tests" / "fixtures" / "g93-project", project,
                        ignore=shutil.ignore_patterns(".godot", "*.uid"))

        with V2Engine(exe=args.exe, project=project, token="g93cs",
                      headless=not args.windowed) as engine:
            print(f"EDITOR_LOG={engine.log_path}")
            tools = engine.call("tools/list", {})["result"]["tools"]
            check("tool surface is shaped", len(tools) > 0
                  and len({item["name"] for item in tools}) == len(tools)
                  and all("." in item["name"] for item in tools), len(tools))
            check("curve.mutate is visible", any(item["name"] == "curve.mutate" for item in tools))
            check("scene.signal is visible", any(item["name"] == "scene.signal" for item in tools))

            # --- scene.signal: connect a script method, emit, and read the counter.
            engine.tool("scene.open", {"path": "res://main.tscn"})
            engine.tool("scene.mutate", {
                "operations": [{
                    "op": "connect", "node": "/root/Main", "signal": "ping",
                    "target": "/root/Main", "method": "on_ping",
                }],
            })

            def hits() -> object:
                nodes = engine.tool("scene.query", {
                    "root": "/root/Main", "depth": 1, "include_properties": True,
                })["data"]["nodes"]
                return nodes[0].get("properties", {}).get("hits")

            check("fixture starts with zero hits", hits() == 0, hits())
            unconfirmed = raw(engine, "scene.signal", {
                "node": "/root/Main", "signal": "ping", "args": [7],
            })
            check("signal emission needs confirmation",
                  unconfirmed.get("code") == "confirmation_required", unconfirmed)
            dry = raw(engine, "scene.signal", {
                "node": "/root/Main", "signal": "ping", "args": [7],
            }, dry_run=True)
            check("signal dry run predicts emission",
                  dry.get("ok") is True and dry["data"].get("would_emit") is True, dry)
            check("signal dry run does not call the method", hits() == 0, hits())
            emitted = raw(engine, "scene.signal", {
                "node": "/root/Main", "signal": "ping", "args": [7],
            }, confirm=True)
            check("signal emits and reports applied",
                  emitted.get("ok") is True and emitted["data"].get("emitted") is True, emitted)
            check("signal argument count is reported", emitted["data"].get("args_count") == 1, emitted)
            check("signal calls the connected method", hits() == 1, hits())
            bad_arity = raw(engine, "scene.signal", {
                "node": "/root/Main", "signal": "ping", "args": [],
            }, confirm=True)
            check("signal rejects wrong arity", bad_arity.get("code") == "invalid_params", bad_arity)
            missing_signal = raw(engine, "scene.signal", {
                "node": "/root/Main", "signal": "missing", "args": [1],
            }, confirm=True)
            check("signal rejects unknown signal", missing_signal.get("code") == "invalid_params", missing_signal)
            missing_node = raw(engine, "scene.signal", {
                "node": "/root/Main/Missing", "signal": "ping", "args": [1],
            }, confirm=True)
            check("signal rejects unknown node", missing_node.get("code") == "invalid_params", missing_node)

            # --- Curve3D: create, replace points, edit, sample, save, reload.
            dry_create = raw(engine, "curve.mutate", {"action": "create", "curve_type": "curve3d"}, dry_run=True)
            check("curve create dry run",
                  dry_create.get("ok") is True and dry_create["data"].get("would_create") is True
                  and dry_create["data"].get("type") == "Curve3D", dry_create)
            created = engine.tool("curve.mutate", {"action": "create", "curve_type": "curve3d"})
            curve3d = int(created["data"]["handle"])
            check("curve create returns a handle", curve3d > 0, created)
            check("new curve is empty", created["data"].get("point_count") == 0, created)

            points3d = [
                {"position": [0, 0, 0], "in": [0, 0, 0], "out": [0, 0, 0]},
                {"position": [1, 2, 0], "in": [-0.5, 0, 0], "out": [0.5, 0, 0], "tilt": 15},
                {"position": [2, 0, 1], "in": [0, -1, 0], "out": [0, 1, 0]},
            ]
            set_points = engine.tool("curve.mutate", {
                "action": "points_set", "handle": curve3d, "points": points3d,
            })["data"]
            check("curve3d points_set count", set_points.get("point_count") == 3, set_points)
            check("curve3d points_set preview", len(set_points.get("points", [])) == 3, set_points)

            got = engine.tool("curve.mutate", {
                "action": "get", "handle": curve3d, "include_points": True, "point_limit": 8,
            })["data"]
            check("curve3d get reports type", got.get("type") == "Curve3D", got)
            check("curve3d get reads middle point",
                  got["points"][1]["position"] == [1.0, 2.0, 0.0], got["points"][1])
            check("curve3d get reads tilt", got["points"][1].get("tilt") == 15.0, got["points"][1])

            added = engine.tool("curve.mutate", {
                "action": "point_add", "handle": curve3d, "index": 1,
                "point": {"position": [0.5, 1, 0], "in": [0, 0, 0], "out": [0, 0, 0]},
            })["data"]
            check("curve3d point_add inserts", added.get("point_count") == 4 and added.get("index") == 1, added)
            check("curve3d inserted point reads back",
                  added["point"]["position"] == [0.5, 1.0, 0.0], added)

            updated = engine.tool("curve.mutate", {
                "action": "point_set", "handle": curve3d, "index": 1,
                "point": {"position": [0.75, 1.5, 0.25], "in": [0, 0, 0], "out": [0, 0, 0], "tilt": 3},
            })["data"]
            check("curve3d point_set updates position",
                  updated["point"]["position"] == [0.75, 1.5, 0.25], updated)
            check("curve3d point_set updates tilt", updated["point"]["tilt"] == 3.0, updated)

            removed = engine.tool("curve.mutate", {
                "action": "point_remove", "handle": curve3d, "index": 0,
            })["data"]
            check("curve3d point_remove", removed.get("point_count") == 3, removed)

            changed = engine.tool("curve.mutate", {
                "action": "set", "handle": curve3d, "bake_interval": 0.25,
                "closed": True, "up_vector_enabled": False,
            })["data"]
            check("curve3d set reports before/after",
                  changed["before"].get("closed") is False and changed["after"].get("closed") is True, changed)
            sampled = engine.tool("curve.mutate", {
                "action": "sample", "handle": curve3d, "offsets": [0, 0.5],
            })["data"]
            check("curve3d sample returns two points", len(sampled.get("values", [])) == 2, sampled)
            check("curve3d sample uses baked distance",
                  sampled.get("baked") is True and sampled.get("sample_kind") == "point3", sampled)
            check("curve3d baked length is positive", sampled.get("baked_length", 0) > 0, sampled)

            save_args = {
                "action": "save", "handle": curve3d, "path": "res://curve3d.tres",
            }
            dry_save = raw(engine, "curve.mutate", save_args, dry_run=True)
            check("curve save dry run", dry_save.get("ok") is True and dry_save["data"].get("would_save") is True, dry_save)
            unconfirmed_save = raw(engine, "curve.mutate", save_args)
            check("curve save needs confirmation",
                  unconfirmed_save.get("code") == "confirmation_required", unconfirmed_save)
            saved = raw(engine, "curve.mutate", save_args, confirm=True)
            check("curve save writes a file",
                  saved.get("ok") is True and saved["data"].get("saved") is True
                  and saved["data"].get("bytes", 0) > 0, saved)
            check("curve save path is logical", saved["data"].get("path") == "res://curve3d.tres", saved)

            loaded = engine.tool("curve.mutate", {"action": "load", "path": "res://curve3d.tres"})
            loaded_handle = int(loaded["data"]["handle"])
            check("curve load returns a handle", loaded_handle > 0, loaded)
            loaded_get = engine.tool("curve.mutate", {
                "action": "get", "handle": loaded_handle, "include_points": True,
            })["data"]
            check("curve load preserves points", loaded_get.get("point_count") == 3, loaded_get)
            check("curve load preserves closed flag", loaded_get.get("closed") is True, loaded_get)

            clear_args = {"action": "clear", "handle": loaded_handle}
            dry_clear = raw(engine, "curve.mutate", clear_args, dry_run=True)
            check("curve clear dry run", dry_clear.get("ok") is True and dry_clear["data"].get("would_clear") is True, dry_clear)
            unconfirmed_clear = raw(engine, "curve.mutate", clear_args)
            check("curve clear needs confirmation",
                  unconfirmed_clear.get("code") == "confirmation_required", unconfirmed_clear)
            cleared = raw(engine, "curve.mutate", clear_args, confirm=True)
            check("curve clear empties points", cleared.get("ok") is True and cleared["data"].get("point_count") == 0, cleared)

            # --- Curve (1D) and Curve2D coverage.
            curve1d = int(engine.tool("curve.mutate", {"action": "create", "curve_type": "curve"})["data"]["handle"])
            one_d = engine.tool("curve.mutate", {
                "action": "points_set", "handle": curve1d, "points": [
                    {"time": 0, "value": 0},
                    {"time": 0.5, "value": 1, "left_mode": "linear", "right_mode": "linear"},
                    {"time": 1, "value": 0, "left_tangent": -1, "right_tangent": -1},
                ],
            })["data"]
            check("curve 1d points_set", one_d.get("point_count") == 3, one_d)
            one_d_get = engine.tool("curve.mutate", {
                "action": "get", "handle": curve1d, "include_points": True,
            })["data"]
            check("curve 1d reports type", one_d_get.get("type") == "Curve", one_d_get)
            check("curve 1d point value reads back", one_d_get["points"][1]["value"] == 1.0, one_d_get["points"][1])
            check("curve 1d tangent mode reads back",
                  one_d_get["points"][1]["left_mode"] == "linear", one_d_get["points"][1])
            one_d_sample = engine.tool("curve.mutate", {
                "action": "sample", "handle": curve1d, "offsets": [0, 0.5, 1],
            })["data"]
            check("curve 1d sample returns three values", len(one_d_sample.get("values", [])) == 3, one_d_sample)
            check("curve 1d sample endpoints", one_d_sample["values"][0] == 0.0
                  and one_d_sample["values"][2] == 0.0, one_d_sample)
            one_d_set = engine.tool("curve.mutate", {
                "action": "set", "handle": curve1d, "bake_resolution": 128,
                "min_value": -2, "max_value": 2,
            })["data"]
            check("curve 1d set bake resolution",
                  one_d_set["after"].get("bake_resolution") == 128, one_d_set)

            curve2d = int(engine.tool("curve.mutate", {"action": "create", "curve_type": "curve2d"})["data"]["handle"])
            two_d = engine.tool("curve.mutate", {
                "action": "points_set", "handle": curve2d, "points": [
                    {"position": [0, 0]},
                    {"position": [2, 2], "in": [-0.5, 0], "out": [0.5, 0]},
                ],
            })["data"]
            check("curve2d points_set", two_d.get("point_count") == 2, two_d)
            two_d_sample = engine.tool("curve.mutate", {
                "action": "sample", "handle": curve2d, "offsets": [0, 1.0],
            })["data"]
            check("curve2d sample uses baked points",
                  two_d_sample.get("sample_kind") == "point2" and len(two_d_sample.get("values", [])) == 2, two_d_sample)
            check("curve2d baked length is positive", two_d_sample.get("baked_length", 0) > 0, two_d_sample)

            bad_type = raw(engine, "curve.mutate", {"action": "create", "curve_type": "quad"})
            check("curve rejects unknown type", bad_type.get("code") == "invalid_params", bad_type)
            bad_index = raw(engine, "curve.mutate", {
                "action": "point_remove", "handle": curve2d, "index": 99,
            })
            check("curve rejects out-of-range index", bad_index.get("code") == "invalid_params", bad_index)
            bad_target = raw(engine, "curve.mutate", {"action": "get", "handle": 999999})
            check("curve rejects unknown handle", bad_target.get("ok") is False, bad_target)
            bad_action = raw(engine, "curve.mutate", {"action": "explode", "handle": curve2d})
            check("curve rejects unknown action", bad_action.get("code") == "invalid_params", bad_action)

    finally:
        if failures:
            print(f"FAIL {len(failures)}/{checks}")
            for failure in failures:
                print(f"  - {failure}")
        else:
            print(f"PASS {checks}/{checks}")
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
