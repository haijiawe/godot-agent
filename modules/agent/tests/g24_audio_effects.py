"""G24 audio depth: effect parameter read/write and bus send routing.

The fixture is copied to a temp directory so the layout file is written outside
the checked-in tree. Audio buses are process state; no main scene is needed.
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
    reply = engine.call("tools/call", {"name": name, "arguments": arguments, "dry_run": dry_run})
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


def effect_at(bus: dict, index: int) -> dict:
    for effect in bus.get("effects", []):
        if effect.get("index") == index:
            return effect
    return {}


def mutate(engine: V2Engine, operations: list[dict], *, dry_run: bool = False) -> dict:
    return engine.tool("audio.mutate", {"operations": operations}, dry_run=dry_run)


def approximately(value: object, expected: float, tolerance: float = 0.0001) -> bool:
    return isinstance(value, (int, float)) and abs(float(value) - expected) <= tolerance


root = Path(tempfile.mkdtemp(prefix="g24-audio-test-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g16-project", project)
    with V2Engine(exe=args.exe, project=project, token="g24") as engine:
        names = {tool["name"] for tool in engine.call("tools/list", {})["result"]["tools"]}
        check("tools list still has at least 59 tools", len(names) >= 59, len(names))
        check("audio.query remains registered", "audio.query" in names, sorted(names))
        check("audio.mutate remains registered", "audio.mutate" in names, sorted(names))

        initial = audio_query(engine, include_parameters=True)
        check("initial Master bus exists", initial["buses"][0]["name"] == "Master", str(initial))
        check("initial Master has no effects", initial["buses"][0]["effect_count"] == 0, str(initial))
        master_send_before = bus_by_name(initial, "Master").get("send")
        check("initial Master send is readable", isinstance(master_send_before, str), str(initial))

        created = mutate(
            engine,
            [
                {"op": "bus.create", "name": "Music"},
                {
                    "op": "effect.add",
                    "bus": "Music",
                    "type": "AudioEffectReverb",
                    "properties": {"room_size": 0.7, "wet": 0.4, "predelay_msec": 40},
                },
            ],
        )["data"]
        check("batch with effect parameters applies", created["applied"] is True, str(created))
        check("batch reports one effect", created["effect_count"] == 1, str(created))

        query = audio_query(engine, include_parameters=True)
        music = bus_by_name(query, "Music")
        check("new bus defaults its send to Master", music.get("send") == "Master", str(music))
        reverb = effect_at(music, 0)
        check("effect type is reverb", reverb.get("type") == "AudioEffectReverb", str(reverb))
        check("effect parameters are included on request", reverb.get("parameters_included") is True, str(reverb))
        parameters = reverb.get("parameters", {})
        check("room_size is readable", approximately(parameters.get("room_size"), 0.7), str(parameters))
        check("wet is readable", approximately(parameters.get("wet"), 0.4), str(parameters))
        check("predelay_msec is readable", approximately(parameters.get("predelay_msec"), 40), str(parameters))
        check("reverb exposes at least eight parameters", reverb.get("parameter_count", 0) >= 8, str(reverb))
        check("reverb parameters are not truncated", reverb.get("parameters_truncated") is False, str(reverb))

        without_parameters = audio_query(engine)
        check(
            "parameters are omitted by default",
            "parameters" not in effect_at(bus_by_name(without_parameters, "Music"), 0),
            str(without_parameters),
        )
        check(
            "default query marks parameters omitted",
            effect_at(bus_by_name(without_parameters, "Music"), 0).get("parameters_included") is False,
            str(without_parameters),
        )

        updated = mutate(
            engine,
            [
                {
                    "op": "effect.set",
                    "bus": "Music",
                    "effect": 0,
                    "enabled": False,
                    "properties": {"room_size": 0.2, "damping": 0.8},
                }
            ],
        )["data"]
        check("effect.set with properties reports change", updated["changed"] is True, str(updated))
        check("effect.set reports applied", updated["applied"] is True, str(updated))
        music = bus_by_name(audio_query(engine, include_parameters=True), "Music")
        reverb = effect_at(music, 0)
        parameters = reverb.get("parameters", {})
        check("effect.enabled applied", reverb.get("enabled") is False, str(reverb))
        check("room_size applied", approximately(parameters.get("room_size"), 0.2), str(parameters))
        check("damping applied", approximately(parameters.get("damping"), 0.8), str(parameters))
        check("wet preserved after partial update", approximately(parameters.get("wet"), 0.4), str(parameters))
        check("predelay preserved after partial update", approximately(parameters.get("predelay_msec"), 40), str(parameters))

        dry = mutate(
            engine,
            [{"op": "effect.set", "bus": "Music", "effect": 0, "properties": {"room_size": 0.9}}],
            dry_run=True,
        )["data"]
        check("dry-run effect.set reports changed", dry["changed"] is True, str(dry))
        check("dry-run effect.set reports would_apply", dry.get("would_apply") is True, str(dry))
        check("dry-run effect.set marks dry_run", dry.get("dry_run") is True, str(dry))
        music = bus_by_name(audio_query(engine, include_parameters=True), "Music")
        check(
            "dry-run effect.set leaves room_size untouched",
            approximately(effect_at(music, 0).get("parameters", {}).get("room_size"), 0.2),
            str(music),
        )

        noop = mutate(
            engine,
            [{"op": "effect.set", "bus": "Music", "effect": 0, "properties": {"room_size": 0.2}}],
        )["data"]
        check("identical effect parameter is a no-op", noop["changed"] is False, str(noop))
        check("no-op effect.set still applied", noop["applied"] is True, str(noop))

        chorus = mutate(
            engine,
            [
                {
                    "op": "effect.add",
                    "bus": "Music",
                    "type": "AudioEffectChorus",
                    "properties": {"voice_count": 3, "voice/1/rate_hz": 2.5, "wet": 0.25},
                }
            ],
        )["data"]
        check("second effect added", chorus["effect_count"] == 2, str(chorus))
        music = bus_by_name(audio_query(engine, include_parameters=True), "Music")
        chorus_state = effect_at(music, 1)
        check("chorus type applied", chorus_state.get("type") == "AudioEffectChorus", str(chorus_state))
        chorus_parameters = chorus_state.get("parameters", {})
        check("chorus int parameter applied", chorus_parameters.get("voice_count") == 3, str(chorus_parameters))
        check(
            "chorus nested float parameter applied",
            approximately(chorus_parameters.get("voice/1/rate_hz"), 2.5),
            str(chorus_parameters),
        )
        check("chorus wet applied", approximately(chorus_parameters.get("wet"), 0.25), str(chorus_parameters))

        chorus_update = mutate(
            engine,
            [{"op": "effect.set", "bus": "Music", "effect": 1, "properties": {"voice_count": 2}}],
        )["data"]
        check("effect.set accepts properties without enabled", chorus_update["changed"] is True, str(chorus_update))
        music = bus_by_name(audio_query(engine, include_parameters=True), "Music")
        check(
            "chorus voice_count updated",
            effect_at(music, 1).get("parameters", {}).get("voice_count") == 2,
            str(music),
        )

        cutoff = mutate(
            engine,
            [{"op": "effect.set", "bus": "Music", "effect": 1, "properties": {"voice/1/cutoff_hz": 10}}],
        )["data"]
        check("or_less range parameter applies", cutoff["changed"] is True, str(cutoff))
        music = bus_by_name(audio_query(engine, include_parameters=True), "Music")
        check(
            "or_less range parameter reads below nominal min",
            approximately(effect_at(music, 1).get("parameters", {}).get("voice/1/cutoff_hz"), 10),
            str(music),
        )

        empty_properties = structured_error(
            engine,
            "audio.mutate",
            {"operations": [{"op": "effect.set", "bus": "Music", "effect": 0, "properties": {}}]},
        )
        check("empty properties rejected", empty_properties.get("code") == "invalid_params", str(empty_properties))
        check(
            "empty properties reports param",
            empty_properties.get("data", {}).get("param") == "properties",
            str(empty_properties),
        )

        unknown_parameter = structured_error(
            engine,
            "audio.mutate",
            {"operations": [{"op": "effect.set", "bus": "Music", "effect": 0, "properties": {"nope": 1}}]},
        )
        check("unknown effect parameter rejected", unknown_parameter.get("code") == "invalid_params", str(unknown_parameter))
        check(
            "unknown effect parameter names the parameter",
            unknown_parameter.get("data", {}).get("param") == "properties.nope",
            str(unknown_parameter),
        )
        check(
            "unknown effect parameter lists available names",
            "room_size" in unknown_parameter.get("data", {}).get("available", []),
            str(unknown_parameter),
        )
        check(
            "unknown effect parameter reports operation index",
            unknown_parameter.get("data", {}).get("operation_index") == 0,
            str(unknown_parameter),
        )

        out_of_range = structured_error(
            engine,
            "audio.mutate",
            {"operations": [{"op": "effect.set", "bus": "Music", "effect": 0, "properties": {"room_size": 2.0}}]},
        )
        check("out-of-range effect parameter rejected", out_of_range.get("code") == "invalid_params", str(out_of_range))
        check("out-of-range reports min", out_of_range.get("data", {}).get("min") == 0.0, str(out_of_range))
        check("out-of-range reports max", out_of_range.get("data", {}).get("max") == 1.0, str(out_of_range))

        wrong_type = structured_error(
            engine,
            "audio.mutate",
            {"operations": [{"op": "effect.set", "bus": "Music", "effect": 0, "properties": {"room_size": "loud"}}]},
        )
        check("wrong effect parameter type rejected", wrong_type.get("code") == "invalid_params", str(wrong_type))
        check(
            "wrong effect parameter type reports expected",
            wrong_type.get("data", {}).get("expected") == "float",
            str(wrong_type),
        )

        read_only = structured_error(
            engine,
            "audio.mutate",
            {"operations": [{"op": "effect.set", "bus": "Music", "effect": 0, "properties": {"resource_path": "x"}}]},
        )
        check("read-only effect property rejected", read_only.get("code") == "invalid_params", str(read_only))
        check(
            "read-only effect property explains the rule",
            "not writable" in read_only.get("message", ""),
            str(read_only),
        )

        bad_add = structured_error(
            engine,
            "audio.mutate",
            {
                "operations": [
                    {"op": "bus.create", "name": "AtomicProps"},
                    {
                        "op": "effect.add",
                        "bus": "AtomicProps",
                        "type": "AudioEffectReverb",
                        "properties": {"room_size": 5.0},
                    },
                ]
            },
        )
        check("invalid effect.add parameter fails batch", bad_add.get("code") == "invalid_params", str(bad_add))
        check(
            "invalid effect.add reports second operation",
            bad_add.get("data", {}).get("operation_index") == 1,
            str(bad_add),
        )
        check(
            "failed effect.add batch leaves no bus",
            bus_by_name(audio_query(engine), "AtomicProps") == {},
            str(audio_query(engine)),
        )

        before_bad_effect = bus_by_name(audio_query(engine), "Music").get("effect_count")
        bad_effect = structured_error(
            engine,
            "audio.mutate",
            {
                "operations": [
                    {
                        "op": "effect.add",
                        "bus": "Music",
                        "type": "AudioEffectReverb",
                        "properties": {"unknown_parameter": 1},
                    }
                ]
            },
        )
        check("unknown parameter on effect.add rejected", bad_effect.get("code") == "invalid_params", str(bad_effect))
        check(
            "failed effect.add leaves effect count",
            bus_by_name(audio_query(engine), "Music").get("effect_count") == before_bad_effect,
            str(bus_by_name(audio_query(engine), "Music")),
        )

        buses_created = mutate(
            engine,
            [
                {"op": "bus.create", "name": "SFX"},
                {"op": "bus.set", "bus": "SFX", "send": "Music"},
            ],
        )["data"]
        check("bus.send applies", buses_created["changed"] is True, str(buses_created))
        query = audio_query(engine)
        check("SFX send points to Music", bus_by_name(query, "SFX").get("send") == "Music", str(query))
        check(
            "bus.send leaves Master send untouched",
            bus_by_name(query, "Master").get("send") == master_send_before,
            str(query),
        )

        cycle = structured_error(
            engine,
            "audio.mutate",
            {"operations": [{"op": "bus.set", "bus": "Music", "send": "SFX"}]},
        )
        check("feedback cycle rejected", cycle.get("code") == "invalid_params", str(cycle))
        check("feedback cycle explains itself", "feedback cycle" in cycle.get("message", ""), str(cycle))
        check(
            "rejected cycle leaves Music send",
            bus_by_name(audio_query(engine), "Music").get("send") == "Master",
            str(audio_query(engine)),
        )

        self_send = structured_error(
            engine,
            "audio.mutate",
            {"operations": [{"op": "bus.set", "bus": "SFX", "send": "SFX"}]},
        )
        check("self send rejected", self_send.get("code") == "invalid_params", str(self_send))

        master_send = structured_error(
            engine,
            "audio.mutate",
            {"operations": [{"op": "bus.set", "bus": "Master", "send": "Music"}]},
        )
        check("Master non-Master send rejected", master_send.get("code") == "invalid_params", str(master_send))

        unknown_send = structured_error(
            engine,
            "audio.mutate",
            {"operations": [{"op": "bus.set", "bus": "SFX", "send": "Nope"}]},
        )
        check("unknown send target rejected", unknown_send.get("code") == "not_found", str(unknown_send))
        check(
            "unknown send target lists buses",
            "Music" in unknown_send.get("data", {}).get("available", []),
            str(unknown_send),
        )

        delete_used = structured_error(
            engine,
            "audio.mutate",
            {"operations": [{"op": "bus.delete", "bus": "Music"}]},
        )
        check("deleting a send target is rejected", delete_used.get("code") == "conflict", str(delete_used))
        check(
            "delete conflict lists senders",
            delete_used.get("data", {}).get("senders") == ["SFX"],
            str(delete_used),
        )
        check(
            "rejected delete keeps Music",
            bus_by_name(audio_query(engine), "Music") != {},
            str(audio_query(engine)),
        )

        retarget = mutate(
            engine,
            [
                {"op": "bus.set", "bus": "SFX", "send": "Master"},
                {"op": "bus.delete", "bus": "Music"},
            ],
        )["data"]
        check("retarget then delete applies", retarget["applied"] is True, str(retarget))
        query = audio_query(engine)
        check("Music deleted after retarget", bus_by_name(query, "Music") == {}, str(query))
        check("SFX send restored to Master", bus_by_name(query, "SFX").get("send") == "Master", str(query))

        mutate(
            engine,
            [
                {"op": "bus.create", "name": "Music"},
                {
                    "op": "effect.add",
                    "bus": "Music",
                    "type": "AudioEffectReverb",
                    "properties": {"room_size": 0.35, "wet": 0.6},
                },
            ],
        )
        layout = engine.tool(
            "audio.query",
            {"action": "save", "path": "res://g24_layout.tres", "overwrite": True},
            confirm=True,
        )["data"]
        check("layout with effect parameters saves", layout["saved"] is True, str(layout))

        mutate(
            engine,
            [
                {
                    "op": "effect.set",
                    "bus": "Music",
                    "effect": 0,
                    "properties": {"room_size": 0.9, "wet": 0.1},
                }
            ],
        )
        loaded = engine.tool(
            "audio.query",
            {"action": "load", "path": "res://g24_layout.tres"},
            confirm=True,
        )["data"]
        check("layout with effect parameters loads", loaded["loaded"] is True, str(loaded))
        restored = bus_by_name(audio_query(engine, include_parameters=True), "Music")
        restored_parameters = effect_at(restored, 0).get("parameters", {})
        check(
            "layout load restores room_size",
            approximately(restored_parameters.get("room_size"), 0.35),
            str(restored_parameters),
        )
        check(
            "layout load restores wet",
            approximately(restored_parameters.get("wet"), 0.6),
            str(restored_parameters),
        )
        check("layout load restores send", restored.get("send") == "Master", str(restored))
except Exception:
    import traceback

    traceback.print_exc()
    failed += 1
finally:
    print(f"RESULT {passed} PASS / {failed} FAIL")
    print(f"PROJECT {project}")
    sys.exit(1 if failed else 0)
