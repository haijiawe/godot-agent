"""G29 audio effect chain reorder.

Adds three effects to the Master bus, disables one, and moves it with the
`effect.move` operation. The check is against `audio.query` order and the
enabled flag, not just the mutation reply. No scene is needed.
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


def call(engine: V2Engine, operations: list[dict], *, dry_run: bool = False) -> dict:
    reply = engine.call(
        "tools/call",
        {"name": "audio.mutate", "arguments": {"operations": operations}, "dry_run": dry_run},
    )
    if "error" in reply:
        return {"code": "rpc_error", "message": str(reply["error"]), "data": {}}
    return reply.get("result", {}).get("structuredContent", {})


def mutate(engine: V2Engine, operations: list[dict], *, dry_run: bool = False) -> dict:
    result = call(engine, operations, dry_run=dry_run)
    if result.get("code") != "ok":
        raise RuntimeError(f"audio.mutate: {result.get('code')}: {result.get('message')} {result.get('data')}")
    return result.get("data", {})


def master(engine: V2Engine) -> dict:
    data = engine.tool("audio.query", {"include_parameters": False})["data"]
    for bus in data.get("buses", []):
        if bus.get("name") == "Master":
            return bus
    return {}


def order(engine: V2Engine) -> list[str]:
    return [str(effect.get("type")) for effect in master(engine).get("effects", [])]


def enabled(engine: V2Engine, index: int) -> bool:
    effects = master(engine).get("effects", [])
    return bool(effects[index].get("enabled")) if index < len(effects) else False


root = Path(tempfile.mkdtemp(prefix="g29-audio-order-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g16-project", project)
    with V2Engine(exe=args.exe, project=project, token="g29") as engine:
        names = {tool["name"] for tool in engine.call("tools/list", {})["result"]["tools"]}
        check("tools list still has at least 59 tools", len(names) >= 59, len(names))

        initial = master(engine)
        check("Master starts without effects", initial.get("effect_count") == 0, str(initial))

        added = mutate(
            engine,
            [
                {"op": "effect.add", "bus": "Master", "type": "AudioEffectReverb"},
                {"op": "effect.add", "bus": "Master", "type": "AudioEffectDelay"},
                {"op": "effect.add", "bus": "Master", "type": "AudioEffectChorus"},
            ],
        )
        check("three effects apply", added.get("effect_count") == 3, str(added))
        check("initial order is add order", order(engine) == ["AudioEffectReverb", "AudioEffectDelay", "AudioEffectChorus"], str(order(engine)))

        mutate(engine, [{"op": "effect.set", "bus": "Master", "effect": 0, "enabled": False}])
        check("first effect is disabled", enabled(engine, 0) is False, str(master(engine)))

        dry = mutate(engine, [{"op": "effect.move", "bus": "Master", "effect": 0, "to": 2}], dry_run=True)
        check("dry run applies model", dry.get("changed") is True, str(dry))
        check("dry run keeps order", order(engine) == ["AudioEffectReverb", "AudioEffectDelay", "AudioEffectChorus"], str(order(engine)))

        moved = mutate(engine, [{"op": "effect.move", "bus": "Master", "effect": 0, "to": 2}])
        check("move applies", moved.get("changed") is True, str(moved))
        check("move sends first effect to the end", order(engine) == ["AudioEffectDelay", "AudioEffectChorus", "AudioEffectReverb"], str(order(engine)))
        check("move preserves disabled state", enabled(engine, 2) is False, str(master(engine)))
        check("unmoved effects stay enabled", enabled(engine, 0) is True and enabled(engine, 1) is True, str(master(engine)))

        back = mutate(engine, [{"op": "effect.move", "bus": "Master", "effect": 2, "to": 0}])
        check("move back applies", back.get("changed") is True, str(back))
        check("move back restores order", order(engine) == ["AudioEffectReverb", "AudioEffectDelay", "AudioEffectChorus"], str(order(engine)))
        check("move back preserves disabled state", enabled(engine, 0) is False, str(master(engine)))

        same = mutate(engine, [{"op": "effect.move", "bus": "Master", "effect": 1, "to": 1}])
        check("same index is a no-op", same.get("changed") is False, str(same))
        check("same index keeps order", order(engine) == ["AudioEffectReverb", "AudioEffectDelay", "AudioEffectChorus"], str(order(engine)))

        for label, operation in [
            ("target above range", {"op": "effect.move", "bus": "Master", "effect": 0, "to": 3}),
            ("target below range", {"op": "effect.move", "bus": "Master", "effect": 0, "to": -1}),
            ("source above range", {"op": "effect.move", "bus": "Master", "effect": 3, "to": 0}),
            ("unknown bus", {"op": "effect.move", "bus": "Nope", "effect": 0, "to": 1}),
            ("missing target", {"op": "effect.move", "bus": "Master", "effect": 0}),
            ("non-int target", {"op": "effect.move", "bus": "Master", "effect": 0, "to": "1"}),
        ]:
            result = call(engine, [operation])
            check(f"{label} is rejected", result.get("code") in {"invalid_params", "not_found"}, str(result))
        check("rejected moves keep order", order(engine) == ["AudioEffectReverb", "AudioEffectDelay", "AudioEffectChorus"], str(order(engine)))

        atomic = call(
            engine,
            [
                {"op": "effect.move", "bus": "Master", "effect": 0, "to": 2},
                {"op": "effect.add", "bus": "Master", "type": "AudioEffectDoesNotExist"},
            ],
        )
        check("batch with bad effect is rejected", atomic.get("code") == "invalid_params", str(atomic))
        check("failed batch does not reorder", order(engine) == ["AudioEffectReverb", "AudioEffectDelay", "AudioEffectChorus"], str(order(engine)))

        final = master(engine)
        check("final effect count is three", final.get("effect_count") == 3, str(final))
        check("final first effect stays disabled", final.get("effects", [{}])[0].get("enabled") is False, str(final))
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G29_RESULT passed={passed} failed={failed}")
sys.exit(0 if failed == 0 else 1)
