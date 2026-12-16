#!/usr/bin/env python3
"""G333 — game commands must support zero-argument callbacks.

G291/G296 briefs tell the model to register `playtest_state` as
`func() -> Dictionary: return {...}`.  AgentHost used to call every handler as
`handler.call(p_args)` even when `p_args` was empty; GDScript then rejected the
extra argument and returned the typed default `{}`, so playtest_state looked
registered while every gameplay field was missing.

This probe builds a tiny project with one zero-arg callback and one callback
that takes the args dictionary, runs both through playtest.run, and checks the
returned values.  No model is involved.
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

SCRIPT = """extends Node

func _ready() -> void:
\tif not Engine.has_singleton("AgentHost"):
\t\treturn
\tvar host: Object = Engine.get_singleton("AgentHost")
\thost.register_command(
\t\t"g333_zero", {},
\t\tfunc() -> Dictionary:
\t\t\treturn {"score": 10, "state": "playing"}
\t)
\thost.register_command("g333_args", {"args": {"name": {"type": "string"}}}, Callable(self, "_with_args"))

func _with_args(args: Dictionary) -> Dictionary:
\treturn {"echo": String(args.get("name", "")), "ok": true}
"""

SCENE = """[gd_scene load_steps=2 format=3]

[ext_resource type="Script" path="res://main.gd" id="1"]

[node name="Main" type="Node"]
script = ExtResource("1")
"""


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    args = parser.parse_args()

    root = Path(tempfile.mkdtemp(prefix="g333-"))
    project = root / "project"
    shutil.copytree(
        REPO / "tests" / "fixtures" / "g291-breakout-start",
        project,
        ignore=shutil.ignore_patterns(".godot", "*.uid"),
    )
    (project / "main.gd").write_text(SCRIPT, encoding="utf-8")
    (project / "main.tscn").write_text(SCENE, encoding="utf-8")

    checks: list[tuple[str, bool, object]] = []
    try:
        with V2Engine(exe=args.exe, project=project, token="g333arity", headless=True, timeout=60.0) as engine:
            params = {
                "name": "playtest.run",
                "arguments": {
                    "scene": "res://main.tscn",
                    "timeout_ms": 20000,
                    "stop": True,
                    "steps": [
                        {"type": "wait", "mode": "frames", "frames": 5},
                        {"type": "command", "command": "g333_zero", "label": "zero"},
                        {"type": "command", "command": "g333_args", "args": {"name": "ok"}, "label": "args"},
                    ],
                },
                "confirm": True,
            }
            reply = engine.call("tools/call", params)
            report = reply.get("result", {}).get("structuredContent", {})
    finally:
        shutil.rmtree(root, ignore_errors=True)

    checks.append(("playtest_ok", report.get("ok") is True, report.get("code", "")))
    values: dict[str, dict] = {}
    for step in (report.get("data", {}).get("steps") or []):
        if isinstance(step, dict) and step.get("type") == "command":
            values[str(step.get("label", ""))] = (step.get("data") or {}).get("value") or {}

    zero = values.get("zero", {})
    checks.append(("zero_arg_ok", zero.get("score") == 10 and zero.get("state") == "playing", zero))
    args_value = values.get("args", {})
    checks.append(("args_ok", args_value.get("echo") == "ok" and args_value.get("ok") is True, args_value))

    passed = 0
    for name, ok, detail in checks:
        print(f"{'PASS' if ok else 'FAIL'} {name} {detail}", flush=True)
        passed += int(ok)
    print(f"VERIFY passed={passed} total={len(checks)}", flush=True)
    return 0 if passed == len(checks) else 1


if __name__ == "__main__":
    raise SystemExit(main())