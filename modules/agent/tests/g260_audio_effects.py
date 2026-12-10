#!/usr/bin/env python3
"""G260 acceptance: live audio bus effect parameter reads and writes."""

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


def structured(engine: V2Engine, name: str, args: dict, *, dry_run: bool = False, confirm: bool = False) -> dict:
    params: dict = {"name": name, "arguments": args, "dry_run": dry_run}
    if confirm:
        params["confirm"] = True
    reply = engine.call("tools/call", params)
    if "error" in reply:
        raise RuntimeError(f"{name}: {reply['error']}")
    return reply["result"]["structuredContent"]


def parameter(data: dict, name: str) -> dict:
    for item in data.get("parameters", []):
        if isinstance(item, dict) and item.get("name") == name:
            return item
    return {}


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    args = parser.parse_args()

    root = Path(tempfile.mkdtemp(prefix="g260-audio-"))
    project = root / "project"
    try:
        shutil.copytree(REPO / "tests" / "fixtures" / "g260-project", project,
                        ignore=shutil.ignore_patterns(".godot", "*.uid"))
        with V2Engine(exe=args.exe, project=project, token="g260audio", headless=True) as engine:
            print(f"EDITOR_LOG={engine.log_path}")
            names = {item["name"] for item in engine.call("tools/list", {})["result"]["tools"]}
            check("runtime.audio is visible", "runtime.audio" in names, sorted(names)[:8])

            started = engine.tool("runtime.run", {
                "action": "start", "scene": "res://g260_audio.tscn",
                "ready_marker": "G260_AUDIO_READY", "timeout_ms": 30000,
            })["data"]
            run_id = str(started.get("run_id", ""))
            check("game starts", bool(run_id), started)
            status = ""
            deadline = time.monotonic() + 30.0
            while time.monotonic() < deadline:
                queried = engine.tool("runtime.run", {"action": "query", "run_id": run_id})["data"]
                status = str(queried.get("status", ""))
                if status == "ready":
                    break
                if status in {"exited", "stopped", "timeout"}:
                    break
                time.sleep(0.1)
            check("game reaches ready", status == "ready", status)

            state = structured(engine, "runtime.audio", {"run_id": run_id, "action": "state"})["data"]
            buses = state.get("buses", [])
            sfx_bus = next((item for item in buses if item.get("name") == "SFX"), {})
            check("SFX bus exists", bool(sfx_bus), buses)
            check("SFX bus has one effect", sfx_bus.get("effect_count") == 1, sfx_bus)
            check("SFX effect is reverb", sfx_bus.get("effects", [{}])[0].get("class") == "AudioEffectReverb", sfx_bus)

            bus_state = structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "bus", "bus": "SFX",
            }, confirm=True)["data"]
            check("bus action lists effects", bus_state.get("state", {}).get("effects", [{}])[0].get("enabled") is True, bus_state)

            effect_state = structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "effect", "bus": "SFX", "effect": 0,
            }, confirm=True)["data"]
            effect_params = effect_state.get("state", {}).get("parameters", [])
            check("effect parameters are listed", len(effect_params) >= 6, effect_params)
            check("wet parameter is readable", parameter(effect_state.get("state", {}), "wet").get("value") == "0.4", effect_params)

            one_param = structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "effect", "bus": "SFX", "effect": 0, "parameter": "wet",
            }, confirm=True)["data"]
            check("one parameter read returns type", one_param.get("type") == "float", one_param)
            check("one parameter read returns value", one_param.get("value") == "0.4", one_param)

            dry = structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "effect", "bus": "SFX", "effect": 0,
                "parameter": "wet", "value": "0.75",
            }, dry_run=True)["data"]
            check("effect write dry-run previews", dry.get("would_apply") is True and dry.get("applied") is False, dry)
            check("effect write dry-run does not change", parameter(dry.get("state", {}), "wet").get("value") == "0.4", dry)

            applied = structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "effect", "bus": "SFX", "effect": 0,
                "parameter": "wet", "value": "0.75",
            }, confirm=True)["data"]
            check("effect write applies", applied.get("applied") is True, applied)
            check("effect write reads back", parameter(applied.get("state", {}), "wet").get("value") == "0.75", applied)

            disabled = structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "effect", "bus": "SFX", "effect": 0, "enabled": False,
            }, confirm=True)["data"]
            check("effect can be disabled", disabled.get("state", {}).get("enabled") is False, disabled)

            enabled = structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "effect", "bus": "SFX", "effect": 0, "enabled": True,
            }, confirm=True)["data"]
            check("effect can be enabled", enabled.get("state", {}).get("enabled") is True, enabled)

            missing = structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "effect", "bus": "SFX", "effect": 9,
            }, confirm=True)
            check("missing effect is rejected", missing.get("code") == "not_found", missing)

            bad_parameter = structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "effect", "bus": "SFX", "effect": 0, "parameter": "nope",
            }, confirm=True)
            check("missing parameter is rejected", bad_parameter.get("code") == "invalid_params", bad_parameter)

            bad_value = structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "effect", "bus": "SFX", "effect": 0,
                "parameter": "wet", "value": "not-a-number",
            }, confirm=True)
            check("bad float value is rejected", bad_value.get("code") == "invalid_params", bad_value)

            missing_parameter = structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "effect", "bus": "SFX", "effect": 0, "value": "0.5",
            }, confirm=True)
            check("value without parameter is rejected", missing_parameter.get("code") == "invalid_params", missing_parameter)

            engine.tool("runtime.run", {"action": "query", "run_id": run_id, "stop": True})
    finally:
        shutil.rmtree(root, ignore_errors=True)

    print(f"RESULT passed={PASSED} failed={FAILED}")
    return 0 if FAILED == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
