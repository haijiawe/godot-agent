#!/usr/bin/env python3
"""G94: scene.create and runtime.wait mode=signal."""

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


def raw(engine: V2Engine, name: str, args: dict, *, dry_run: bool = False, confirm: bool = False) -> dict:
    reply = engine.call(
        "tools/call",
        {
            "name": name,
            "arguments": args,
            "dry_run": dry_run,
            "confirm": confirm,
        },
    )
    if "error" in reply:
        raise RuntimeError(f"{name}: JSON-RPC error {reply['error']}")
    return reply["result"]["structuredContent"]


def wait_root(engine: V2Engine, root: str, timeout: float = 3.0) -> dict | None:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        reply = raw(engine, "scene.query", {"root": root, "depth": 1})
        if reply.get("ok") and reply.get("data", {}).get("nodes"):
            return reply["data"]["nodes"][0]
        time.sleep(0.05)
    return None


def start_game(engine: V2Engine) -> str:
    started = engine.tool(
        "runtime.run",
        {
            "action": "start",
            "scene": "res://g68_game.tscn",
            "ready_marker": "G68_GAME_READY",
            "timeout_ms": 30000,
        },
    )
    run_id = str(started.get("data", {}).get("run_id", ""))
    check("game started", bool(run_id), started)
    deadline = time.monotonic() + 30.0
    status = ""
    while time.monotonic() < deadline:
        queried = engine.tool("runtime.run", {"action": "query", "run_id": run_id})
        status = str(queried.get("data", {}).get("status", ""))
        if status == "ready":
            break
        if status in {"exited", "stopped", "timeout"}:
            break
        time.sleep(0.1)
    check("game reached ready", status == "ready", status)
    return run_id


