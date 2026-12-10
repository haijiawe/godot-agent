"""G14 high-level animation tools: query, batch mutation, undo/redo, persistence.

The test uses the real editor binary and the external NDJSON bridge. The
fixture is copied to a temp directory so scene.save can be exercised without
touching the checked-in scene.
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


def structured_error(engine: V2Engine, name: str, arguments: dict, *, dry_run: bool = False) -> dict:
    reply = engine.call(
        "tools/call",
        {"name": name, "arguments": arguments, "dry_run": dry_run},
    )
    if "error" in reply:
        return {"code": "rpc_error", "message": str(reply["error"])}
    return reply.get("result", {}).get("structuredContent", {})


def find_track(detail: dict, index: int) -> dict:
    for track in detail.get("tracks", []):
        if track.get("index") == index:
            return track
    return {}


root = Path(tempfile.mkdtemp(prefix="g14-animation-test-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g14-project", project)
    with V2Engine(exe=args.exe, project=project, token="g14") as engine:
        opened = engine.tool("scene.open", {"path": "res://g14_scene.tscn"})
        check("scene opens", opened.get("data", {}).get("path", "").endswith("g14_scene.tscn"), str(opened))
        version = engine.tool("scene.query", {"root": "/root/Main", "depth": 1})["data"]["scene_version"]

        listed = engine.tool("animation.query", {"node": "/root/Main/AnimationPlayer"})
        check("animation query lists move", [item["name"] for item in listed["data"]["animations"]] == ["move"], str(listed))
        check("animation query list is not truncated", listed["data"]["animations_truncated"] is False, str(listed))
        check("animation query returns logical node", listed["data"]["node"] == "/root/Main/AnimationPlayer", str(listed))
        check("animation query scene version", listed["data"]["scene_version"] == version, str(listed))

        detail = engine.tool(
            "animation.query",
            {"node": "/root/Main/AnimationPlayer", "animation": "move", "include_keys": True},
        )["data"]["animation"]
        check("move has one track", detail["track_count"] == 1 and len(detail["tracks"]) == 1, str(detail))
        track0 = find_track(detail, 0)
        check("track is value", track0.get("type") == "value", str(track0))
        check("track path is sprite position", track0.get("path") == "Sprite2D:position", str(track0))
        check("track has two keys", track0.get("key_count") == 2 and len(track0.get("keys", [])) == 2, str(track0))
        check("first key time zero", track0["keys"][0]["time"] == 0.0, str(track0))

        operations = [
            {"op": "set", "length": 2.0, "loop_mode": "linear"},
            {
                "op": "track.add",
                "type": "position",
                "path": "Sprite2D:position",
                "interpolation": "cubic",
                "keys": [
                    {"time": 0.0, "value": [0.0, 0.0, 0.0]},
                    {"time": 2.0, "value": [100.0, 0.0, 0.0]},
                ],
            },
            {"op": "key.insert", "track": 1, "keys": [{"time": 1.0, "value": [50.0, 0.0, 0.0]}]},
        ]
        dry = engine.tool(
            "animation.mutate",
            {"node": "/root/Main/AnimationPlayer", "animation": "move", "operations": operations, "base_version": version},
            dry_run=True,
        )
        check("mutation dry run would create no clip", dry["data"].get("created") is False, str(dry))
        check("mutation dry run reports two tracks", dry["data"]["summary"]["track_count"] == 2, str(dry))
        check("mutation dry run reports one track added", dry["data"]["summary"]["tracks_added"] == 1, str(dry))
        unchanged = engine.tool("animation.query", {"node": "/root/Main/AnimationPlayer", "animation": "move"})["data"]["animation"]
        check("dry run did not change length", unchanged["length"] == 1.0, str(unchanged))
        check("dry run did not add track", unchanged["track_count"] == 1, str(unchanged))

        mutated = engine.tool(
            "animation.mutate",
            {"node": "/root/Main/AnimationPlayer", "animation": "move", "operations": operations, "base_version": version},
        )["data"]
        check("mutation reports undo seq", mutated.get("undo_seq", 0) > 0, str(mutated))
        check("mutation reports two tracks", mutated["summary"]["track_count"] == 2, str(mutated))
        check("mutation reports three keys", mutated["summary"]["keys_inserted"] == 3, str(mutated))

        changed = engine.tool("animation.query", {"node": "/root/Main/AnimationPlayer", "animation": "move"})["data"]["animation"]
        check("mutation set length", changed["length"] == 2.0, str(changed))
        check("mutation set loop mode", changed["loop_mode"] == "linear", str(changed))
        check("mutation added position track", find_track(changed, 1).get("type") == "position", str(changed))
        check("mutation inserted three keys", find_track(changed, 1).get("key_count") == 3, str(changed))
        key_times = [key["time"] for key in find_track(changed, 1).get("keys", [])]
        check("mutation keys sorted", key_times == [0.0, 1.0, 2.0], str(key_times))
        check("mutation key value is vector3", find_track(changed, 1)["keys"][1]["value"] == [50.0, 0.0, 0.0], str(find_track(changed, 1)))

        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        undone = engine.tool("animation.query", {"node": "/root/Main/AnimationPlayer", "animation": "move"})["data"]["animation"]
        check("undo restores length", undone["length"] == 1.0, str(undone))
        check("undo removes added track", undone["track_count"] == 1, str(undone))
        check("undo keeps original keys", find_track(undone, 0).get("key_count") == 2, str(undone))

        engine.tool("editor.undo", {"mode": "redo", "steps": 1, "agent_only": True})
        redone = engine.tool("animation.query", {"node": "/root/Main/AnimationPlayer", "animation": "move"})["data"]["animation"]
        check("redo restores length", redone["length"] == 2.0, str(redone))
        check("redo restores added track", redone["track_count"] == 2, str(redone))
        check("redo restores keys", find_track(redone, 1).get("key_count") == 3, str(redone))

        key_ops = [
            {"op": "key.update", "track": 1, "key": 1, "value": [55.0, 5.0, 0.0], "transition": 0.5},
            {"op": "key.remove", "track": 1, "key": 2},
        ]
        key_mutated = engine.tool(
            "animation.mutate",
            {"node": "/root/Main/AnimationPlayer", "animation": "move", "operations": key_ops},
        )["data"]
        check("key update reports one updated", key_mutated["summary"]["keys_updated"] == 1, str(key_mutated))
        check("key remove reports one removed", key_mutated["summary"]["keys_removed"] == 1, str(key_mutated))
        key_detail = engine.tool("animation.query", {"node": "/root/Main/AnimationPlayer", "animation": "move"})["data"]["animation"]
        check("key update changes value", find_track(key_detail, 1)["keys"][1]["value"] == [55.0, 5.0, 0.0], str(find_track(key_detail, 1)))
        check("key update changes transition", abs(find_track(key_detail, 1)["keys"][1]["transition"] - 0.5) < 1e-6, str(find_track(key_detail, 1)))
        check("key remove drops last key", find_track(key_detail, 1)["key_count"] == 2, str(find_track(key_detail, 1)))
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        key_undone = engine.tool("animation.query", {"node": "/root/Main/AnimationPlayer", "animation": "move"})["data"]["animation"]
        check("key undo restores count", find_track(key_undone, 1)["key_count"] == 3, str(find_track(key_undone, 1)))
        check("key undo restores value", find_track(key_undone, 1)["keys"][1]["value"] == [50.0, 0.0, 0.0], str(find_track(key_undone, 1)))
        engine.tool("editor.undo", {"mode": "redo", "steps": 1, "agent_only": True})
        key_redone = engine.tool("animation.query", {"node": "/root/Main/AnimationPlayer", "animation": "move"})["data"]["animation"]
        check("key redo restores count", find_track(key_redone, 1)["key_count"] == 2, str(find_track(key_redone, 1)))

        create_ops = [
            {"op": "create", "length": 3.0, "loop_mode": "pingpong"},
            {"op": "track.add", "type": "scale", "path": "Sprite2D:scale", "keys": [{"time": 0.0, "value": [1.0, 1.0, 1.0]}]},
        ]
        created = engine.tool(
            "animation.mutate",
            {"node": "/root/Main/AnimationPlayer", "animation": "run", "operations": create_ops},
        )["data"]
        check("create reports created", created.get("created") is True, str(created))
        run = engine.tool("animation.query", {"node": "/root/Main/AnimationPlayer", "animation": "run"})["data"]["animation"]
        check("create has scale track", run["track_count"] == 1 and find_track(run, 0).get("type") == "scale", str(run))
        check("create length is three", run["length"] == 3.0 and run["loop_mode"] == "pingpong", str(run))

        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        missing = structured_error(engine, "animation.query", {"node": "/root/Main/AnimationPlayer", "animation": "run"})
        check("undo removes created animation", missing.get("code") == "not_found", str(missing))
        engine.tool("editor.undo", {"mode": "redo", "steps": 1, "agent_only": True})
        run_again = engine.tool("animation.query", {"node": "/root/Main/AnimationPlayer", "animation": "run"})["data"]["animation"]
        check("redo restores created animation", run_again["track_count"] == 1, str(run_again))

        deleted = engine.tool(
            "animation.mutate",
            {"node": "/root/Main/AnimationPlayer", "animation": "move", "operations": [{"op": "delete"}]},
        )["data"]
        check("delete reports deleted", deleted.get("deleted") is True, str(deleted))
        list_after_delete = engine.tool("animation.query", {"node": "/root/Main/AnimationPlayer"})["data"]["animations"]
        check("delete removes move", [item["name"] for item in list_after_delete] == ["run"], str(list_after_delete))
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        list_after_undo = engine.tool("animation.query", {"node": "/root/Main/AnimationPlayer"})["data"]["animations"]
        check("undo restores deleted move", "move" in [item["name"] for item in list_after_undo], str(list_after_undo))

        extra_ops = [
            {"op": "create", "length": 0.75},
            {"op": "track.add", "type": "value", "path": "Sprite2D:visible", "keys": [{"time": 0.0, "value": True}]},
        ]
        extra = engine.tool(
            "animation.mutate",
            {"node": "/root/Main/AnimationPlayer", "animation": "extra/jump", "operations": extra_ops},
        )["data"]
        check("create in new library", extra.get("created") is True, str(extra))
        extra_detail = engine.tool("animation.query", {"node": "/root/Main/AnimationPlayer", "animation": "extra/jump"})["data"]["animation"]
        check("new library clip is readable", extra_detail["library"] == "extra" and extra_detail["track_count"] == 1, str(extra_detail))
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        extra_missing = structured_error(engine, "animation.query", {"node": "/root/Main/AnimationPlayer", "animation": "extra/jump"})
        check("undo removes created library clip", extra_missing.get("code") == "not_found", str(extra_missing))
        engine.tool("editor.undo", {"mode": "redo", "steps": 1, "agent_only": True})
        extra_again = engine.tool("animation.query", {"node": "/root/Main/AnimationPlayer", "animation": "extra/jump"})["data"]["animation"]
        check("redo restores new library clip", extra_again["track_count"] == 1, str(extra_again))
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})

        variety_ops = [
            {"op": "create", "length": 2.0},
            {
                "op": "track.add",
                "type": "rotation",
                "path": "Sprite2D:rotation",
                "keys": [
                    {"time": 0.0, "value": [0.0, 0.0, 0.0, 1.0]},
                    {"time": 2.0, "value": [0.0, 0.0, 1.0, 0.0]},
                ],
            },
            {
                "op": "track.add",
                "type": "method",
                "path": "Sprite2D:set_visible",
                "keys": [{"time": 0.0, "method": "set_visible", "args": [True]}],
            },
            {
                "op": "track.add",
                "type": "bezier",
                "path": "Sprite2D:modulate:a",
                "keys": [{"time": 0.0, "value": 1.0, "in_handle": [0.0, 0.0], "out_handle": [0.1, 0.0]}],
            },
        ]
        variety = engine.tool(
            "animation.mutate",
            {"node": "/root/Main/AnimationPlayer", "animation": "variety", "operations": variety_ops},
        )["data"]
        check("variety creates three tracks", variety["summary"]["track_count"] == 3, str(variety))
        variety_detail = engine.tool("animation.query", {"node": "/root/Main/AnimationPlayer", "animation": "variety"})["data"]["animation"]
        check("variety rotation keys", find_track(variety_detail, 0).get("type") == "rotation", str(variety_detail))
        check("variety method keys", find_track(variety_detail, 1).get("keys", [{}])[0].get("value", {}).get("method") == "set_visible", str(variety_detail))
        bezier_value = find_track(variety_detail, 2).get("keys", [{}])[0].get("value")
        check(
            "variety bezier keys",
            isinstance(bezier_value, list)
            and len(bezier_value) == 5
            and abs(bezier_value[0] - 1.0) < 1e-6
            and abs(bezier_value[3] - 0.1) < 1e-6,
            str(variety_detail),
        )
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})

        engine.tool(
            "scene.save",
            {"path": "res://g14_saved.tscn", "overwrite": False},
            confirm=True,
        )
        engine.tool("scene.open", {"path": "res://g14_saved.tscn"})
        saved = engine.tool("animation.query", {"node": "/root/Main/AnimationPlayer", "animation": "run"})["data"]["animation"]
        check("saved scene keeps run", saved["track_count"] == 1 and saved["length"] == 3.0, str(saved))
        saved_move = engine.tool("animation.query", {"node": "/root/Main/AnimationPlayer", "animation": "move"})["data"]["animation"]
        check("saved scene keeps move", saved_move["track_count"] == 2, str(saved_move))

        engine.tool("scene.open", {"path": "res://g14_empty.tscn"})
        empty_list = engine.tool("animation.query", {"node": "/root/Main/AnimationPlayer"})["data"]["animations"]
        check("empty player has no animations", empty_list == [], str(empty_list))
        empty_created = engine.tool(
            "animation.mutate",
            {"node": "/root/Main/AnimationPlayer", "animation": "idle", "operations": [{"op": "create", "length": 1.5}]},
        )["data"]
        check("create default library clip", empty_created.get("created") is True, str(empty_created))
        empty_detail = engine.tool("animation.query", {"node": "/root/Main/AnimationPlayer", "animation": "idle"})["data"]["animation"]
        check("default library clip readable", empty_detail["library"] == "" and empty_detail["length"] == 1.5, str(empty_detail))
        engine.tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": True})
        empty_after_undo = engine.tool("animation.query", {"node": "/root/Main/AnimationPlayer"})["data"]["animations"]
        check("undo removes default library", empty_after_undo == [], str(empty_after_undo))
        engine.tool("editor.undo", {"mode": "redo", "steps": 1, "agent_only": True})
        empty_again = engine.tool("animation.query", {"node": "/root/Main/AnimationPlayer", "animation": "idle"})["data"]["animation"]
        check("redo restores default library clip", empty_again["track_count"] == 0, str(empty_again))

        engine.tool("scene.open", {"path": "res://g14_scene.tscn"})
        current_version = engine.tool("scene.query", {"root": "/root/Main", "depth": 1})["data"]["scene_version"]
        wrong_node = structured_error(engine, "animation.query", {"node": "/root/Main/Sprite2D"})
        check("non player is invalid", wrong_node.get("code") == "invalid_params", str(wrong_node))
        missing_clip = structured_error(
            engine,
            "animation.mutate",
            {"node": "/root/Main/AnimationPlayer", "animation": "does_not_exist", "operations": []},
        )
        check("missing clip is not found", missing_clip.get("code") == "not_found", str(missing_clip))
        bad_version = structured_error(
            engine,
            "animation.mutate",
            {"node": "/root/Main/AnimationPlayer", "animation": "move", "operations": [], "base_version": current_version + 1},
        )
        check("bad base version is conflict", bad_version.get("code") == "conflict", str(bad_version))
        bad_track = structured_error(
            engine,
            "animation.mutate",
            {"node": "/root/Main/AnimationPlayer", "animation": "move", "operations": [{"op": "track.remove", "track": 99}]},
        )
        check("bad track index is not found", bad_track.get("code") == "not_found", str(bad_track))
        bad_type = structured_error(
            engine,
            "animation.mutate",
            {"node": "/root/Main/AnimationPlayer", "animation": "move", "operations": [{"op": "track.add", "type": "bogus", "path": "Sprite2D:position"}]},
        )
        check("bad track type is invalid", bad_type.get("code") == "invalid_params", str(bad_type))
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G14 animation: {passed} passed, {failed} failed")
raise SystemExit(1 if failed else 0)
