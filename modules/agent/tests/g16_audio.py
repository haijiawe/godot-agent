"""G16 high-level audio tools: query, batch bus/effect mutation, layout save/load.

The fixture is copied to a temp directory so layout files and project.godot are
written outside the checked-in tree. No main scene is needed: audio buses are
process state and the external bridge is enough to drive them.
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


def structured_error(
    engine: V2Engine,
    name: str,
    arguments: dict,
    *,
    dry_run: bool = False,
    confirm: bool = False,
) -> dict:
    params = {"name": name, "arguments": arguments, "dry_run": dry_run}
    if confirm:
        params["confirm"] = True
    reply = engine.call("tools/call", params)
    if "error" in reply:
        return {"code": "rpc_error", "message": str(reply["error"])}
    return reply.get("result", {}).get("structuredContent", {})


def audio_query(engine: V2Engine, **extra: object) -> dict:
    return engine.tool("audio.query", dict(extra))["data"]


def bus_by_name(query: dict, name: str) -> dict:
    for bus in query.get("buses", []):
        if bus.get("name") == name:
            return bus
    return {}


def effect_by_index(bus: dict, index: int) -> dict:
    for effect in bus.get("effects", []):
        if effect.get("index") == index:
            return effect
    return {}


def mutate(engine: V2Engine, operations: list[dict], *, dry_run: bool = False) -> dict:
    return engine.tool("audio.mutate", {"operations": operations}, dry_run=dry_run)


root = Path(tempfile.mkdtemp(prefix="g16-audio-test-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g16-project", project)
    with V2Engine(exe=args.exe, project=project, token="g16") as engine:
        tools = engine.call("tools/list", {})["result"]["tools"]
        names = {tool["name"] for tool in tools}
        check("tools list has audio.query", "audio.query" in names, sorted(names))
        check("tools list has audio.mutate", "audio.mutate" in names, sorted(names))
        check("audio.query covers layout save/load", "audio.layout" not in names, sorted(names))
        check("tools list has at least 59 tools", len(names) >= 59, len(names))

        initial = audio_query(engine)
        check("query bus count starts at one", initial["bus_count"] == 1, str(initial))
        check("query has Master", initial["buses"][0]["name"] == "Master", str(initial))
        check("Master index is zero", initial["buses"][0]["index"] == 0, str(initial))
        check("Master volume is zero", initial["buses"][0]["volume_db"] == 0.0, str(initial))
        check("Master has no effects", initial["buses"][0]["effect_count"] == 0, str(initial))
        check("Master effects not truncated", initial["buses"][0]["effects_truncated"] is False, str(initial))
        check("query reports default layout", isinstance(initial["default_layout"], str), str(initial))

        without_effects = audio_query(engine, include_effects=False)
        check("query can omit effects", "effects" not in without_effects["buses"][0], str(without_effects))
        check("query marks effects omitted", without_effects["buses"][0]["effects_included"] is False, str(without_effects))

        dry = mutate(engine, [{"op": "bus.create", "name": "Music"}], dry_run=True)["data"]
        check("dry run previews bus", dry["bus_count"] == 2, str(dry))
        check("dry run lists Music", "Music" in dry["buses"], str(dry))
        check("dry run marks changed", dry["changed"] is True, str(dry))
        check("dry run marks would_apply", dry["would_apply"] is True, str(dry))
        check("dry run never records undo", dry["undo_recorded"] is False, str(dry))
        check("dry run leaves live buses", audio_query(engine)["bus_count"] == 1, str(audio_query(engine)))

        created = mutate(
            engine,
            [
                {"op": "bus.create", "name": "Music"},
                {"op": "bus.set", "bus": "Music", "volume_db": -6, "mute": True},
                {"op": "effect.add", "bus": "Music", "type": "AudioEffectReverb", "enabled": False},
            ],
        )["data"]
        check("batch create applies", created["applied"] is True, str(created))
        check("batch bus count is two", created["bus_count"] == 2, str(created))
        check("batch effect count is one", created["effect_count"] == 1, str(created))
        check("batch changed flag", created["changed"] is True, str(created))
        check("batch never records undo", created["undo_recorded"] is False, str(created))

        query = audio_query(engine)
        music = bus_by_name(query, "Music")
        check("Music exists after batch", music != {}, str(query))
        check("Music volume applied", music.get("volume_db") == -6.0, str(music))
        check("Music mute applied", music.get("mute") is True, str(music))
        check("Music solo defaults false", music.get("solo") is False, str(music))
        check("Music bypass defaults false", music.get("bypass") is False, str(music))
        check("Music effect count applied", music.get("effect_count") == 1, str(music))
        reverb = effect_by_index(music, 0)
        check("Music effect type applied", reverb.get("type") == "AudioEffectReverb", str(reverb))
        check("Music effect starts disabled", reverb.get("enabled") is False, str(reverb))

        updated = mutate(
            engine,
            [
                {"op": "effect.set", "bus": "Music", "effect": 0, "enabled": True},
                {"op": "bus.set", "bus": "Music", "solo": True, "bypass": True},
            ],
        )["data"]
        check("effect set applies", updated["changed"] is True, str(updated))
        music = bus_by_name(audio_query(engine), "Music")
        check("effect enabled after set", effect_by_index(music, 0).get("enabled") is True, str(music))
        check("solo applied", music.get("solo") is True, str(music))
        check("bypass applied", music.get("bypass") is True, str(music))
        check("volume preserved after update", music.get("volume_db") == -6.0, str(music))

        noop = mutate(engine, [{"op": "bus.set", "bus": "Music", "volume_db": -6}])["data"]
        check("no-op batch reports unchanged", noop["changed"] is False, str(noop))
        check("no-op batch still applied", noop["applied"] is True, str(noop))

        removed = mutate(engine, [{"op": "effect.remove", "bus": "Music", "effect": 0}])["data"]
        check("effect remove reports change", removed["changed"] is True, str(removed))
        music = bus_by_name(audio_query(engine), "Music")
        check("effect removed", music.get("effect_count") == 0, str(music))

        deleted = mutate(engine, [{"op": "bus.delete", "bus": "Music"}])["data"]
        check("bus delete reports change", deleted["changed"] is True, str(deleted))
        query = audio_query(engine)
        check("bus delete leaves Master only", query["bus_count"] == 1, str(query))
        check("deleted bus is gone", bus_by_name(query, "Music") == {}, str(query))

        unknown_bus = structured_error(
            engine, "audio.mutate", {"operations": [{"op": "bus.set", "bus": "Nope", "volume_db": 0}]}
        )
        check("unknown bus is not_found", unknown_bus.get("code") == "not_found", str(unknown_bus))
        check("unknown bus reports param", unknown_bus.get("data", {}).get("param") == "bus", str(unknown_bus))
        check("unknown bus reports index", unknown_bus.get("data", {}).get("operation_index") == 0, str(unknown_bus))
        check("unknown bus lists available", "Master" in unknown_bus.get("data", {}).get("available", []), str(unknown_bus))

        duplicate = structured_error(
            engine, "audio.mutate", {"operations": [{"op": "bus.create", "name": "Master"}]}
        )
        check("duplicate bus is conflict", duplicate.get("code") == "conflict", str(duplicate))
        check("duplicate bus reports existing index", duplicate.get("data", {}).get("existing_index") == 0, str(duplicate))

        delete_master = structured_error(
            engine, "audio.mutate", {"operations": [{"op": "bus.delete", "bus": "Master"}]}
        )
        check("delete Master is rejected", delete_master.get("code") == "invalid_params", str(delete_master))
        check("delete Master names the rule", "Master" in delete_master.get("message", ""), str(delete_master))

        empty = structured_error(engine, "audio.mutate", {"operations": []})
        check("empty operations rejected", empty.get("code") == "invalid_params", str(empty))

        too_many = structured_error(
            engine,
            "audio.mutate",
            {"operations": [{"op": "bus.set", "bus": "Master", "volume_db": 0}] * 65},
        )
        check("operation limit rejected", too_many.get("code") == "too_large", str(too_many))
        check("operation limit reports count", too_many.get("data", {}).get("count") == 65, str(too_many))

        unknown_op = structured_error(
            engine, "audio.mutate", {"operations": [{"op": "bus.rename", "bus": "Master"}]}
        )
        check("unknown operation rejected", unknown_op.get("code") == "invalid_params", str(unknown_op))
        check("unknown operation lists allowed", "bus.create" in unknown_op.get("data", {}).get("allowed", []), str(unknown_op))

        no_fields = structured_error(
            engine, "audio.mutate", {"operations": [{"op": "bus.set", "bus": "Master"}]}
        )
        check("bus.set without fields rejected", no_fields.get("code") == "invalid_params", str(no_fields))
        check("bus.set reports missing field", no_fields.get("data", {}).get("param") == "volume_db", str(no_fields))

        bad_volume = structured_error(
            engine, "audio.mutate", {"operations": [{"op": "bus.set", "bus": "Master", "volume_db": 24.1}]}
        )
        check("volume range rejected", bad_volume.get("code") == "invalid_params", str(bad_volume))

        long_name = structured_error(
            engine, "audio.mutate", {"operations": [{"op": "bus.create", "name": "x" * 65}]}
        )
        check("long bus name rejected", long_name.get("code") == "invalid_params", str(long_name))

        bad_type = structured_error(
            engine,
            "audio.mutate",
            {"operations": [{"op": "effect.add", "bus": "Master", "type": "AudioEffectDoesNotExist"}]},
        )
        check("unknown effect type rejected", bad_type.get("code") == "invalid_params", str(bad_type))
        check("unknown effect reports type", bad_type.get("data", {}).get("param") == "type", str(bad_type))

        bad_effect_index = structured_error(
            engine,
            "audio.mutate",
            {"operations": [{"op": "effect.remove", "bus": "Master", "effect": 0}]},
        )
        check("effect index rejected", bad_effect_index.get("code") == "invalid_params", str(bad_effect_index))
        check("effect index reports count", bad_effect_index.get("data", {}).get("count") == 0, str(bad_effect_index))

        missing_enabled = structured_error(
            engine,
            "audio.mutate",
            {"operations": [{"op": "effect.set", "bus": "Master", "effect": 0}]},
        )
        check("effect.set without enabled rejected", missing_enabled.get("code") == "invalid_params", str(missing_enabled))

        bad_element = structured_error(engine, "audio.mutate", {"operations": ["bus.create"]})
        check("non-object operation rejected", bad_element.get("code") == "invalid_params", str(bad_element))
        check("non-object reports index", bad_element.get("data", {}).get("operation_index") == 0, str(bad_element))

        duplicate_in_batch = structured_error(
            engine,
            "audio.mutate",
            {"operations": [{"op": "bus.create", "name": "Twice"}, {"op": "bus.create", "name": "Twice"}]},
        )
        check("duplicate in batch rejected", duplicate_in_batch.get("code") == "conflict", str(duplicate_in_batch))
        check("duplicate in batch reports second", duplicate_in_batch.get("data", {}).get("operation_index") == 1, str(duplicate_in_batch))
        check("failed batch leaves no bus", bus_by_name(audio_query(engine), "Twice") == {}, str(audio_query(engine)))

        atomic = structured_error(
            engine,
            "audio.mutate",
            {
                "operations": [
                    {"op": "bus.create", "name": "Atomic"},
                    {"op": "effect.add", "bus": "Atomic", "type": "AudioEffectNope"},
                ]
            },
        )
        check("invalid later operation fails batch", atomic.get("code") == "invalid_params", str(atomic))
        check("invalid later operation reports index", atomic.get("data", {}).get("operation_index") == 1, str(atomic))
        check("failed batch does not create Atomic", bus_by_name(audio_query(engine), "Atomic") == {}, str(audio_query(engine)))

        layout_path = project / "g16_layout.tres"
        dry_save = engine.tool("audio.query", {"action": "save", "path": "res://g16_layout.tres"}, dry_run=True)["data"]
        check("layout dry save previews", dry_save["would_save"] is True, str(dry_save))
        check("layout dry save does not write", not layout_path.exists(), str(dry_save))
        check("layout dry save reports buses", dry_save["bus_count"] == 1, str(dry_save))

        unconfirmed_save = structured_error(
            engine, "audio.query", {"action": "save", "path": "res://g16_layout.tres"}
        )
        check("layout save needs confirmation", unconfirmed_save.get("code") == "confirmation_required", str(unconfirmed_save))
        check("unconfirmed save does not write", not layout_path.exists(), str(unconfirmed_save))

        mutate(
            engine,
            [
                {"op": "bus.create", "name": "Music"},
                {"op": "bus.set", "bus": "Music", "volume_db": -12},
                {"op": "effect.add", "bus": "Music", "type": "AudioEffectReverb"},
            ],
        )
        saved = engine.tool(
            "audio.query", {"action": "save", "path": "res://g16_layout.tres"}, confirm=True
        )["data"]
        check("confirmed layout save writes", layout_path.exists(), str(saved))
        check("layout save reports saved", saved["saved"] is True, str(saved))
        check("layout save reports bytes", saved["bytes"] > 0, str(saved))
        check("layout save keeps buses", saved["bus_count"] == 2, str(saved))
        check("layout save does not set default", saved["default_updated"] is False, str(saved))

        existing = structured_error(
            engine,
            "audio.query",
            {"action": "save", "path": "res://g16_layout.tres"},
            confirm=True,
        )
        check("existing layout needs overwrite", existing.get("code") == "precondition_failed", str(existing))
        check("existing layout reports exists", existing.get("data", {}).get("exists") is True, str(existing))

        mutate(
            engine,
            [
                {"op": "bus.delete", "bus": "Music"},
                {"op": "bus.set", "bus": "Master", "volume_db": 5},
            ],
        )
        changed = audio_query(engine)
        check("runtime changed before load", changed["bus_count"] == 1 and changed["buses"][0]["volume_db"] == 5.0, str(changed))

        unconfirmed_load = structured_error(
            engine, "audio.query", {"action": "load", "path": "res://g16_layout.tres"}
        )
        check("layout load needs confirmation", unconfirmed_load.get("code") == "confirmation_required", str(unconfirmed_load))
        check("unconfirmed load keeps runtime", audio_query(engine)["bus_count"] == 1, str(audio_query(engine)))

        loaded = engine.tool(
            "audio.query", {"action": "load", "path": "res://g16_layout.tres"}, confirm=True
        )["data"]
        check("confirmed layout load", loaded["loaded"] is True, str(loaded))
        check("layout load restores bus", loaded["bus_count"] == 2 and "Music" in loaded["buses"], str(loaded))
        restored = audio_query(engine)
        music = bus_by_name(restored, "Music")
        check("layout load restores Music volume", music.get("volume_db") == -12.0, str(music))
        check("layout load restores Music effect", effect_by_index(music, 0).get("type") == "AudioEffectReverb", str(music))
        check("layout load restores Master volume", restored["buses"][0]["volume_db"] == 0.0, str(restored))

        default_saved = engine.tool(
            "audio.query",
            {"action": "save", "path": "res://g16_layout.tres", "overwrite": True, "set_default": True},
            confirm=True,
        )["data"]
        check("layout save can set default", default_saved["default_updated"] is True, str(default_saved))
        check("layout save reports default path", default_saved["default_layout"] == "res://g16_layout.tres", str(default_saved))
        project_text = (project / "project.godot").read_text(encoding="utf-8")
        check(
            "project.godot stores default layout",
            "audio/buses/default_bus_layout" in project_text
            or ("[audio]" in project_text and "buses/default_bus_layout" in project_text),
            project_text[-300:],
        )
        check("query sees default layout", audio_query(engine)["default_layout"] == "res://g16_layout.tres", str(audio_query(engine)))

        wrong_ext = structured_error(
            engine, "audio.query", {"action": "save", "path": "res://g16_layout.txt"}, dry_run=True
        )
        check("layout path extension rejected", wrong_ext.get("code") == "invalid_params", str(wrong_ext))

        missing = structured_error(
            engine, "audio.query", {"action": "load", "path": "res://missing_layout.tres"}, dry_run=True
        )
        check("missing layout is not_found", missing.get("code") == "not_found", str(missing))

        bad_layout_path = project / "not_layout.tres"
        bad_layout_path.write_text("this is not a resource\n", encoding="utf-8")
        bad_layout = structured_error(
            engine, "audio.query", {"action": "load", "path": "res://not_layout.tres"}, dry_run=True
        )
        check("wrong resource type rejected", bad_layout.get("code") == "invalid_params", str(bad_layout))

        bad_action = structured_error(
            engine, "audio.query", {"action": "delete", "path": "res://g16_layout.tres"}, dry_run=True
        )
        check("unknown layout action rejected", bad_action.get("code") == "invalid_params", str(bad_action))
        check("unknown layout action lists allowed", set(bad_action.get("data", {}).get("allowed", [])) == {"query", "save", "load"}, str(bad_action))

        escape = structured_error(
            engine, "audio.query", {"action": "save", "path": "res://../escape.tres"}, dry_run=True
        )
        check("layout path escape denied", escape.get("code") == "path_denied", str(escape))

        final = audio_query(engine)
        check("final bus count is two", final["bus_count"] == 2, str(final))
        check("final has Master and Music", {bus["name"] for bus in final["buses"]} == {"Master", "Music"}, str(final))
finally:
    print(f"RESULT {passed} PASS / {failed} FAIL")
    print(f"PROJECT {project}")
    sys.exit(1 if failed else 0)