def wait_to_terminal(engine, args: dict, budget: float = 12.0) -> dict:
    """S1-A2: runtime.wait returns status=running + wait_id after one slice."""
    awaited = engine.tool("runtime.wait", args)
    deadline = time.monotonic() + budget
    while (
        awaited.get("ok")
        and awaited.get("data", {}).get("status") == "running"
        and awaited.get("data", {}).get("wait_id")
        and time.monotonic() < deadline
    ):
        awaited = engine.tool("runtime.wait", {"wait_id": awaited["data"]["wait_id"]})
    return awaited


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--headless", action="store_true")
    args = parser.parse_args()

    root = Path(tempfile.mkdtemp(prefix="g94-scene-wait-"))
    project = root / "project"
    try:
        shutil.copytree(
            REPO / "tests" / "fixtures" / "g68-project", project, ignore=shutil.ignore_patterns(".godot", "*.uid")
        )
        (project / "generated").mkdir()
        with V2Engine(exe=args.exe, project=project, token="g94scene", headless=args.headless) as engine:
            print(f"EDITOR_LOG={engine.log_path}")
            names = {item["name"] for item in engine.call("tools/list", {})["result"]["tools"]}
            check("scene.create is visible in danger tier", "scene.create" in names, sorted(names))
            check("runtime.wait is visible in danger tier", "runtime.wait" in names, sorted(names))
            startup = wait_root(engine, "/root/G68Game", 10.0)
            check("editor finished opening the fixture scene", startup is not None, startup)

            path = "res://generated/level.tscn"
            dry = engine.tool(
                "scene.create",
                {
                    "path": path,
                    "root_type": "Node3D",
                    "root_name": "Level",
                    "open": True,
                },
                dry_run=True,
            )
            check(
                "scene.create dry run predicts creation",
                dry.get("ok") is True and dry["data"].get("would_create") is True,
                dry,
            )
            check("scene.create dry run writes no file", not (project / "generated" / "level.tscn").exists())

            created = engine.tool(
                "scene.create",
                {
                    "path": path,
                    "root_type": "Node3D",
                    "root_name": "Level",
                    "open": True,
                },
            )
            check("scene.create applies", created.get("ok") is True and created["data"].get("applied") is True, created)
            check("scene.create reports the root", created["data"].get("root") == "/root/Level", created)
            check(
                "scene.create writes a scene file",
                (project / "generated" / "level.tscn").is_file()
                and (project / "generated" / "level.tscn").read_text(encoding="utf-8").startswith("[gd_scene"),
                (project / "generated" / "level.tscn").read_text(encoding="utf-8")
                if (project / "generated" / "level.tscn").exists()
                else "",
            )
            node = wait_root(engine, "/root/Level")
            check("created scene becomes the edited root", node is not None and node.get("path") == "/root/Level", node)
            check("created root keeps its class", node is not None and node.get("type") == "Node3D", node)

            quiet = engine.tool(
                "scene.create",
                {
                    "path": "res://generated/quiet.tscn",
                    "root_type": "Node2D",
                    "root_name": "Quiet",
                    "open": False,
                },
            )
            check(
                "scene.create open=false does not switch scenes",
                quiet.get("ok") is True
                and quiet["data"].get("status") == "created"
                and quiet["data"].get("opened") is False,
                quiet,
            )
            check("scene.create open=false still writes a file", (project / "generated" / "quiet.tscn").is_file())
            check("open=false leaves the previous edited scene active", wait_root(engine, "/root/Level") is not None)

            open_existing = raw(
                engine,
                "scene.create",
                {
                    "path": path,
                    "root_type": "Node3D",
                    "root_name": "Level",
                },
            )
            check(
                "scene.create refuses an existing open path",
                open_existing.get("code") == "conflict"
                and open_existing.get("data", {}).get("reason") == "scene_is_open",
                open_existing,
            )
            existing = raw(
                engine,
                "scene.create",
                {
                    "path": "res://generated/quiet.tscn",
                    "root_type": "Node2D",
                    "root_name": "Quiet",
                },
            )
            check(
                "scene.create rejects an existing path without overwrite",
                existing.get("code") == "precondition_failed",
                existing,
            )

            unconfirmed = raw(
                engine,
                "scene.create",
                {
                    "path": "res://generated/quiet.tscn",
                    "root_type": "Node2D",
                    "root_name": "Quiet",
                    "open": False,
                    "overwrite": True,
                },
            )
            check(
                "scene.create overwrite needs confirmation",
                unconfirmed.get("code") == "confirmation_required",
                unconfirmed,
            )

            overwritten = engine.tool(
                "scene.create",
                {
                    "path": "res://generated/quiet.tscn",
                    "root_type": "Node2D",
                    "root_name": "Quiet",
                    "open": False,
                    "overwrite": True,
                },
                confirm=True,
            )
            check(
                "scene.create overwrite succeeds with confirmation",
                overwritten.get("ok") is True and overwritten["data"].get("overwritten") is True,
                overwritten,
            )

            opened_quiet = engine.tool("scene.open", {"path": "res://generated/quiet.tscn"})
            check("scene.open opens the quiet scene", bool(opened_quiet.get("ok")), opened_quiet)
            quiet_node = wait_root(engine, "/root/Quiet")
            check(
                "quiet root type is Node2D", quiet_node is not None and quiet_node.get("type") == "Node2D", quiet_node
            )
            conflict = raw(
                engine,
                "scene.create",
                {
                    "path": "res://generated/quiet.tscn",
                    "root_type": "Node2D",
                    "root_name": "Quiet",
                    "open": False,
                    "overwrite": True,
                },
                confirm=True,
            )
            check("scene.create refuses to overwrite an open scene", conflict.get("code") == "conflict", conflict)

            invalid_type = raw(
                engine,
                "scene.create",
                {
                    "path": "res://generated/bad.tscn",
                    "root_type": "NoSuchNode",
                },
            )
            check(
                "scene.create rejects an unknown root type", invalid_type.get("code") == "invalid_params", invalid_type
            )
            abstract_type = raw(
                engine,
                "scene.create",
                {
                    "path": "res://generated/abstract.tscn",
                    "root_type": "CanvasItem",
                },
            )
            check(
                "scene.create rejects an abstract root type",
                abstract_type.get("code") == "invalid_params"
                and abstract_type.get("data", {}).get("reason") == "abstract",
                abstract_type,
            )
            invalid_extension = raw(
                engine,
                "scene.create",
                {
                    "path": "res://generated/bad.tres",
                    "root_type": "Node3D",
                },
            )
            check(
                "scene.create rejects non-scene extensions",
                invalid_extension.get("code") == "path_denied"
                and invalid_extension.get("data", {}).get("reason") == "not_scene_extension",
                invalid_extension,
            )

            binary = engine.tool(
                "scene.create",
                {
                    "path": "res://generated/binary.scn",
                    "root_type": "Node3D",
                    "root_name": "Binary",
                    "open": True,
                },
            )
            binary_file = project / "generated" / "binary.scn"
            check(
                "scene.create writes a binary .scn",
                binary.get("ok") is True
                and binary["data"].get("created") is True
                and binary_file.is_file()
                and not binary_file.read_bytes().startswith(b"[gd_scene"),
                binary,
            )
            binary_node = wait_root(engine, "/root/Binary")
            check(
                "binary .scn becomes the edited root",
                binary_node is not None and binary_node.get("type") == "Node3D",
                binary_node,
            )

            dry_overwrite_path = "res://generated/dry_overwrite.tscn"
            dry_overwrite = engine.tool(
                "scene.create",
                {
                    "path": dry_overwrite_path,
                    "root_type": "Node3D",
                    "root_name": "DryOverwrite",
                    "open": False,
                },
            )
            check("scene.create prepares an unopened overwrite target", dry_overwrite.get("ok") is True, dry_overwrite)
            dry_overwrite_file = project / "generated" / "dry_overwrite.tscn"
            dry_overwrite_bytes = dry_overwrite_file.read_bytes()
            quiet_dry = engine.tool(
                "scene.create",
                {
                    "path": dry_overwrite_path,
                    "root_type": "Node3D",
                    "root_name": "DryOverwrite",
                    "open": False,
                    "overwrite": True,
                },
                dry_run=True,
            )
            check(
                "scene.create dry run predicts an overwrite",
                quiet_dry.get("ok") is True
                and quiet_dry["data"].get("exists") is True
                and quiet_dry["data"].get("overwrite") is True,
                quiet_dry,
            )
            check(
                "scene.create dry-run overwrite leaves the file untouched",
                dry_overwrite_file.read_bytes() == dry_overwrite_bytes,
            )

            invalid_name = raw(
                engine,
                "scene.create",
                {
                    "path": "res://generated/bad.tscn",
                    "root_type": "Node3D",
                    "root_name": "bad/name",
                },
            )
            check(
                "scene.create rejects an invalid root name", invalid_name.get("code") == "invalid_params", invalid_name
            )
            denied = raw(
                engine,
                "scene.create",
                {
                    "path": "res://../bad.tscn",
                    "root_type": "Node3D",
                },
            )
            check("scene.create rejects paths outside res://", denied.get("code") == "path_denied", denied)
            # scene.create creates the folders it needs, the way Save As does.
            missing_dir = raw(
                engine,
                "scene.create",
                {
                    "path": "res://missing/bad.tscn",
                    "root_type": "Node3D",
                },
            )
            check(
                "scene.create creates the target directory",
                missing_dir.get("code") == "ok" and missing_dir.get("data", {}).get("created") is True,
                missing_dir,
            )
            on_disk = raw(engine, "workspace.read", {"path": "res://missing/bad.tscn"})
            check(
                "created scene is readable from the new directory",
                bool(on_disk.get("ok")) and "Node3D" in str(on_disk.get("data", {}).get("text", "")),
                str(on_disk)[:200],
            )

            run_id = start_game(engine)
            pulse = engine.tool("runtime.command", {"run_id": run_id, "command": "pulse_later", "args": {}})
            check(
                "game schedules the signal",
                bool(pulse.get("ok")) and pulse["data"].get("value", {}).get("scheduled") is True,
                pulse,
            )
            waited = wait_to_terminal(
                engine,
                {
                    "run_id": run_id,
                    "mode": "signal",
                    "path": "/root/G68Game",
                    "signal": "agent_pulse",
                    "timeout_ms": 8000,
                },
            )
            check(
                "runtime.wait signal succeeds",
                bool(waited.get("ok"))
                and waited["data"].get("fired") is True
                and waited["data"].get("matched") is True,
                waited,
            )
            check(
                "runtime.wait signal returns the payload",
                [float(v) for v in waited["data"].get("args", [])] == [7.0],
                waited,
            )

            timed_out = raw(
                engine,
                "runtime.wait",
                {
                    "run_id": run_id,
                    "mode": "signal",
                    "path": "/root/G68Game",
                    "signal": "agent_pulse",
                    "timeout_ms": 300,
                },
            )
            check(
                "runtime.wait signal reports timeout",
                timed_out.get("code") == "timeout" and timed_out.get("data", {}).get("timed_out") is True,
                timed_out,
            )

            again = engine.tool("runtime.command", {"run_id": run_id, "command": "pulse_later", "args": {}})
            check("game schedules a second signal", bool(again.get("ok")), again)
            second = wait_to_terminal(
                engine,
                {
                    "run_id": run_id,
                    "mode": "signal",
                    "path": "/root/G68Game",
                    "signal": "agent_pulse",
                    "timeout_ms": 8000,
                },
            )
            check(
                "runtime.wait signal is reusable after timeout",
                bool(second.get("ok")) and second["data"].get("matched") is True,
                second,
            )

            missing_signal = raw(
                engine,
                "runtime.wait",
                {
                    "run_id": run_id,
                    "mode": "signal",
                    "path": "/root/G68Game",
                    "signal": "missing_marker",
                    "timeout_ms": 300,
                },
            )
            check(
                "runtime.wait signal rejects unknown signals", missing_signal.get("code") == "not_found", missing_signal
            )
            missing_node = raw(
                engine,
                "runtime.wait",
                {
                    "run_id": run_id,
                    "mode": "signal",
                    "path": "/root/Missing",
                    "signal": "agent_pulse",
                    "timeout_ms": 300,
                },
            )
            check("runtime.wait signal rejects unknown nodes", missing_node.get("code") == "not_found", missing_node)
            missing_param = raw(
                engine,
                "runtime.wait",
                {
                    "run_id": run_id,
                    "mode": "signal",
                    "path": "/root/G68Game",
                    "timeout_ms": 300,
                },
            )
            check(
                "runtime.wait signal needs a signal name",
                missing_param.get("code") == "precondition_failed",
                missing_param,
            )

            engine.tool("runtime.run", {"action": "query", "run_id": run_id, "stop": True})
            check("runtime run stopped", True)
    finally:
        shutil.rmtree(root, ignore_errors=True)
    print(f"G94_RESULT={'PASS' if FAILED == 0 else 'FAIL'} checks={PASSED + FAILED} failed={FAILED}")
    return 0 if FAILED == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
