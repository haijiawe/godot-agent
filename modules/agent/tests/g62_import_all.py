"""G62 resource.import(all=true): scan the project and reimport importable sources.

The fixture has two checked-in SVGs with .import files (one in a subdirectory)
and one .txt without a ResourceImporter. The test copies the project because
reimport writes .godot and .import state.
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

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
parser.add_argument("--headful", action="store_true", help="run with a real window")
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


def import_all(engine: V2Engine, *, dry_run: bool = False, **extra: object) -> dict:
    arguments = {"action": "import", "all": True}
    arguments.update(extra)
    last: dict = {}
    for _ in range(100):
        last = structured_error(engine, "resource.import_settings", arguments, dry_run=dry_run)
        if last.get("ok"):
            return last["data"]
        if last.get("code") != "precondition_failed":
            raise RuntimeError(f"resource.import_settings(action=import,all): {last}")
        time.sleep(0.1)
    raise RuntimeError(f"resource.import_settings(action=import,all) stayed unavailable: {last}")


def wait_done(engine: V2Engine, task_id: str, timeout: float = 10.0) -> dict:
    deadline = time.time() + timeout
    last: dict = {}
    while time.time() < deadline:
        last = engine.tool("resource.import_status", {"task_id": task_id})["data"]
        if last.get("status") in {"done", "failed"}:
            return last
        time.sleep(0.05)
    return last


root = Path(tempfile.mkdtemp(prefix="g62-import-all-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g62-project", project)
    with V2Engine(exe=args.exe, project=project, token="g62", headless=not args.headful) as engine:
        names = {tool["name"] for tool in engine.call("tools/list", {})["result"]["tools"]}
        check("tool count is at least 59", len(names) >= 59, len(names))
        check("resource.import_settings is listed", "resource.import_settings" in names, sorted(names))

        both = structured_error(engine, "resource.import_settings", {"action": "import", "all": True, "paths": ["res://icon.svg"]})
        check("all and paths are rejected", both.get("code") == "invalid_params", str(both))
        sync = structured_error(engine, "resource.import_settings", {"action": "import", "all": True, "async": False})
        check("all cannot run synchronously", sync.get("code") == "invalid_params", str(sync))
        bad_limit = structured_error(engine, "resource.import_settings", {"action": "import", "all": True, "limit": 0})
        check("limit 0 is rejected", bad_limit.get("code") == "invalid_params", str(bad_limit))
        bad_type = structured_error(engine, "resource.import_settings", {"action": "import", "all": True, "limit": "2"})
        check("string limit is rejected", bad_type.get("code") in {"invalid_params", "rpc_error"}, str(bad_type))

        preview = import_all(engine, dry_run=True, limit=10)
        check("dry run counts both sources", preview.get("count") == 2, str(preview))
        found = set(preview.get("would_reimport", []))
        check("dry run finds res://icon.svg", "res://icon.svg" in found, str(found))
        check("dry run finds res://art/blue.svg", "res://art/blue.svg" in found, str(found))
        check("dry run skips notes.txt", not any(path.endswith("notes.txt") for path in found), str(found))
        check("dry run does not apply", preview.get("applied") is False, str(preview))
        check("dry run reports async", preview.get("async") is True, str(preview))

        limited = import_all(engine, dry_run=True, limit=1)
        check("limit caps the scan", limited.get("count") == 1, str(limited))
        check("limit reports truncation", limited.get("limit_reached") is True, str(limited))

        queued = import_all(engine, limit=10)
        check("live scan queues a task", bool(queued.get("task_id")), str(queued))
        check("live scan reports queued true", queued.get("queued") is True, str(queued))
        check("live scan counts both sources", queued.get("count") == 2, str(queued))
        check("live scan previews both sources", len(queued.get("preview", [])) == 2, str(queued))

        status = wait_done(engine, str(queued.get("task_id", "")))
        check("queued task finishes", status.get("status") == "done", str(status))
        check("queued task finishes every file", status.get("done") == status.get("total"), str(status))
        check("queued task total is 2", status.get("total") == 2, str(status))

        explicit = engine.tool(
            "resource.import_settings",
            {"action": "import", "paths": ["res://icon.svg"], "async": False},
        )["data"]
        check("explicit paths still work", explicit.get("count") == 1, str(explicit))
        check("explicit synchronous import applies", explicit.get("imported") == 1, str(explicit))
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"{passed} passed, {failed} failed")
sys.exit(1 if failed else 0)
