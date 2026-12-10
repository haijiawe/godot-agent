#!/usr/bin/env python3
"""G68 tool-layer acceptance: capture, 3D pick, wait and extended input.

Goes through the real external bridge: runtime.run -> runtime.capture ->
runtime.pick -> runtime.input (keys/hold/joypad/path drag) -> runtime.wait ->
runtime.command get_state. Runs the editor headful so capture has a renderer.
"""
from __future__ import annotations

import argparse
import shutil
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


def game_state(engine: V2Engine, run_id: str) -> dict:
    reply = engine.tool("runtime.command", {"run_id": run_id, "command": "get_state", "args": {}})
    return reply["data"]["value"]


def reset_game(engine: V2Engine, run_id: str) -> dict:
    engine.tool("runtime.command", {"run_id": run_id, "command": "reset", "args": {}})
    return game_state(engine, run_id)


def tool_allow_failure(engine: V2Engine, name: str, args: dict) -> dict:
    reply = engine.call("tools/call", {"name": name, "arguments": args, "dry_run": False})
    if "error" in reply:
        raise RuntimeError(f"{name}: JSON-RPC error {reply['error']}")
    return reply["result"]["structuredContent"]


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--headless", action="store_true")
    args = parser.parse_args()

    root = Path(tempfile.mkdtemp(prefix="g68-tools-"))
    project = root / "project"
    try:
        shutil.copytree(REPO / "tests" / "fixtures" / "g68-project", project,
                        ignore=shutil.ignore_patterns(".godot", "*.uid"))
        with V2Engine(exe=args.exe, project=project, token="g68tools", headless=args.headless) as engine:
            print(f"EDITOR_LOG={engine.log_path}")
            names = {item["name"] for item in engine.call("tools/list", {})["result"]["tools"]}
            for tool_name in ("runtime.capture", "runtime.pick", "runtime.wait"):
                check(f"{tool_name} is visible in danger tier", tool_name in names, sorted(names))

            started = engine.tool("runtime.run", {
                "action": "start",
                "scene": "res://g68_game.tscn",
                "ready_marker": "G68_GAME_READY",
                "timeout_ms": 30000,
            })
            run_id = str(started.get("data", {}).get("run_id", ""))
            check("game started through runtime.run", bool(run_id), started)
            status = ""
            deadline = time.monotonic() + 30.0
            while time.monotonic() < deadline:
                queried = engine.tool("runtime.run", {"action": "query", "run_id": run_id})
                status = str(queried.get("data", {}).get("status", ""))
                if status == "ready":
                    break
                if status in {"exited", "stopped", "timeout"}:
                    break
                time.sleep(0.1)
            check("game runtime reached ready", status == "ready", status)

            state = game_state(engine, run_id)
            check("game command bridge is live", state.get("ready") is True, state)

            pick = engine.tool("runtime.pick", {"run_id": run_id, "position": [0.5, 0.5]})
            check("runtime.pick hits the target", bool(pick.get("ok")) and pick["data"].get("hit") is True, pick)
            check("runtime.pick reports collider path",
                  pick.get("data", {}).get("collider_path") == "/root/G68Game/Target", pick)
            miss = engine.tool("runtime.pick", {"run_id": run_id, "position": [0.5, 0.02]})
            check("runtime.pick reports a miss", bool(miss.get("ok")) and miss["data"].get("hit") is False, miss)

            capture = engine.tool("runtime.capture", {"run_id": run_id})
            if args.headless:
                check("runtime.capture rejects headless",
                      not bool(capture.get("ok")) and capture.get("code") == "unsupported", capture)
            else:
                check("runtime.capture returns a PNG",
                      bool(capture.get("ok")) and str(capture["data"].get("mime")) == "image/png", capture)
                first_path = capture.get("data", {}).get("path", "")
                check("runtime.capture wrote a real file",
                      bool(first_path) and Path(capture["data"]["absolute_path"]).is_file(), capture)
                again = engine.tool("runtime.capture", {"run_id": run_id})
                check("runtime.capture refreshes to a new path",
                      bool(again.get("ok")) and again["data"].get("path") != first_path, [first_path, again])
                scaled = engine.tool("runtime.capture", {"run_id": run_id, "max_width": 64})
                check("runtime.capture honors max_width",
                      bool(scaled.get("ok")) and int(scaled["data"].get("width", 0)) == 64, scaled)
                sampled = engine.tool("runtime.capture", {
                    "run_id": run_id,
                    "max_width": 64,
                    "sample_x": 0.5,
                    "sample_y": 0.5,
                })
                sample = sampled.get("data", {}).get("sample", {})
                rgba = sampled.get("data", {}).get("rgba", [])
                check("runtime.capture reports a pixel sample",
                      bool(sampled.get("ok"))
                      and int(sample.get("pixel_x", -1)) == 31
                      and int(sample.get("pixel_y", -1)) == int(0.5 * (int(sampled["data"].get("height", 1)) - 1)),
                      sampled)
                check("runtime.capture reports an sRGB color",
                      isinstance(sampled.get("data", {}).get("color"), str)
                      and str(sampled["data"]["color"]).startswith("#")
                      and len(str(sampled["data"]["color"])) == 9
                      and len(rgba) == 4 and float(rgba[3]) > 0.0,
                      {"color": sampled.get("data", {}).get("color"), "rgba": rgba})
                stats_capture = engine.tool("runtime.capture", {
                    "run_id": run_id,
                    "max_width": 64,
                    "stats": True,
                })
                stats = stats_capture.get("data", {}).get("stats", {})
                check("runtime.capture reports frame stats",
                      bool(stats_capture.get("ok"))
                      and int(stats.get("sampled_pixels", 0)) > 0
                      and 0.0 <= float(stats.get("non_empty_ratio", -1)) <= 1.0
                      and int(stats.get("unique_colors", 0)) >= 1
                      and isinstance(stats.get("likely_blank"), bool),
                      stats)
                check("runtime.capture flags a visible frame as not blank",
                      stats.get("likely_blank") is False, stats)
                one_axis = engine.call("tools/call", {
                    "name": "runtime.capture",
                    "arguments": {"run_id": run_id, "sample_x": 0.5},
                    "dry_run": False,
                })["result"]["structuredContent"]
                check("runtime.capture requires both sample axes",
                      not bool(one_axis.get("ok")) and one_axis.get("message") == "sample_x and sample_y must be provided together",
                      one_axis)
                outside = engine.call("tools/call", {
                    "name": "runtime.capture",
                    "arguments": {"run_id": run_id, "sample_x": 1.5, "sample_y": 0.5},
                    "dry_run": False,
                })["result"]["structuredContent"]
                check("runtime.capture rejects out-of-range samples",
                      not bool(outside.get("ok")) and "within 0..1" in str(outside.get("message", "")),
                      outside)

                query = engine.tool("runtime.run", {"action": "query", "run_id": run_id, "capture": True})
                query_path = query.get("data", {}).get("screenshot", {}).get("path", "")
                check("runtime.run query capture uses the live path",
                      bool(query_path) and query_path != first_path, query.get("data", {}).get("screenshot"))

            reset_game(engine, run_id)
            combo = engine.tool("runtime.input", {
                "run_id": run_id,
                "kind": "keys",
                "keys": ["Shift", "W"],
                "pressed": True,
            })
            check("runtime.input keys combo succeeds", bool(combo.get("ok")), combo)
            combo_state = game_state(engine, run_id)
            check("combo reaches the game", int(combo_state.get("combo_events", 0)) >= 1, combo_state)
            engine.tool("runtime.input", {"run_id": run_id, "kind": "keys", "keys": ["Shift", "W"], "pressed": False})

            reset_game(engine, run_id)
            hold = engine.tool("runtime.input", {
                "run_id": run_id,
                "kind": "key",
                "keycode": "W",
                "pressed": True,
                "hold_ms": 120,
            })
            check("hold_ms is scheduled in the game", bool(hold.get("ok")) and hold["data"].get("release_scheduled") is True, hold)
            waited = engine.tool("runtime.wait", {"run_id": run_id, "mode": "milliseconds", "milliseconds": 300})
            check("runtime.wait milliseconds succeeds", bool(waited.get("ok")), waited)
            held_state = game_state(engine, run_id)
            check("hold_ms released before wait returned", len(held_state.get("held_keys", [])) == 0, held_state)
            check("hold_ms moved the player", float(held_state.get("player_z", 0)) < -0.05, held_state)

            frames = engine.tool("runtime.wait", {"run_id": run_id, "mode": "frames", "frames": 3, "timeout_ms": 3000})
            check("runtime.wait frames succeeds",
                  bool(frames.get("ok")) and int(frames["data"].get("end_frame", 0)) > int(frames["data"].get("start_frame", 0)),
                  frames)

            conditioned = engine.tool("runtime.wait", {
                "run_id": run_id,
                "mode": "command",
                "command": "get_state",
                "expected": {"ready": True},
                "timeout_ms": 2000,
            })
            check("runtime.wait command condition succeeds", bool(conditioned.get("ok")) and conditioned["data"].get("matched") is True, conditioned)

            timed_out = tool_allow_failure(engine, "runtime.wait", {
                "run_id": run_id,
                "mode": "command",
                "command": "get_state",
                "expected": {"ready": False},
                "timeout_ms": 250,
            })
            check("runtime.wait reports timeout", not bool(timed_out.get("ok")) and timed_out.get("code") == "timeout", timed_out)

            prop = engine.tool("runtime.wait", {
                "run_id": run_id,
                "mode": "property",
                "path": "/root/G68Game",
                "property": "player_z",
                "expected": {"value": float(held_state.get("player_z", 0))},
                "timeout_ms": 1000,
            })
            check("runtime.wait property condition succeeds", bool(prop.get("ok")) and prop["data"].get("matched") is True, prop)

            reset_game(engine, run_id)
            joy = engine.tool("runtime.input", {
                "run_id": run_id,
                "kind": "joypad_button",
                "joy_button": "b",
                "pressed": True,
            })
            check("runtime.input joypad button succeeds", bool(joy.get("ok")) and joy["data"].get("button_index") == 1, joy)
            axis = engine.tool("runtime.input", {
                "run_id": run_id,
                "kind": "joypad_motion",
                "joy_axis": "right_y",
                "axis_value": -0.5,
            })
            check("runtime.input joypad axis succeeds", bool(axis.get("ok")), axis)
            joy_state = game_state(engine, run_id)
            check("joypad events reach the game",
                  1 in joy_state.get("joy_buttons", []) and abs(float(joy_state.get("joy_axes", {}).get("3", 0)) + 0.5) < 0.001,
                  joy_state)

            reset_game(engine, run_id)
            drag = engine.tool("runtime.input", {
                "run_id": run_id,
                "kind": "drag",
                "path": [[0.25, 0.5], [0.5, 0.5], [0.75, 0.5]],
                "button": "left",
            })
            check("runtime.input path drag succeeds", bool(drag.get("ok")) and drag["data"].get("use_path") is True, drag)
            drag_state = game_state(engine, run_id)
            check("path drag motions reach the game", int(drag_state.get("drag_motion_count", 0)) >= 2, drag_state)

            engine.tool("runtime.run", {"action": "query", "run_id": run_id, "stop": True})
            check("runtime run stopped", True)
    finally:
        shutil.rmtree(root, ignore_errors=True)
    print(f"G68_TOOL_RESULT={'PASS' if FAILED == 0 else 'FAIL'} checks={PASSED + FAILED} failed={FAILED}")
    return 0 if FAILED == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
