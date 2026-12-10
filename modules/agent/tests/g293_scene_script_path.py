#!/usr/bin/env python3
"""G293: scene.mutate accepts a res:// path for resource-valued properties.

Attaching a script to a node is the most common scene edit there is, and a real
model (see docs/evidence/g293/dialogue-bound4.md) wrote `properties:{script:
"res://breakout/main.gd"}` — a path, not a handle — and had the whole scene left
empty because the tool refused it. This test pins the path route and the two
error messages that tell the model what to do instead.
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

SPIN_GD = """extends Node2D

var spin := 0.0

func _process(delta: float) -> void:
	spin += delta
"""


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--windowed", action="store_true")
    args = parser.parse_args()

    root = Path(tempfile.mkdtemp(prefix="g293-script-path-"))
    project = root / "project"
    failures: list[str] = []
    checks = 0

    def check(name: str, condition: bool, detail: object = "") -> None:
        nonlocal checks
        checks += 1
        if not condition:
            failures.append(f"{name}: {detail}")
        print(("PASS " if condition else "FAIL ") + name + ("" if condition else f" -> {detail}"))

    def expect_failure(engine: V2Engine, name: str, args: dict) -> dict:
        reply = engine.call("tools/call", {"name": name, "arguments": args, "dry_run": False})
        if "error" in reply:
            return {"ok": False, "code": "jsonrpc", "message": str(reply["error"]), "data": {}}
        return reply["result"]["structuredContent"]

    try:
        shutil.copytree(REPO / "tests" / "fixtures" / "g291-breakout-start", project,
                        ignore=shutil.ignore_patterns(".godot", "*.uid"))
        (project / "spin.gd").write_text(SPIN_GD, encoding="utf-8")
        (project / "flat_color.tres").write_text(
            '[gd_resource type="Gradient" format=3]\n\n'
            "[resource]\n"
            "colors = PackedColorArray(1, 0, 0, 1, 0, 0, 1, 1)\n",
            encoding="utf-8")

        with V2Engine(exe=args.exe, project=project, token="g293sp",
                      headless=not args.windowed) as engine:
            print(f"EDITOR_LOG={engine.log_path}")
            created = engine.tool("scene.create", {"path": "res://main.tscn",
                                                  "root_type": "Node2D", "root_name": "Main"})
            check("scene_created", bool(created.get("ok")), created)
            opened = engine.tool("scene.open", {"path": "res://main.tscn"})
            check("scene_opened", bool(opened.get("ok")), opened)

            ok_case = engine.tool("scene.mutate", {
                "scene_path": "res://main.tscn",
                "operations": [{
                    "op": "create", "parent": ".", "name": "Spinner",
                    "type": "Node2D", "properties": {"script": "res://spin.gd"},
                }],
            })
            check("script_path_accepted", bool(ok_case.get("ok")), ok_case)
            nodes = engine.tool("scene.query", {
                "root": ".", "depth": 2, "include_properties": True,
            })["data"]["nodes"]
            spinner = next((n for n in nodes if n.get("name") == "Spinner"), None)
            script_value = ""
            if spinner:
                props = spinner.get("properties") or {}
                script_value = str(props.get("script", ""))
            check("script_attached", "spin.gd" in script_value, script_value)

            missing = expect_failure(engine, "scene.mutate", {
                "scene_path": "res://main.tscn",
                "operations": [{
                    "op": "create", "parent": ".", "name": "Ghost",
                    "type": "Node2D", "properties": {"script": "res://nope.gd"},
                }],
            })
            check("missing_script_rejected", missing.get("ok") is False, missing)
            check("missing_script_hint",
                  "还不在磁盘上" in str((missing.get("data") or {}).get("expected", "")),
                  missing)

            wrong_type = expect_failure(engine, "scene.mutate", {
                "scene_path": "res://main.tscn",
                "operations": [{
                    "op": "create", "parent": ".", "name": "Wrong",
                    "type": "Node2D", "properties": {"script": "res://flat_color.tres"},
                }],
            })
            check("wrong_type_rejected", wrong_type.get("ok") is False, wrong_type)
            check("wrong_type_hint",
                  "这个属性要" in str((wrong_type.get("data") or {}).get("expected", "")),
                  wrong_type)

            leftover = engine.tool("scene.query", {"root": ".", "depth": 1})["data"]["nodes"]
            names = [n.get("name") for n in leftover]
            check("failed_creates_left_nothing", "Ghost" not in names and "Wrong" not in names, names)
    finally:
        shutil.rmtree(root, ignore_errors=True)

    print(f"G293_SCRIPT_PATH_RESULT={'PASS' if not failures else 'FAIL'} passed={checks - len(failures)} failed={len(failures)}")
    for item in failures:
        print("  " + item)
    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main())
