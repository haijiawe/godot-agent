#!/usr/bin/env python3
"""G88: restricted GDScript execution inside a live debug game.

The tool is T3 and confirmation-gated; this test checks the gate, path
restrictions, missing-method failure and real return values through the
external bridge.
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

PROBE = '''extends Node

func run(value: int, label: String) -> Dictionary:
\treturn {"value": value, "label": label, "marker": "G88_SCRIPT_OK"}

func add(a: int, b: int) -> int:
\treturn a + b

func self_ref() -> Node:
\treturn self
'''


def structured(engine: V2Engine, name: str, args: dict, *, dry_run: bool = False, confirm: bool = False) -> dict:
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
    args = parser.parse_args()

    root = Path(tempfile.mkdtemp(prefix="g88-script-"))
    project = root / "project"
    failures: list[str] = []
    checks = 0

    def check(name: str, condition: bool, detail: object = "") -> None:
        nonlocal checks
        checks += 1
        if not condition:
            failures.append(f"{name}: {detail}")

    try:
        shutil.copytree(REPO / "tests" / "fixtures" / "g4-project", project,
                        ignore=shutil.ignore_patterns(".godot", "*.uid"))
        project_file = project / "project.godot"
        text = project_file.read_text(encoding="utf-8")
        text = text.replace('enabled=PackedStringArray("res://addons/g4_probe/plugin.cfg")',
                            "enabled=PackedStringArray()")
        project_file.write_text(text, encoding="utf-8")
        (project / "g88_script_probe.gd").write_text(PROBE, encoding="utf-8")

        with V2Engine(exe=args.exe, project=project, token="g88script") as engine:
            print(f"EDITOR_LOG={engine.log_path}")
            names = {item["name"] for item in engine.call("tools/list", {})["result"]["tools"]}
            check("runtime.script is visible", "runtime.script" in names, sorted(names)[:8])

            started = engine.tool("runtime.run", {
                "action": "start", "scene": "res://g4_game.tscn",
                "ready_marker": "G4_GAME_READY", "timeout_ms": 30000,
            })
            run_id = str(started.get("data", {}).get("run_id", ""))
            check("game started", bool(run_id), started)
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
            check("game reached ready", status == "ready", status)

            base = {"run_id": run_id, "path": "res://g88_script_probe.gd", "method": "run", "args": [7, "hello"]}
            dry = structured(engine, "runtime.script", base, dry_run=True)
            check("script dry run", dry.get("ok") and dry.get("data", {}).get("would_run") is True, dry)

            denied = structured(engine, "runtime.script", base)
            check("script needs confirmation", denied.get("code") == "confirmation_required", denied)

            bad_path = structured(engine, "runtime.script", {**base, "path": "res://nope.gd"}, confirm=True)
            check("missing script is rejected", bad_path.get("code") in {"not_found", "precondition_failed"}, bad_path)

            outside = structured(engine, "runtime.script", {**base, "path": "user://x.gd"}, confirm=True)
            check("outside res:// is rejected", outside.get("code") == "invalid_params", outside)

            no_method = structured(engine, "runtime.script", {**base, "method": "missing"}, confirm=True)
            check("missing method is rejected", no_method.get("code") == "not_found", no_method)

            ran = structured(engine, "runtime.script", base, confirm=True)
            data = ran.get("data", {})
            check("script runs", ran.get("ok") and data.get("result", {}).get("marker") == "G88_SCRIPT_OK", ran)
            check("script receives arguments", data.get("result", {}).get("value") == 7 and
                  data.get("result", {}).get("label") == "hello", ran)
            check("script reports result type", data.get("result_type") == "Dictionary", ran)

            added = structured(engine, "runtime.script", {**base, "method": "add", "args": [2, 3]}, confirm=True)
            check("script scalar result", added.get("ok") and added.get("data", {}).get("result") == 5, added)

            self_ref = structured(engine, "runtime.script", {**base, "method": "self_ref", "args": []}, confirm=True)
            check("script object result is stringified before disposal",
                  self_ref.get("ok") and self_ref.get("data", {}).get("result_type") == "Object" and
                  str(self_ref.get("data", {}).get("result", "")).startswith("<Node#"), self_ref)

            engine.tool("runtime.run", {"action": "query", "run_id": run_id, "stop": True})
    finally:
        shutil.rmtree(root, ignore_errors=True)

    print(f"G88 script checks={checks} failures={len(failures)}")
    for failure in failures:
        print(f"FAIL {failure}")
    return 0 if not failures else 1


if __name__ == "__main__":
    raise SystemExit(main())
