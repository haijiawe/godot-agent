"""G22 high-level animation playback: play, seek, stop and queue.

The test uses the real editor binary and the external NDJSON bridge. The
fixture is copied to a temp directory so the checked-in scene stays untouched.
Playback is transient: it must not change the scene version or create an undo
entry.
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


def structured_error(engine: V2Engine, name: str, arguments: dict, *, dry_run: bool = False) -> dict:
    reply = engine.call(
        "tools/call",
        {"name": name, "arguments": arguments, "dry_run": dry_run},
    )
    if "error" in reply:
        return {"code": "rpc_error", "message": str(reply["error"])}
    return reply.get("result", {}).get("structuredContent", {})


def query(engine: V2Engine) -> dict:
    return engine.tool("animation.query", {"node": "/root/Main/AnimationPlayer"})["data"]


root = Path(tempfile.mkdtemp(prefix="g22-animation-playback-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g14-project", project)
    with V2Engine(exe=args.exe, project=project, token="g22") as engine:
        opened = engine.tool("scene.open", {"path": "res://g14_scene.tscn"})
        check("scene opens", opened.get("data", {}).get("path", "").endswith("g14_scene.tscn"), str(opened))
        version = engine.tool("scene.query", {"root": "/root/Main", "depth": 1})["data"]["scene_version"]

        initial = query(engine)
        check("initial current is empty", initial["current"] == "" and initial["playing"] is False, str(initial))
        check("initial position is zero", abs(initial["position"]) < 1e-6, str(initial))

        missing_animation = structured_error(
            engine, "animation.playback", {"node": "/root/Main/AnimationPlayer", "action": "play"}
        )
        check("play requires animation", missing_animation.get("code") == "invalid_params", str(missing_animation))
        missing_clip = structured_error(
            engine,
            "animation.playback",
            {"node": "/root/Main/AnimationPlayer", "action": "play", "animation": "does_not_exist"},
        )
        check("unknown clip is not found", missing_clip.get("code") == "not_found", str(missing_clip))
        check(
            "unknown clip lists available",
            "move" in missing_clip.get("data", {}).get("available", []),
            str(missing_clip),
        )

        dry = engine.tool(
            "animation.playback",
            {"node": "/root/Main/AnimationPlayer", "action": "play", "animation": "move"},
            dry_run=True,
        )["data"]
        check("play dry run would play", dry.get("would_play") is True, str(dry))
        check("play dry run reports length", abs(dry.get("length", 0.0) - 1.0) < 1e-6, str(dry))
        check("play dry run does not start", query(engine)["current"] == "", str(query(engine)))

        played = engine.tool(
            "animation.playback",
            {"node": "/root/Main/AnimationPlayer", "action": "play", "animation": "move"},
        )["data"]
        check("play reports played", played.get("played") is True, str(played))
        check("play sets current", played.get("current") == "move", str(played))
        check("play is playing", played.get("playing") is True, str(played))
        check(
            "play leaves scene version",
            engine.tool("scene.query", {"root": "/root/Main", "depth": 1})["data"]["scene_version"] == version,
        )

        seeked = engine.tool(
            "animation.playback",
            {"node": "/root/Main/AnimationPlayer", "action": "seek", "position_ms": 400},
        )["data"]
        check("seek reports seeked", seeked.get("seeked") is True, str(seeked))
        check("seek sets current", seeked.get("current") == "move", str(seeked))
        check("seek position is 0.4", abs(seeked.get("position", -1.0) - 0.4) < 0.02, str(seeked))
        check("seek position_ms is 400", abs(seeked.get("position_ms", -1) - 400) <= 20, str(seeked))

        too_far = structured_error(
            engine,
            "animation.playback",
            {"node": "/root/Main/AnimationPlayer", "action": "seek", "position_ms": 1500},
        )
        check("seek past length is invalid", too_far.get("code") == "invalid_params", str(too_far))
        check("seek error carries max", abs(too_far.get("data", {}).get("max", -1.0) - 1.0) < 1e-6, str(too_far))

        queued = engine.tool(
            "animation.playback",
            {"node": "/root/Main/AnimationPlayer", "action": "queue", "animation": "move"},
        )["data"]
        check("queue reports queued", queued.get("queued") == 1, str(queued))
        check("queue contains move", "move" in queued.get("queue", []), str(queued))

        queue_dry = engine.tool(
            "animation.playback",
            {"node": "/root/Main/AnimationPlayer", "action": "queue", "clear": True},
            dry_run=True,
        )["data"]
        check("queue clear dry run would clear", queue_dry.get("would_clear") is True, str(queue_dry))
        check("queue clear dry run keeps queue", "move" in query(engine)["queue"], str(query(engine)))

        cleared = engine.tool(
            "animation.playback",
            {"node": "/root/Main/AnimationPlayer", "action": "queue", "clear": True},
        )["data"]
        check("queue clear reports cleared", cleared.get("cleared") is True, str(cleared))
        check("queue clear empties queue", cleared.get("queue") == [], str(cleared))

        played_at = engine.tool(
            "animation.playback",
            {"node": "/root/Main/AnimationPlayer", "action": "play", "animation": "move", "position_ms": 250},
        )["data"]
        check("play accepts a start position", abs(played_at.get("position", -1.0) - 0.25) < 0.02, str(played_at))

        stopped = engine.tool(
            "animation.playback",
            {"node": "/root/Main/AnimationPlayer", "action": "stop", "keep_state": True},
        )["data"]
        check("stop reports stopped", stopped.get("stopped") is True, str(stopped))
        check("stop is not playing", stopped.get("playing") is False, str(stopped))
        check("stop keeps prior position", 0.23 <= stopped.get("position_before", -1.0) <= 0.55, str(stopped))
        check(
            "stop clears current clip",
            stopped.get("current") == "" and stopped.get("current_before") == "move",
            str(stopped),
        )

        engine.tool(
            "animation.playback",
            {"node": "/root/Main/AnimationPlayer", "action": "play", "animation": "move"},
        )
        reset = engine.tool(
            "animation.playback",
            {"node": "/root/Main/AnimationPlayer", "action": "stop"},
        )["data"]
        check("stop without keep resets position", abs(reset.get("position", -1.0)) < 1e-6, str(reset))

        bad_action = structured_error(
            engine, "animation.playback", {"node": "/root/Main/AnimationPlayer", "action": "bogus"}
        )
        check("unknown action is invalid", bad_action.get("code") == "invalid_params", str(bad_action))
        bad_node = structured_error(engine, "animation.playback", {"node": "/root/Main/Sprite2D", "action": "stop"})
        check("non player is invalid", bad_node.get("code") == "invalid_params", str(bad_node))
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G22 animation playback: {passed} passed, {failed} failed")
raise SystemExit(1 if failed else 0)
