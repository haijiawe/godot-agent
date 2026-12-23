"""G53 task archive restore: bring pruned plans back into the task store.

Covers dry-run restoration, selective restore_ids, idempotent re-restore,
missing/malformed archives, and the rule that restore_path cannot be mixed
with prune parameters.
"""

from __future__ import annotations

import argparse
import json
import os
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
args = parser.parse_args()

passed = 0
failed = 0


def check(name: str, condition: bool, detail: object = "") -> None:
    global passed, failed
    if condition:
        passed += 1
        print(f"PASS {name}")
    else:
        failed += 1
        print(f"FAIL {name} {detail}")


def user_dir(name: str) -> Path:
    if os.name == "nt":
        base = Path(os.environ.get("APPDATA", Path.home() / "AppData" / "Roaming")) / "Godot" / "app_userdata"
    else:
        base = Path(os.environ.get("XDG_DATA_HOME", Path.home() / ".local" / "share")) / "godot" / "app_userdata"
    return base / name


def plan(engine: V2Engine, title: str) -> str:
    data = engine.tool("task.plan", {"title": title, "steps": [{"id": "s1", "intent": title}]})["data"]
    return str(data.get("task_id", ""))


def status(engine: V2Engine, task_id: str) -> dict | None:
    reply = engine.call("tools/call", {"name": "task.status", "arguments": {"task_id": task_id}})
    structured = (reply.get("result") or {}).get("structuredContent") or {}
    return structured.get("data") if structured.get("ok") else None


def call_error(engine: V2Engine, values: dict) -> dict:
    reply = engine.call("tools/call", {"name": "task.cleanup", "arguments": values})
    return (reply.get("result") or {}).get("structuredContent") or {}


root = Path(tempfile.mkdtemp(prefix="g53-task-restore-"))
project = root / "project"
fixture_name = "G53 Fixture"
user = user_dir(fixture_name)
archive = user / "agent" / "g53-archive.json"
malformed = user / "agent" / "g53-malformed.json"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g20-project", project)
    project_file = project / "project.godot"
    text = project_file.read_text(encoding="utf-8").replace(
        'config/name="G20 Fixture"', f'config/name="{fixture_name}"'
    )
    project_file.write_text(text, encoding="utf-8")
    shutil.rmtree(user, ignore_errors=True)
    (user / "agent").mkdir(parents=True, exist_ok=True)
    malformed.write_text('{"tasks": [{"id": 3, "state": "planning"}]}', encoding="utf-8")

    with V2Engine(exe=args.exe, project=project, token="g53") as engine:
        names = {item["name"] for item in engine.call("tools/list", {})["result"]["tools"]}
        check("tool count stays at least 59", len(names) >= 59, len(names))

        ids = []
        for index in range(4):
            ids.append(plan(engine, f"G53 plan {index + 1}"))
            time.sleep(0.02)
        check("four plans created", len(set(ids)) == 4, ids)

        pruned = engine.tool(
            "task.cleanup",
            {
                "max_tasks": 2,
                "archive_path": "user://agent/g53-archive.json",
            },
        )["data"]
        removed = [str(value) for value in pruned.get("removed", [])]
        check("prune removes two plans", pruned.get("removed_count") == 2, pruned)
        check("prune archives two plans", pruned.get("archived_count") == 2, pruned)
        check("archive file exists", archive.exists(), str(archive))
        archive_data = json.loads(archive.read_text(encoding="utf-8"))
        check("archive contains two tasks", archive_data.get("task_count") == 2, archive_data.get("task_count"))
        check("removed plan is gone", status(engine, removed[0]) is None, removed)

        dry = engine.tool(
            "task.cleanup",
            {
                "restore_path": "user://agent/g53-archive.json",
                "restore_ids": [removed[0]],
            },
            dry_run=True,
        )["data"]
        check("restore dry-run would restore one", dry.get("would_restore") == 1, dry)
        check("restore dry-run scans two", dry.get("scanned_count") == 2, dry)
        check("restore dry-run does not insert", status(engine, removed[0]) is None, removed[0])

        restored = engine.tool(
            "task.cleanup",
            {
                "restore_path": "user://agent/g53-archive.json",
                "restore_ids": [removed[0]],
            },
        )["data"]
        check("selective restore restores one", restored.get("restored_count") == 1, restored)
        check("selective restore skips nothing existing", restored.get("skipped_existing") == [], restored)
        restored_status = status(engine, removed[0])
        check("restored plan is readable", restored_status is not None, removed[0])
        check("restored plan keeps its title", (restored_status or {}).get("title") == "G53 plan 1", restored_status)
        check("restored plan keeps planning state", (restored_status or {}).get("state") == "planning", restored_status)

        again = engine.tool(
            "task.cleanup",
            {
                "restore_path": "user://agent/g53-archive.json",
                "restore_ids": [removed[0]],
            },
        )["data"]
        check("re-restore restores none", again.get("restored_count") == 0, again)
        check("re-restore reports existing", again.get("skipped_existing") == [removed[0]], again)

        all_rest = engine.tool(
            "task.cleanup",
            {
                "restore_path": "user://agent/g53-archive.json",
            },
        )["data"]
        check("restore all restores the remaining plan", all_rest.get("restored_count") == 1, all_rest)
        check("restore all reports one existing", all_rest.get("skipped_existing") == [removed[0]], all_rest)
        check("second removed plan is back", status(engine, removed[1]) is not None, removed[1])

        missing = call_error(
            engine,
            {
                "restore_path": "user://agent/g53-missing.json",
            },
        )
        check("missing archive is not_found", missing.get("code") == "not_found", missing)

        malformed_reply = call_error(
            engine,
            {
                "restore_path": "user://agent/g53-malformed.json",
            },
        )
        check("malformed archive is invalid_archive", malformed_reply.get("code") == "invalid_archive", malformed_reply)

        mixed = call_error(
            engine,
            {
                "restore_path": "user://agent/g53-archive.json",
                "max_tasks": 2,
            },
        )
        check("restore cannot be mixed with prune", mixed.get("code") == "invalid_params", mixed)

        bad_path = call_error(
            engine,
            {
                "restore_path": "res://agent/g53-archive.json",
            },
        )
        check("restore path must stay under user://agent", bad_path.get("code") == "invalid_params", bad_path)

        missing_id = engine.tool(
            "task.cleanup",
            {
                "restore_path": "user://agent/g53-archive.json",
                "restore_ids": ["task-does-not-exist"],
            },
        )["data"]
        check(
            "unknown restore id is reported missing",
            missing_id.get("skipped_missing") == ["task-does-not-exist"],
            missing_id,
        )

        new_id = plan(engine, "G53 after restore")
        check("new plan after restore gets fresh id", new_id not in removed, new_id)

    with V2Engine(exe=args.exe, project=project, token="g53-b") as engine:
        check("restored plan survives restart", status(engine, removed[0]) is not None, removed[0])
finally:
    shutil.rmtree(root, ignore_errors=True)
    shutil.rmtree(user, ignore_errors=True)

print(f"G53_RESULT passed={passed} failed={failed}")
sys.exit(1 if failed else 0)
