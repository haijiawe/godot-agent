"""G27 audio-track keys on animation.query/mutate.

The fixture is copied to a temp directory. Two AudioStreamGenerator
resources are written next to the scene so audio keys can be resolved
through ResourceLoader without adding binary assets to the repository.
"""
from __future__ import annotations

import argparse
import json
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


def structured_error(engine: V2Engine, name: str, arguments: dict) -> dict:
    reply = engine.call("tools/call", {"name": name, "arguments": arguments})
    if "error" in reply:
        return {"code": "rpc_error", "message": str(reply["error"])}
    return reply.get("result", {}).get("structuredContent", {})


def find_track(detail: dict, index: int) -> dict:
    for track in detail.get("tracks", []):
        if track.get("index") == index:
            return track
    return {}


def version(engine: V2Engine) -> int:
    return engine.tool("scene.query", {"root": "/root/Main", "depth": 1})["data"]["scene_version"]


def mutate(engine: V2Engine, operations: list[dict]) -> dict:
    return engine.tool(
        "animation.mutate",
        {
            "node": "/root/Main/AnimationPlayer",
            "animation": "move",
            "operations": operations,
            "base_version": version(engine),
        },
    )


AUDIO_1 = """[gd_resource type="AudioStreamGenerator" format=3]

[resource]
mix_rate = 8000.0
buffer_length = 0.1
"""

AUDIO_2 = """[gd_resource type="AudioStreamGenerator" format=3]

[resource]
mix_rate = 16000.0
buffer_length = 0.2
"""

