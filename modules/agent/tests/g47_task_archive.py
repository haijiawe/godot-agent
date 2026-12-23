"""G47 task archive: archive pruned plans before deleting them.

task.cleanup may take archive_path under user://agent/. When removals happen,
the removed task dictionaries are appended to a JSON archive first; if the
archive cannot be written, the store must not lose any task.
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


def check(name: str, condition: bool, detail: str = "") -> None:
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
    data = engine.tool(
        "task.plan",
        {"title": title, "steps": [{"id": "s1", "intent": title}]},
    )["data"]
    return str(data.get("task_id", ""))


def status(engine: V2Engine, task_id: str) -> dict | None:
    reply = engine.call("tools/call", {"name": "task.status", "arguments": {"task_id": task_id}})
    if "error" in reply:
        return None
    structured = reply.get("result", {}).get("structuredContent", {})
    if not structured.get("ok"):
        return None
    return structured.get("data", {})


def cleanup(engine: V2Engine, values: dict, dry_run: bool = False) -> dict:
    return engine.tool("task.cleanup", values, dry_run=dry_run)["data"]


def cleanup_error(engine: V2Engine, values: dict) -> dict:
    reply = engine.call("tools/call", {"name": "task.cleanup", "arguments": values})
    return reply.get("result", {}).get("structuredContent", {})


def archive_titles(path: Path) -> list[str]:
    data = json.loads(path.read_text(encoding="utf-8"))
    return [str(task.get("title", "")) for task in data.get("tasks", [])]


root = Path(tempfile.mkdtemp(prefix="g47-task-archive-"))
project = root / "project"
fixture_name = "G47 Fixture"
user = user_dir(fixture_name)
store = user / "agent_tasks.json"
archive = user / "agent" / "g47-archive.json"
blocker = user / "agent" / "blocker"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g20-project", project)
    project_file = project / "project.godot"
    text = project_file.read_text(encoding="utf-8").replace(
        'config/name="G20 Fixture"', f'config/name="{fixture_name}"'
    )
    project_file.write_text(text, encoding="utf-8")
    shutil.rmtree(user, ignore_errors=True)
    user.mkdir(parents=True, exist_ok=True)

    with V2Engine(exe=args.exe, project=project, token="g47-a") as engine:
        tools = engine.call("tools/list", {})["result"]["tools"]
        names = {tool["name"] for tool in tools}
        check("task.cleanup remains the archive entry", "task.cleanup" in names, sorted(names))
        check("tool count stays at least 59", len(names) >= 59, len(names))

        ids = []
        for index in range(4):
            ids.append(plan(engine, f"G47 plan {index + 1}"))
            time.sleep(0.02)
        check("four plans created", all(ids) and len(set(ids)) == 4, ids)

        before = store.read_text(encoding="utf-8")
        dry = cleanup(engine, {"max_tasks": 2, "archive_path": "user://agent/g47-archive.json"}, dry_run=True)
        check("dry-run reports two removals", dry.get("removed_count") == 2, dry)
        check("dry-run reports two archived", dry.get("would_archive") == 2, dry)
        check("dry-run does not create the archive", not archive.exists(), str(archive))
        check("dry-run does not rewrite the store", store.read_text(encoding="utf-8") == before, str(store))

        for bad in (
            {"max_tasks": 2, "archive_path": "res://agent/g47.json"},
            {"max_tasks": 2, "archive_path": "user://agent/../g47.json"},
            {"max_tasks": 2, "archive_path": "user://agent/g47.txt"},
            {"max_tasks": 2, "archive_path": 7},
        ):
            rejected = cleanup_error(engine, bad)
            check(
                f"invalid archive path {bad.get('archive_path')} rejected",
                rejected.get("ok") is False and rejected.get("code") == "invalid_params",
                rejected,
            )
        check("invalid archive paths change nothing", store.read_text(encoding="utf-8") == before, str(store))

        applied = cleanup(engine, {"max_tasks": 2, "archive_path": "user://agent/g47-archive.json"})
        check("cleanup removes two oldest", applied.get("removed_count") == 2, applied)
        check("cleanup reports two archived", applied.get("archived_count") == 2, applied)
        check("archive path is echoed", applied.get("archive_path") == "user://agent/g47-archive.json", applied)
        check("archive file exists", archive.exists(), str(archive))
        archived = json.loads(archive.read_text(encoding="utf-8"))
        check("archive has version", archived.get("version") == 1, archived)
        check(
            "archive has two tasks", archived.get("task_count") == 2 and len(archived.get("tasks", [])) == 2, archived
        )
        check("archive keeps oldest title", "G47 plan 1" in archive_titles(archive), archive_titles(archive))
        check("archive keeps second title", "G47 plan 2" in archive_titles(archive), archive_titles(archive))
        check("current plan survives", status(engine, ids[3]) is not None, ids[3])
        check("newest candidate survives", status(engine, ids[2]) is not None, ids[2])
        check("oldest task is gone", status(engine, ids[0]) is None, ids[0])

        second = cleanup(engine, {"max_tasks": 1, "archive_path": "user://agent/g47-archive.json"})
        check("second cleanup removes one", second.get("removed_count") == 1, second)
        check("second cleanup appends one", second.get("archived_count") == 1, second)
        appended = json.loads(archive.read_text(encoding="utf-8"))
        check(
            "archive accumulates three unique tasks",
            appended.get("task_count") == 3 and len({task.get("id") for task in appended.get("tasks", [])}) == 3,
            appended,
        )
        check("current plan still survives", status(engine, ids[3]) is not None, ids[3])

        unchanged = archive.read_text(encoding="utf-8")
        noop = cleanup(engine, {"max_tasks": 50, "archive_path": "user://agent/g47-archive.json"})
        check("no removals is a no-op", noop.get("removed_count") == 0 and noop.get("archived_count") == 0, noop)
        check("no removals does not rewrite archive", archive.read_text(encoding="utf-8") == unchanged, str(archive))

        blocker.parent.mkdir(parents=True, exist_ok=True)
        blocker.write_text("not a directory", encoding="utf-8")
        rollback_current = plan(engine, "G47 archive rollback")
        time.sleep(0.02)
        failed_archive = cleanup_error(engine, {"max_tasks": 1, "archive_path": "user://agent/blocker/g47.json"})
        check(
            "archive write failure is io_error",
            failed_archive.get("ok") is False and failed_archive.get("code") == "io_error",
            failed_archive,
        )
        check("archive failure rolls back deletion", status(engine, ids[3]) is not None, ids[3])

    with V2Engine(exe=args.exe, project=project, token="g47-b") as engine:
        restored = status(engine, rollback_current)
        check(
            "current plan survives restart",
            restored is not None and restored.get("title") == "G47 archive rollback",
            restored,
        )
        check("archive failure did not delete the candidate", status(engine, ids[3]) is not None, ids[3])
        check("archive survives restart", archive.exists() and len(archive_titles(archive)) == 3, str(archive))
finally:
    shutil.rmtree(root, ignore_errors=True)
    shutil.rmtree(user, ignore_errors=True)

print(f"G47_RESULT passed={passed} failed={failed}")
sys.exit(1 if failed else 0)
