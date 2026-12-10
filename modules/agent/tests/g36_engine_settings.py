"""G36 engine.settings ProjectSettings read/list/set.

Covers typed value parsing, dry-run, the confirmation gate, persistence to
project.godot, list filtering/truncation, and restoring the fixture value.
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


def structured_error(engine: V2Engine, name: str, arguments: dict, *, dry_run: bool = False, confirm: bool = False) -> dict:
    params = {"name": name, "arguments": arguments, "dry_run": dry_run}
    if confirm:
        params["confirm"] = True
    reply = engine.call("tools/call", params)
    if "error" in reply:
        return {"code": "rpc_error", "message": str(reply["error"])}
    return reply.get("result", {}).get("structuredContent", {})


def setting(engine: V2Engine, key: str) -> dict:
    return engine.tool("engine.settings", {"action": "get", "key": key})["data"]


def project_text(engine: V2Engine) -> str:
    return engine.tool("workspace.read", {"path": "project.godot"})["data"]["text"]


root = Path(tempfile.mkdtemp(prefix="g36-engine-settings-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g20-project", project)
    with V2Engine(exe=args.exe, project=project, token="g36") as engine:
        names = {tool["name"] for tool in engine.call("tools/list", {})["result"]["tools"]}
        check("tool count is at least 59", len(names) >= 59, len(names))
        check("engine.settings is listed", "engine.settings" in names, sorted(names))

        original = setting(engine, "application/config/name")
        check("get existing key", original.get("exists") is True, str(original))
        check("get returns string value", original.get("value") == "G20 Fixture", str(original))
        check("get reports type", original.get("type") == "String", str(original))

        missing = setting(engine, "application/config/g36_missing")
        check("get missing key is not an error", missing.get("exists") is False, str(missing))

        listed = engine.tool(
            "engine.settings",
            {"action": "list", "prefix": "application/config", "limit": 20, "include_values": True},
        )["data"]
        keys = listed.get("keys", [])
        check("list includes config name", "application/config/name" in keys, str(keys))
        check("list reports total", isinstance(listed.get("total"), int) and listed["total"] >= len(keys), str(listed))
        check("list returns values", any(item.get("key") == "application/config/name" for item in listed.get("settings", [])), str(listed))

        truncated = engine.tool(
            "engine.settings",
            {"action": "list", "prefix": "application/config", "limit": 1, "include_values": False},
        )["data"]
        check("list limit truncates", len(truncated.get("keys", [])) == 1, str(truncated))
        check("list marks truncation", truncated.get("truncated") is True, str(truncated))

        dry = engine.tool(
            "engine.settings",
            {"action": "set", "key": "application/config/name", "value": "G36 Dry Run", "value_type": "string", "save": True},
            dry_run=True,
        )["data"]
        check("dry-run reports would_set", dry.get("would_set") is True, str(dry))
        check("dry-run reports old value", dry.get("old_value") == "G20 Fixture", str(dry))
        check("dry-run reports new value", dry.get("new_value") == "G36 Dry Run", str(dry))
        check("dry-run does not change value", setting(engine, "application/config/name").get("value") == "G20 Fixture", str(setting(engine, "application/config/name")))

        blocked = structured_error(
            engine,
            "engine.settings",
            {"action": "set", "key": "application/config/name", "value": "G36 Blocked", "value_type": "string"},
        )
        check("unconfirmed set is refused", blocked.get("code") == "confirmation_required", str(blocked))
        check("blocked set keeps value", setting(engine, "application/config/name").get("value") == "G20 Fixture", str(setting(engine, "application/config/name")))

        bad_type = structured_error(
            engine,
            "engine.settings",
            {"action": "set", "key": "application/config/name", "value": "x", "value_type": "bogus"},
            dry_run=True,
        )
        check("unknown value_type is invalid", bad_type.get("code") == "invalid_params", str(bad_type))
        bad_key = structured_error(engine, "engine.settings", {"action": "get", "key": "  "})
        check("empty key is invalid", bad_key.get("code") == "invalid_params", str(bad_key))
        bad_action = structured_error(engine, "engine.settings", {"action": "delete"})
        check("unknown action is invalid", bad_action.get("code") == "invalid_params", str(bad_action))

        saved = engine.tool(
            "engine.settings",
            {"action": "set", "key": "application/config/name", "value": "G36 Saved", "value_type": "string", "save": True},
            confirm=True,
        )["data"]
        check("confirmed set applies", saved.get("set") is True, str(saved))
        check("confirmed set reads back", saved.get("readback") == "G36 Saved", str(saved))
        check("confirmed set saves", saved.get("saved") is True, str(saved))
        check("live value changed", setting(engine, "application/config/name").get("value") == "G36 Saved", str(setting(engine, "application/config/name")))
        text = project_text(engine)
        check("project.godot contains new name", 'config/name="G36 Saved"' in text, text)

        restored = engine.tool(
            "engine.settings",
            {"action": "set", "key": "application/config/name", "value": "G20 Fixture", "value_type": "string", "save": True},
            confirm=True,
        )["data"]
        check("restore applies", restored.get("readback") == "G20 Fixture", str(restored))
        check("restore persists", 'config/name="G20 Fixture"' in project_text(engine), project_text(engine))
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G36_RESULT passed={passed} failed={failed}")
sys.exit(1 if failed else 0)