ROOT = Path(tempfile.mkdtemp(prefix="g27-animation-audio-"))
PROJECT = ROOT / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g14-project", PROJECT)
    (PROJECT / "tone.tres").write_text(AUDIO_1, encoding="utf-8")
    (PROJECT / "tone2.tres").write_text(AUDIO_2, encoding="utf-8")
    (PROJECT / "not_audio.tres").write_text("[gd_resource type=\"Resource\" format=3]\n\n[resource]\n", encoding="utf-8")

    with V2Engine(exe=args.exe, project=PROJECT, token="g27") as engine:
        opened = engine.tool("scene.open", {"path": "res://g14_scene.tscn"})
        check("scene opens", opened.get("data", {}).get("path", "").endswith("g14_scene.tscn"), str(opened))

        added = mutate(
            engine,
            [{
                "op": "track.add",
                "type": "audio",
                "use_blend": False,
                "keys": [{"time": 0.2, "stream": "res://tone.tres", "start_offset": 0.05, "end_offset": 0.3}],
            }],
        )
        check("audio track adds", added["data"]["summary"]["tracks_added"] == 1, str(added))
        check("audio track is undoable", added["data"]["undo_recorded"] is True, str(added))

        detail = engine.tool("animation.query", {"node": "/root/Main/AnimationPlayer", "animation": "move"})["data"]["animation"]
        audio = find_track(detail, 1)
        check("audio track type", audio.get("type") == "audio", str(audio))
        check("audio track has empty path", audio.get("path") == "", str(audio))
        check("audio track defaults use_blend false", audio.get("use_blend") is False, str(audio))
        check("audio track key count", audio.get("key_count") == 1, str(audio))
        key = (audio.get("keys") or [{}])[0]
        check("audio key time", abs(key.get("time", -1.0) - 0.2) < 1e-6, str(key))
        check("audio key stream path", key.get("value", {}).get("stream") == "res://tone.tres", str(key))
        check("audio key stream type", key.get("value", {}).get("stream_type") == "AudioStreamGenerator", str(key))
        check("audio key start offset", abs(key.get("value", {}).get("start_offset", -1.0) - 0.05) < 1e-6, str(key))
        check("audio key end offset", abs(key.get("value", {}).get("end_offset", -1.0) - 0.3) < 1e-6, str(key))

        blended = mutate(engine, [{"op": "track.update", "track": 1, "use_blend": True}])
        check("audio track update is undoable", blended["data"]["undo_recorded"] is True, str(blended))
        blended_detail = engine.tool("animation.query", {"node": "/root/Main/AnimationPlayer", "animation": "move"})["data"]["animation"]
        check("audio track use_blend reads true", find_track(blended_detail, 1).get("use_blend") is True, str(blended_detail))

        inserted = mutate(
            engine,
            [{"op": "key.insert", "track": 1, "keys": [{"time": 0.5, "stream": "res://tone2.tres", "start_offset": 0.1, "end_offset": 0.2}]}],
        )
        check("audio key inserts", inserted["data"]["summary"]["keys_inserted"] == 1, str(inserted))
        inserted_detail = engine.tool("animation.query", {"node": "/root/Main/AnimationPlayer", "animation": "move"})["data"]["animation"]
        inserted_track = find_track(inserted_detail, 1)
        check("audio track has two keys", inserted_track.get("key_count") == 2, str(inserted_track))
        second = inserted_track.get("keys", [{}, {}])[1]
        check("second audio key stream", second.get("value", {}).get("stream") == "res://tone2.tres", str(second))
        check("second audio key offsets", abs(second.get("value", {}).get("start_offset", -1.0) - 0.1) < 1e-6 and abs(second.get("value", {}).get("end_offset", -1.0) - 0.2) < 1e-6, str(second))

        updated = mutate(
            engine,
            [{"op": "key.update", "track": 1, "key": 0, "value": {"stream": "res://tone2.tres", "start_offset": 0.02, "end_offset": 0.4}}],
        )
        check("audio key updates", updated["data"]["summary"]["keys_updated"] == 1, str(updated))
        updated_detail = engine.tool("animation.query", {"node": "/root/Main/AnimationPlayer", "animation": "move"})["data"]["animation"]
        first = find_track(updated_detail, 1).get("keys", [{}])[0]
        check("audio key stream updates", first.get("value", {}).get("stream") == "res://tone2.tres", str(first))
        check("audio key offsets update", abs(first.get("value", {}).get("start_offset", -1.0) - 0.02) < 1e-6 and abs(first.get("value", {}).get("end_offset", -1.0) - 0.4) < 1e-6, str(first))

        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        undone = engine.tool("animation.query", {"node": "/root/Main/AnimationPlayer", "animation": "move"})["data"]["animation"]
        undone_first = find_track(undone, 1).get("keys", [{}])[0]
        check("undo restores audio key stream", undone_first.get("value", {}).get("stream") == "res://tone.tres", str(undone_first))
        check("undo restores audio key offsets", abs(undone_first.get("value", {}).get("start_offset", -1.0) - 0.05) < 1e-6, str(undone_first))
        engine.tool("editor.undo", {"mode": "redo", "steps": 1, "agent_only": True})
        redone = engine.tool("animation.query", {"node": "/root/Main/AnimationPlayer", "animation": "move"})["data"]["animation"]
        redone_first = find_track(redone, 1).get("keys", [{}])[0]
        check("redo reapplies audio key stream", redone_first.get("value", {}).get("stream") == "res://tone2.tres", str(redone_first))

        engine.tool(
            "scene.save",
            {"path": "res://g27_saved.tscn", "overwrite": False},
            confirm=True,
        )
        engine.tool("scene.open", {"path": "res://g27_saved.tscn"})
        saved = engine.tool("animation.query", {"node": "/root/Main/AnimationPlayer", "animation": "move"})["data"]["animation"]
        saved_track = find_track(saved, 1)
        check("saved scene keeps audio track", saved_track.get("type") == "audio" and saved_track.get("key_count") == 2, str(saved_track))
        check("saved scene keeps use_blend", saved_track.get("use_blend") is True, str(saved_track))
        saved_first = saved_track.get("keys", [{}])[0]
        check("saved scene keeps audio stream", saved_first.get("value", {}).get("stream") == "res://tone2.tres", str(saved_first))
        check("saved scene keeps audio offsets", abs(saved_first.get("value", {}).get("start_offset", -1.0) - 0.02) < 1e-6 and abs(saved_first.get("value", {}).get("end_offset", -1.0) - 0.4) < 1e-6, str(saved_first))

        missing = structured_error(
            engine,
            "animation.mutate",
            {
                "node": "/root/Main/AnimationPlayer",
                "animation": "move",
                "operations": [{"op": "key.insert", "track": 1, "keys": [{"time": 0.9, "stream": "res://missing.tres"}]}],
                "base_version": version(engine),
            },
        )
        check("missing audio stream is invalid", missing.get("code") == "invalid_params" and "not found" in missing.get("data", {}).get("reason", ""), str(missing))

        wrong_type = structured_error(
            engine,
            "animation.mutate",
            {
                "node": "/root/Main/AnimationPlayer",
                "animation": "move",
                "operations": [{"op": "key.insert", "track": 1, "keys": [{"time": 0.9, "stream": "res://not_audio.tres"}]}],
                "base_version": version(engine),
            },
        )
        check("non-audio stream is invalid", wrong_type.get("code") == "invalid_params" and "not an AudioStream" in wrong_type.get("data", {}).get("reason", ""), str(wrong_type))

        negative = structured_error(
            engine,
            "animation.mutate",
            {
                "node": "/root/Main/AnimationPlayer",
                "animation": "move",
                "operations": [{"op": "key.insert", "track": 1, "keys": [{"time": 0.9, "stream": "res://tone.tres", "start_offset": -0.1}]}],
                "base_version": version(engine),
            },
        )
        check("negative audio offset is invalid", negative.get("code") == "invalid_params" and "start_offset" in negative.get("data", {}).get("reason", ""), str(negative))

        reversed_offsets = structured_error(
            engine,
            "animation.mutate",
            {
                "node": "/root/Main/AnimationPlayer",
                "animation": "move",
                "operations": [{"op": "key.insert", "track": 1, "keys": [{"time": 0.9, "stream": "res://tone.tres", "start_offset": 0.5, "end_offset": 0.2}]}],
                "base_version": version(engine),
            },
        )
        check("reversed audio offsets are invalid", reversed_offsets.get("code") == "invalid_params" and "end_offset" in reversed_offsets.get("data", {}).get("reason", ""), str(reversed_offsets))

        wrong_blend = structured_error(
            engine,
            "animation.mutate",
            {
                "node": "/root/Main/AnimationPlayer",
                "animation": "move",
                "operations": [{"op": "track.update", "track": 0, "use_blend": True}],
                "base_version": version(engine),
            },
        )
        check("use_blend on value track is invalid", wrong_blend.get("code") == "invalid_params" and "audio" in wrong_blend.get("message", ""), str(wrong_blend))

        removed = mutate(engine, [{"op": "track.remove", "track": 1}])
        check("audio track removes", removed["data"]["summary"]["tracks_removed"] == 1, str(removed))
        removed_detail = engine.tool("animation.query", {"node": "/root/Main/AnimationPlayer", "animation": "move"})["data"]["animation"]
        check("audio track is gone", removed_detail.get("track_count") == 1, str(removed_detail))
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        restored = engine.tool("animation.query", {"node": "/root/Main/AnimationPlayer", "animation": "move"})["data"]["animation"]
        check("undo restores audio track", find_track(restored, 1).get("type") == "audio", str(restored))
finally:
    shutil.rmtree(ROOT, ignore_errors=True)

print(f"\nG27: {passed} passed / {failed} failed")
sys.exit(1 if failed else 0)
