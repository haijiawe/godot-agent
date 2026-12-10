#!/usr/bin/env python3
"""G89: live game audio and AnimationPlayer control.

Both tools are T3 and confirmation-gated for writes. The test starts a real
debug game, reads AudioServer/AnimationPlayer state, then applies and reads
back bus, playback and animation changes.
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

    root = Path(tempfile.mkdtemp(prefix="g89-runtime-"))
    project = root / "project"
    failures: list[str] = []
    checks = 0

    def check(name: str, condition: bool, detail: object = "") -> None:
        nonlocal checks
        checks += 1
        if not condition:
            failures.append(f"{name}: {detail}")

    try:
        shutil.copytree(REPO / "tests" / "fixtures" / "g89-project", project,
                        ignore=shutil.ignore_patterns(".godot", "*.uid"))

        with V2Engine(exe=args.exe, project=project, token="g89runtime") as engine:
            print(f"EDITOR_LOG={engine.log_path}")
            names = {item["name"] for item in engine.call("tools/list", {})["result"]["tools"]}
            check("runtime.audio is visible", "runtime.audio" in names, sorted(names)[:8])
            check("runtime.animation is visible", "runtime.animation" in names, sorted(names)[:8])

            started = engine.tool("runtime.run", {
                "action": "start", "scene": "res://g89_game.tscn",
                "ready_marker": "G89_GAME_READY", "timeout_ms": 30000,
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

            audio_state = structured(engine, "runtime.audio", {"run_id": run_id, "action": "state"})
            audio_data = audio_state.get("data", {})
            buses = audio_data.get("buses", [])
            players = audio_data.get("players", [])
            check("audio state has Master", any(item.get("name") == "Master" for item in buses), buses)
            check("audio state finds player", any(item.get("name") == "Audio" for item in players), players)
            check("audio player has stream", any(item.get("stream_class") == "AudioStreamGenerator" for item in players), players)

            bus_dry = structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "bus", "bus": "Master", "volume_db": -12.0,
            }, dry_run=True)
            check("bus dry run", bus_dry.get("ok") and bus_dry.get("data", {}).get("would_apply") is True, bus_dry)
            check("bus dry run does not change", abs(float(bus_dry.get("data", {}).get("before", {}).get("volume_db", 0))) < 0.01, bus_dry)

            bus_denied = structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "bus", "bus": "Master", "volume_db": -12.0,
            })
            check("bus needs confirmation", bus_denied.get("code") == "confirmation_required", bus_denied)

            bus_set = structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "bus", "bus": "Master",
                "volume_db": -12.0, "mute": True,
            }, confirm=True)
            check("bus applies", bus_set.get("ok") and bus_set.get("data", {}).get("applied") is True, bus_set)
            check("bus volume reads back", abs(float(bus_set.get("data", {}).get("state", {}).get("volume_db", 0)) + 12.0) < 0.01, bus_set)
            check("bus mute reads back", bus_set.get("data", {}).get("state", {}).get("mute") is True, bus_set)

            bus_missing = structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "bus", "bus": "Nope", "volume_db": 0.0,
            }, confirm=True)
            check("missing bus is rejected", bus_missing.get("code") == "not_found", bus_missing)

            play_args = {"run_id": run_id, "action": "play", "player": "/root/G89Game/Audio"}
            play_dry = structured(engine, "runtime.audio", play_args, dry_run=True)
            check("audio play dry run", play_dry.get("ok") and play_dry.get("data", {}).get("would_play") is True, play_dry)
            play_denied = structured(engine, "runtime.audio", play_args)
            check("audio play needs confirmation", play_denied.get("code") == "confirmation_required", play_denied)
            played = structured(engine, "runtime.audio", play_args, confirm=True)
            check("audio play applies", played.get("ok") and played.get("data", {}).get("playing") is True, played)

            stopped = structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "stop", "player": "/root/G89Game/Audio",
            }, confirm=True)
            check("audio stop applies", stopped.get("ok") and stopped.get("data", {}).get("after", {}).get("playing") is False, stopped)

            audio_bad_player = structured(engine, "runtime.audio", {
                "run_id": run_id, "action": "play", "player": "/root/G89Game/Marker",
            }, confirm=True)
            check("non-player is rejected", audio_bad_player.get("code") == "invalid_params", audio_bad_player)

            anim_state = structured(engine, "runtime.animation", {"run_id": run_id, "action": "state"})
            anim_players = anim_state.get("data", {}).get("players", [])
            anim_data = next((item for item in anim_players if item.get("name") == "Anim"), {})
            check("animation state finds player", bool(anim_data), anim_players)
            check("animation lists Move", "Move" in anim_data.get("animations", []), anim_data)

            anim_args = {"run_id": run_id, "action": "play", "player": "/root/G89Game/Anim", "animation": "Move"}
            anim_dry = structured(engine, "runtime.animation", anim_args, dry_run=True)
            check("animation dry run", anim_dry.get("ok") and anim_dry.get("data", {}).get("would_play") is True, anim_dry)
            anim_denied = structured(engine, "runtime.animation", anim_args)
            check("animation needs confirmation", anim_denied.get("code") == "confirmation_required", anim_denied)
            anim_played = structured(engine, "runtime.animation", anim_args, confirm=True)
            check("animation plays", anim_played.get("ok") and anim_played.get("data", {}).get("after", {}).get("playing") is True, anim_played)
            check("animation name reads back", anim_played.get("data", {}).get("after", {}).get("current_animation") == "Move", anim_played)

            seeked = structured(engine, "runtime.animation", {
                "run_id": run_id, "action": "seek", "player": "/root/G89Game/Anim", "position": 1.0,
            }, confirm=True)
            check("animation seeks", seeked.get("ok") and abs(float(seeked.get("data", {}).get("after", {}).get("position", 0)) - 1.0) < 0.2, seeked)

            anim_stopped = structured(engine, "runtime.animation", {
                "run_id": run_id, "action": "stop", "player": "/root/G89Game/Anim",
            }, confirm=True)
            check("animation stops", anim_stopped.get("ok") and anim_stopped.get("data", {}).get("after", {}).get("playing") is False, anim_stopped)

            anim_missing = structured(engine, "runtime.animation", {
                "run_id": run_id, "action": "play", "player": "/root/G89Game/Anim", "animation": "Nope",
            }, confirm=True)
            check("missing animation is rejected", anim_missing.get("code") == "not_found", anim_missing)

            anim_bad_node = structured(engine, "runtime.animation", {
                "run_id": run_id, "action": "state", "player": "/root/G89Game/Marker",
            })
            check("state does not need player", anim_bad_node.get("ok") is True, anim_bad_node)

            engine.tool("runtime.run", {"action": "query", "run_id": run_id, "stop": True})
    finally:
        shutil.rmtree(root, ignore_errors=True)

    print(f"G89 runtime checks={checks} failures={len(failures)}")
    for failure in failures:
        print(f"FAIL {failure}")
    return 0 if not failures else 1


if __name__ == "__main__":
    raise SystemExit(main())
