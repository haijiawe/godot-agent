"""G40 resource.import_settings: read and change .import importer options.

The fixture has a checked-in SVG plus a minimal .import file so the editor can
scan it at startup; the test copies the project to a temp directory because
reimport writes .godot and .import.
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


def settings(engine: V2Engine, *, dry_run: bool = False, **extra: object) -> dict:
    arguments = {"path": "res://icon.svg"}
    arguments.update(extra)
    return engine.tool("resource.import_settings", arguments, dry_run=dry_run)["data"]


root = Path(tempfile.mkdtemp(prefix="g40-import-settings-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g40-project", project)
    with V2Engine(exe=args.exe, project=project, token="g40") as engine:
        names = {tool["name"] for tool in engine.call("tools/list", {})["result"]["tools"]}
        check("tool count is at least 59", len(names) >= 59, len(names))
        check("resource.import_settings is listed", "resource.import_settings" in names, sorted(names))

        current = settings(engine, action="get")
        check("get reports texture importer", current.get("importer") == "texture", str(current))
        check("get returns params object", isinstance(current.get("params"), dict), str(current))
        check("get reads compress mode", current.get("params", {}).get("svg/scale") == 1.0, str(current))
        check("get lists available options", "svg/scale" in current.get("available", []), str(current))
        check("get does not apply", current.get("applied") is False, str(current))

        missing = structured_error(engine, "resource.import_settings", {"action": "get", "path": "res://missing.svg"})
        check("missing import file is not_found", missing.get("code") == "not_found", str(missing))
        bad_action = structured_error(engine, "resource.import_settings", {"action": "delete", "path": "res://icon.svg"})
        check("unknown action is invalid", bad_action.get("code") == "invalid_params", str(bad_action))
        bad_key = structured_error(
            engine,
            "resource.import_settings",
            {"action": "set", "path": "res://icon.svg", "params": {"no/such/option": 1}},
            dry_run=True,
        )
        check("unknown option is invalid", bad_key.get("code") == "invalid_params", str(bad_key))
        check("unknown option reports available", "svg/scale" in bad_key.get("data", {}).get("available", []), str(bad_key))
        empty = structured_error(
            engine,
            "resource.import_settings",
            {"action": "set", "path": "res://icon.svg", "params": {}},
            dry_run=True,
        )
        check("empty params is invalid", empty.get("code") == "invalid_params", str(empty))
        bad_type = structured_error(
            engine,
            "resource.import_settings",
            {"action": "set", "path": "res://icon.svg", "params": {"svg/scale": "lossy"}},
            dry_run=True,
        )
        check("wrong option type is invalid", bad_type.get("code") == "invalid_params", str(bad_type))

        dry = settings(engine, action="set", params={"svg/scale": 2.0}, dry_run=True)
        check("dry-run reports would_set", dry.get("would_set") == ["svg/scale"], str(dry))
        check("dry-run does not apply", dry.get("applied") is False, str(dry))
        check("dry-run keeps old value", settings(engine, action="get").get("params", {}).get("svg/scale") == 1.0, str(settings(engine, action="get")))

        changed = settings(engine, action="set", params={"svg/scale": 2.0})
        check("set applies", changed.get("applied") is True, str(changed))
        check("set reports changed key", changed.get("changed") == ["svg/scale"], str(changed))
        check("set readback has new value", changed.get("params_after", {}).get("svg/scale") == 2.0, str(changed))
        check("get reads new value", settings(engine, action="get").get("params", {}).get("svg/scale") == 2.0, str(settings(engine, action="get")))

        import_text = engine.tool("workspace.read", {"path": "icon.svg.import"})["data"]["text"]
        check("import file contains new value", "svg/scale=2" in import_text.replace(" ", ""), import_text)

        saved_only = settings(engine, action="set", params={"svg/scale": 1.0}, reimport=False)
        check("reimport=false applies file write", saved_only.get("applied") is True, str(saved_only))
        check("reimport=false reports no reimport", saved_only.get("reimport") is False, str(saved_only))
        check("get reads restored value", settings(engine, action="get").get("params", {}).get("svg/scale") == 1.0, str(settings(engine, action="get")))
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G40_RESULT passed={passed} failed={failed}")
sys.exit(0 if failed == 0 else 1)
