#!/usr/bin/env python3
"""G261 acceptance: live audio bus/effect management, batch parameters and levels."""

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


def bus_by_name(data: dict, name: str) -> dict:
    for item in data.get("buses", []):
        if isinstance(item, dict) and item.get("name") == name:
            return item
    return {}


def wait_ready(engine: V2Engine, run_id: str) -> str:
    status = ""
    deadline = time.monotonic() + 30.0
    while time.monotonic() < deadline:
        queried = engine.tool("runtime.run", {"action": "query", "run_id": run_id})["data"]
        status = str(queried.get("status", ""))
        if status == "ready":
            return status
        if status in {"exited", "stopped", "timeout"}:
            return status
        time.sleep(0.1)
    return status


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    args = parser.parse_args()

    root = Path(tempfile.mkdtemp(prefix="g261-audio-"))
    project = root / "project"
    try:
        shutil.copytree(REPO / "tests" / "fixtures" / "g261-project", project,
                        ignore=shutil.ignore_patterns(".godot", "*.uid"))
        with V2Engine(exe=args.exe, project=project, token="g261audio", headless=True) as engine:
            print(f"EDITOR_LOG={engine.log_path}")
            started = engine.tool("runtime.run", {
                "action": "start", "scene": "res://g261_audio.tscn",
                "ready_marker": "G261_AUDIO_READY", "timeout_ms": 30000,
            })["data"]
            run_id = str(started.get("run_id", ""))
            check("game starts", bool(run_id), started)
            check("game reaches ready", wait_ready(engine, run_id) == "ready", "")

            time.sleep(0.8)
            state = structured(engine, "runtime.audio", {"run_id": run_id, "action": "state"})["data"]
            sfx = bus_by_name(state, "SFX")
            check("SFX bus exists", bool(sfx), state.get("buses", []))
            check("SFX has a reverb", sfx.get("effects", [{}])[0].get("class") == "AudioEffectReverb", sfx)
            peak_before = float(sfx.get("peak_db", -200.0))
            check("tone reaches SFX peak meter", peak_before > -80.0, sfx)
            check("tone peak is finite", peak_before < 0.0, sfx)

            batch_dry = structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "effect", "bus": "SFX", "effect": 0,
                "parameters": {"wet": 0.3, "room_size": 0.6},
            }, dry_run=True)["data"]
            check("batch parameter dry-run previews", batch_dry.get("would_apply") is True, batch_dry)
            check("batch parameter dry-run keeps wet", parameter(batch_dry.get("before", {}), "wet").get("value") == "0.2", batch_dry)

            batch = structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "effect", "bus": "SFX", "effect": 0,
                "parameters": {"wet": 0.3, "room_size": 0.6},
            }, confirm=True)["data"]
            check("batch parameter applies wet", parameter(batch.get("state", {}), "wet").get("value") == "0.3", batch)
            check("batch parameter applies room_size", parameter(batch.get("state", {}), "room_size").get("value") == "0.6", batch)

            add_dry = structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "effect", "bus": "SFX", "effect_op": "add",
                "effect_class": "AudioEffectAmplify", "at_position": 0,
                "parameters": {"volume_db": -80.0},
            }, dry_run=True)["data"]
            check("effect add dry-run previews", add_dry.get("would_apply") is True, add_dry)
            check("effect add dry-run previews parameters", parameter(add_dry.get("after", {}), "volume_db").get("value") == "-80", add_dry)
            dry_state = structured(engine, "runtime.audio", {"run_id": run_id, "action": "state"})["data"]
            check("effect add dry-run does not add", bus_by_name(dry_state, "SFX").get("effect_count") == 1, dry_state.get("buses", []))

            added = structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "effect", "bus": "SFX", "effect_op": "add",
                "effect_class": "AudioEffectAmplify", "at_position": 0,
                "parameters": {"volume_db": -80.0},
            }, confirm=True)["data"]
            check("effect add applies", added.get("applied") is True, added)
            check("effect add returns index", int(added.get("effect", -1)) == 0, added)
            check("effect add class is correct", added.get("state", {}).get("class") == "AudioEffectAmplify", added)
            check("effect add batch parameter", parameter(added.get("state", {}), "volume_db").get("value") == "-80", added)

            time.sleep(0.6)
            low_state = structured(engine, "runtime.audio", {"run_id": run_id, "action": "state"})["data"]
            low_peak = float(bus_by_name(low_state, "SFX").get("peak_db", -200.0))
            check("amplify effect lowers audible peak", low_peak < peak_before - 15.0, {"before": peak_before, "after": low_peak})

            move_dry = structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "effect", "bus": "SFX", "effect_op": "move",
                "effect": 0, "to": 1,
            }, dry_run=True)["data"]
            check("effect move dry-run previews", move_dry.get("would_apply") is True, move_dry)
            dry_order = structured(engine, "runtime.audio", {"run_id": run_id, "action": "state"})["data"]
            dry_classes = [item.get("class") for item in bus_by_name(dry_order, "SFX").get("effects", [])]
            check("effect move dry-run keeps order", dry_classes == ["AudioEffectAmplify", "AudioEffectReverb"], dry_order.get("buses", []))

            moved = structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "effect", "bus": "SFX", "effect_op": "move",
                "effect": 0, "to": 1,
            }, confirm=True)["data"]
            classes = [item.get("class") for item in moved.get("effects", [])]
            check("effect move changes order", classes == ["AudioEffectReverb", "AudioEffectAmplify"], moved)
            check("effect move returns new state", moved.get("state", {}).get("index") == 1, moved)

            remove_dry = structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "effect", "bus": "SFX", "effect_op": "remove", "effect": 1,
            }, dry_run=True)["data"]
            check("effect remove dry-run previews", remove_dry.get("would_apply") is True, remove_dry)
            dry_remove_state = structured(engine, "runtime.audio", {"run_id": run_id, "action": "state"})["data"]
            check("effect remove dry-run keeps count", bus_by_name(dry_remove_state, "SFX").get("effect_count") == 2, dry_remove_state.get("buses", []))

            removed = structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "effect", "bus": "SFX", "effect_op": "remove", "effect": 1,
            }, confirm=True)["data"]
            check("effect remove applies", removed.get("applied") is True, removed)
            check("effect remove updates count", removed.get("effect_count") == 1, removed)

            time.sleep(0.5)
            recovered_state = structured(engine, "runtime.audio", {"run_id": run_id, "action": "state"})["data"]
            recovered_peak = float(bus_by_name(recovered_state, "SFX").get("peak_db", -200.0))
            check("removing amplify restores audible peak", recovered_peak > low_peak + 15.0, {"low": low_peak, "after": recovered_peak})

            mixed = structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "effect", "bus": "SFX", "effect_op": "add",
                "effect_class": "AudioEffectCompressor", "at_position": 1,
                "parameters": {"threshold": -12.0, "ratio": 4.0, "sidechain": "Master"},
            }, confirm=True)["data"]
            check("mixed batch adds compressor", mixed.get("state", {}).get("class") == "AudioEffectCompressor", mixed)
            check("mixed batch applies float", parameter(mixed.get("state", {}), "ratio").get("value") == "4", mixed)
            check("mixed batch applies StringName", parameter(mixed.get("state", {}), "sidechain").get("value") == "Master", mixed)
            structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "effect", "bus": "SFX", "effect_op": "remove", "effect": 1,
            }, confirm=True)

            pitch_result = structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "effect", "bus": "SFX", "effect_op": "add",
                "effect_class": "AudioEffectPitchShift", "at_position": 1,
                "parameters": {"pitch_scale": 1.25, "fft_size": 2, "oversampling": 8.0},
            }, confirm=True)
            if not pitch_result.get("ok"):
                print(f"PITCH_RESULT={pitch_result}")
            pitch = pitch_result["data"]
            check("mixed batch applies int", parameter(pitch.get("state", {}), "fft_size").get("value") == "2", pitch)
            check("mixed batch applies pitch float", parameter(pitch.get("state", {}), "pitch_scale").get("value") == "1.25", pitch)
            structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "effect", "bus": "SFX", "effect_op": "remove", "effect": 1,
            }, confirm=True)

            create_dry = structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "bus", "bus_op": "create", "bus": "Aux",
                "send": "Master", "volume_db": -6.0,
            }, dry_run=True)["data"]
            check("bus create dry-run previews", create_dry.get("would_apply") is True, create_dry)
            dry_create_state = structured(engine, "runtime.audio", {"run_id": run_id, "action": "state"})["data"]
            check("bus create dry-run does not add", dry_create_state.get("bus_count") == 2, dry_create_state.get("buses", []))
            created = structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "bus", "bus_op": "create", "bus": "Aux",
                "send": "Master", "volume_db": -6.0,
            }, confirm=True)["data"]
            check("bus create applies", created.get("applied") is True, created)
            check("bus create names bus", created.get("state", {}).get("name") == "Aux", created)
            check("bus create routes to Master", created.get("state", {}).get("send") == "Master", created)

            bus_move_dry = structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "bus", "bus_op": "move", "bus": "Aux", "to": 1,
            }, dry_run=True)["data"]
            check("bus move dry-run previews", bus_move_dry.get("would_apply") is True, bus_move_dry)
            dry_move_state = structured(engine, "runtime.audio", {"run_id": run_id, "action": "state"})["data"]
            check("bus move dry-run keeps order", [item.get("name") for item in dry_move_state.get("buses", [])] == ["Master", "SFX", "Aux"], dry_move_state.get("buses", []))

            bus_moved = structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "bus", "bus_op": "move", "bus": "Aux", "to": 1,
            }, confirm=True)["data"]
            check("bus move applies", bus_moved.get("applied") is True, bus_moved)
            check("bus move returns new index", bus_moved.get("state", {}).get("index") == 1, bus_moved)
            moved_state = structured(engine, "runtime.audio", {"run_id": run_id, "action": "state"})["data"]
            check("bus move keeps Master at index zero", moved_state.get("buses", [{}])[0].get("name") == "Master", moved_state.get("buses", []))
            check("bus move places Aux at index one", moved_state.get("buses", [{}, {}])[1].get("name") == "Aux", moved_state.get("buses", []))

            aliased = structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "bus", "bus": "Aux", "send": "SFX",
            }, confirm=True)["data"]
            check("bus send applies", aliased.get("state", {}).get("send") == "SFX", aliased)

            bus_remove_dry = structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "bus", "bus_op": "remove", "bus": "Aux",
            }, dry_run=True)["data"]
            check("bus remove dry-run previews", bus_remove_dry.get("would_apply") is True, bus_remove_dry)
            dry_remove_bus_state = structured(engine, "runtime.audio", {"run_id": run_id, "action": "state"})["data"]
            check("bus remove dry-run keeps bus", dry_remove_bus_state.get("bus_count") == 3, dry_remove_bus_state.get("buses", []))

            removed_bus = structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "bus", "bus_op": "remove", "bus": "Aux",
            }, confirm=True)["data"]
            check("bus remove applies", removed_bus.get("applied") is True, removed_bus)
            check("bus remove updates count", removed_bus.get("bus_count") == 2, removed_bus)
            check("bus remove drops name", "Aux" not in removed_bus.get("buses", []), removed_bus)

            remove_master = structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "bus", "bus_op": "remove", "bus": "Master",
            }, confirm=True)
            check("Master remove is rejected", remove_master.get("code") == "conflict", remove_master)

            bad_class = structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "effect", "bus": "SFX", "effect_op": "add",
                "effect_class": "AudioEffectNoSuchClass",
            }, confirm=True)
            check("invalid effect class is rejected", bad_class.get("code") == "invalid_params", bad_class)

            bad_batch = structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "effect", "bus": "SFX", "effect": 0,
                "parameters": {"wet": 0.3, "nope": 1.0},
            }, confirm=True)
            check("invalid batch parameter is rejected", bad_batch.get("code") == "invalid_params", bad_batch)

            conflict = structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "effect", "bus": "SFX", "effect": 0,
                "parameters": {"wet": 0.3}, "parameter": "dry", "value": "0.5",
            }, confirm=True)
            check("batch and single parameter conflict", conflict.get("code") == "invalid_params", conflict)

            engine.tool("runtime.run", {"action": "query", "run_id": run_id, "stop": True})
    finally:
        shutil.rmtree(root, ignore_errors=True)

    print(f"RESULT passed={PASSED} failed={FAILED}")
    return 0 if FAILED == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
