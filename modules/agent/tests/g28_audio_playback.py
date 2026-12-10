"""G28 audio playback: list AudioStreamPlayer nodes and control play/seek/stop.

The fixture has plain, 2D and 3D players with an AudioStreamGenerator stream,
plus one player without a stream. The project is copied to a temp directory so
the editor can write its .godot cache outside the checked-in tree.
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


def call(engine: V2Engine, name: str, arguments: dict, *, dry_run: bool = False) -> dict:
    reply = engine.call(
        "tools/call",
        {"name": name, "arguments": arguments, "dry_run": dry_run},
    )
    if "error" in reply:
        return {"code": "rpc_error", "message": str(reply["error"]), "data": {}}
    return reply.get("result", {}).get("structuredContent", {})


def tool(engine: V2Engine, name: str, arguments: dict, *, dry_run: bool = False) -> dict:
    result = call(engine, name, arguments, dry_run=dry_run)
    if result.get("code") != "ok":
        raise RuntimeError(f"{name}: {result.get('code')}: {result.get('message')} {result.get('data')}")
    return result.get("data", {})


def query_players(engine: V2Engine) -> dict:
    return tool(engine, "audio.query", {"include_players": True})


def player_named(snapshot: dict, name: str) -> dict:
    for item in snapshot.get("players", []):
        if str(item.get("node", "")).endswith("/" + name):
            return item
    return {}


def playback(engine: V2Engine, action: str, *, node: str = "/root/Main/Music", **extra: object) -> dict:
    arguments = {"node": node, "action": action}
    arguments.update(extra)
    return tool(engine, "audio.playback", arguments)


root = Path(tempfile.mkdtemp(prefix="g28-audio-playback-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g28-project", project)
    with V2Engine(exe=args.exe, project=project, token="g28") as engine:
        tools = engine.call("tools/list", {})["result"]["tools"]
        names = {tool_entry["name"] for tool_entry in tools}
        check("tools list has audio.playback", "audio.playback" in names, sorted(names))
        check("tools list has at least 59 tools", len(names) >= 59, len(names))

        opened = tool(engine, "scene.open", {"path": "res://g28_scene.tscn"})
        check("scene opens", opened.get("path", "").endswith("g28_scene.tscn"), str(opened))
        version = tool(engine, "scene.query", {"root": "/root/Main", "depth": 1}).get("scene_version")

        snapshot = query_players(engine)
        check("query reports four players", snapshot.get("player_count") == 4, str(snapshot))
        check("query marks players included", snapshot.get("players_included") is True, str(snapshot))
        check("query does not truncate players", snapshot.get("players_truncated") is False, str(snapshot))
        music = player_named(snapshot, "Music")
        check("Music is an AudioStreamPlayer", music.get("class") == "AudioStreamPlayer", str(music))
        check("Music stream path is reported", str(music.get("stream", "")).endswith("tone.tres"), str(music))
        check("Music stream type is reported", music.get("stream_type") == "AudioStreamGenerator", str(music))
        check("Music stream length is numeric", isinstance(music.get("stream_length"), (int, float)), str(music))
        check("Music starts stopped", music.get("playing") is False, str(music))
        check("Music volume is reported", abs(float(music.get("volume_db", 0)) + 4.0) < 0.01, str(music))
        check("Music pitch is reported", abs(float(music.get("pitch_scale", 0)) - 1.25) < 0.01, str(music))
        check("Music bus is reported", music.get("bus") == "Master", str(music))
        check("Ambience is an AudioStreamPlayer2D", player_named(snapshot, "Ambience").get("class") == "AudioStreamPlayer2D", str(snapshot))
        check("Sfx is an AudioStreamPlayer3D", player_named(snapshot, "Sfx").get("class") == "AudioStreamPlayer3D", str(snapshot))
        check("Silent has no stream", player_named(snapshot, "Silent").get("stream") == "", str(snapshot))

        without_players = tool(engine, "audio.query", {})
        check("query omits players by default", "players" not in without_players, str(without_players))
        check("query marks players omitted", without_players.get("players_included") is False, str(without_players))

        dry_play = tool(engine, "audio.playback", {"node": "/root/Main/Music", "action": "play"}, dry_run=True)
        check("play dry run reports would play", dry_play.get("would_play") is True, str(dry_play))
        check("play dry run reports stopped", dry_play.get("playing") is False, str(dry_play))
        check("play dry run marks dry_run", dry_play.get("dry_run") is True, str(dry_play))
        check("play dry run keeps player stopped", player_named(query_players(engine), "Music").get("playing") is False)

        played = playback(engine, "play", position_ms=400)
        check("play applies", played.get("applied") is True, str(played))
        check("play reports playing", played.get("playing") is True, str(played))
        check("play reports action", played.get("action") == "play", str(played))
        check("play echoes requested position", played.get("requested_position_ms") == 400, str(played))

        sought = playback(engine, "seek", position_ms=100)
        check("seek keeps playing", sought.get("playing") is True, str(sought))
        check("seek echoes requested position", sought.get("requested_position_ms") == 100, str(sought))

        dry_stop = tool(engine, "audio.playback", {"node": "/root/Main/Music", "action": "stop"}, dry_run=True)
        check("stop dry run reports would stop", dry_stop.get("would_stop") is True, str(dry_stop))
        check("stop dry run keeps playing", dry_stop.get("playing") is True, str(dry_stop))

        stopped = playback(engine, "stop")
        check("stop applies", stopped.get("applied") is True, str(stopped))
        check("stop reports stopped", stopped.get("playing") is False, str(stopped))

        replay = playback(engine, "play", position_ms=0)
        check("play without offset starts", replay.get("playing") is True, str(replay))
        playback(engine, "stop")

        played_2d = playback(engine, "play", node="/root/Main/Ambience")
        check("2D player plays", played_2d.get("playing") is True and played_2d.get("class") == "AudioStreamPlayer2D", str(played_2d))
        playback(engine, "stop", node="/root/Main/Ambience")
        played_3d = playback(engine, "play", node="/root/Main/Sfx")
        check("3D player plays", played_3d.get("playing") is True and played_3d.get("class") == "AudioStreamPlayer3D", str(played_3d))
        playback(engine, "stop", node="/root/Main/Sfx")

        check(
            "playback does not bump scene version",
            tool(engine, "scene.query", {"root": "/root/Main", "depth": 1}).get("scene_version") == version,
        )

        silent = call(engine, "audio.playback", {"node": "/root/Main/Silent", "action": "play"})
        check("player without stream is rejected", silent.get("code") == "precondition_failed", str(silent))
        check("missing stream reports fix", "AudioStream" in str(silent.get("data", {}).get("fix", "")), str(silent))

        missing = call(engine, "audio.playback", {"node": "/root/Main/Nope", "action": "play"})
        check("missing node is not_found", missing.get("code") == "not_found", str(missing))
        check("missing node reports param", missing.get("data", {}).get("param") == "node", str(missing))

        wrong_class = call(engine, "audio.playback", {"node": "/root/Main", "action": "play"})
        check("non-player node is invalid_params", wrong_class.get("code") == "invalid_params", str(wrong_class))
        check("non-player reports expected class", "AudioStreamPlayer" in str(wrong_class.get("data", {}).get("expected", "")), str(wrong_class))

        bad_action = call(engine, "audio.playback", {"node": "/root/Main/Music", "action": "pause"})
        check("unknown action is invalid_params", bad_action.get("code") == "invalid_params", str(bad_action))
        check("unknown action lists allowed", "play" in bad_action.get("data", {}).get("allowed", []), str(bad_action))

        negative = call(engine, "audio.playback", {"node": "/root/Main/Music", "action": "play", "position_ms": -1})
        check("negative position is rejected", negative.get("code") == "invalid_params", str(negative))

        too_far = call(engine, "audio.playback", {"node": "/root/Main/Music", "action": "play", "position_ms": 86400001})
        check("too large position is rejected", too_far.get("code") == "invalid_params", str(too_far))

        seek_without_position = call(engine, "audio.playback", {"node": "/root/Main/Music", "action": "seek"})
        check("seek without position is rejected", seek_without_position.get("code") == "invalid_params", str(seek_without_position))

        bad_node_type = call(engine, "audio.playback", {"node": 7, "action": "play"})
        check("non-string node is rejected", bad_node_type.get("code") == "invalid_params", str(bad_node_type))

        bad_position_type = call(engine, "audio.playback", {"node": "/root/Main/Music", "action": "play", "position_ms": "100"})
        check("non-int position is rejected", bad_position_type.get("code") == "invalid_params", str(bad_position_type))

        cleaned = query_players(engine)
        check("all players are stopped at the end", all(item.get("playing") is False for item in cleaned.get("players", [])), str(cleaned))
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G28_RESULT passed={passed} failed={failed}")
sys.exit(0 if failed == 0 else 1)
