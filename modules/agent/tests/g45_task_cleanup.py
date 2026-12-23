"""G45 task cleanup: bounded task retention without losing a live plan.

Background tasks accumulate in user://agent_tasks.json. task.cleanup removes
old/abandoned plans by age or total count, but never removes any session's
current plan. Dry-run must not mutate memory or disk.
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


def user_task_file(name: str) -> Path:
    if os.name == "nt":
        base = Path(os.environ.get("APPDATA", Path.home() / "AppData" / "Roaming")) / "Godot" / "app_userdata"
    else:
        base = Path(os.environ.get("XDG_DATA_HOME", Path.home() / ".local" / "share")) / "godot" / "app_userdata"
    return base / name / "agent_tasks.json"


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


def cleanup(engine: V2Engine, args: dict, dry_run: bool = False) -> dict:
    return engine.tool("task.cleanup", args, dry_run=dry_run)["data"]


root = Path(tempfile.mkdtemp(prefix="g45-task-cleanup-"))
project = root / "project"
fixture_name = "G45 Fixture"
store = user_task_file(fixture_name)
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g20-project", project)
    project_file = project / "project.godot"
    text = project_file.read_text(encoding="utf-8").replace(
        'config/name="G20 Fixture"', f'config/name="{fixture_name}"'
    )
    project_file.write_text(text, encoding="utf-8")
    store.unlink(missing_ok=True)

    with V2Engine(exe=args.exe, project=project, token="g45-a") as engine:
        tools = engine.call("tools/list", {})["result"]["tools"]
        names = {tool["name"] for tool in tools}
        check("task.cleanup is exposed", "task.cleanup" in names, sorted(names))
        check("tool count grows to at least 59", len(names) >= 59, len(names))

        ids = []
        for index in range(4):
            ids.append(plan(engine, f"G45 plan {index + 1}"))
            time.sleep(0.02)
        check("four plans created", all(ids) and len(set(ids)) == 4, ids)

        before = json.loads(store.read_text(encoding="utf-8"))
        stored_tasks = before.get("tasks", {})
        stamps = [
            int(item.get("created_at", 0))
            for item in (stored_tasks.values() if isinstance(stored_tasks, dict) else stored_tasks)
            if isinstance(item, dict)
        ]
        check(
            "persisted timestamps use unix epoch",
            bool(stamps) and all(stamp > 1_000_000_000_000 for stamp in stamps),
            str(stamps),
        )
        dry = cleanup(engine, {"max_tasks": 2}, dry_run=True)
        check("dry-run reports two removals", dry.get("removed_count") == 2, dry)
        check("dry-run reports remaining two", dry.get("remaining") == 2, dry)
        check("dry-run exposes would_remove", len(dry.get("would_remove", [])) == 2, dry)
        check("dry-run keeps current protected", dry.get("protected_current") == 1, dry)
        after_dry = json.loads(store.read_text(encoding="utf-8"))
        check("dry-run does not rewrite the store", before == after_dry, str(store))
        check("dry-run keeps every task readable", all(status(engine, task_id) is not None for task_id in ids), ids)

        applied = cleanup(engine, {"max_tasks": 2})
        check("cleanup removes two oldest candidates", applied.get("removed_count") == 2, applied)
        check("cleanup leaves current and newest", applied.get("remaining") == 2, applied)
        check("cleanup keeps current plan", status(engine, ids[3]) is not None, ids[3])
        check("cleanup keeps newest candidate", status(engine, ids[2]) is not None, ids[2])
        check("cleanup drops oldest", status(engine, ids[0]) is None, ids[0])
        check("cleanup drops second oldest", status(engine, ids[1]) is None, ids[1])

        protected_only = cleanup(engine, {"max_tasks": 1})
        check("current plan cannot be pruned", protected_only.get("remaining") == 1, protected_only)
        check("only the non-current candidate is removed", protected_only.get("removed_count") == 1, protected_only)
        check("current plan still readable", status(engine, ids[3]) is not None, ids[3])

        first = plan(engine, "G45 age one")
        time.sleep(0.03)
        second = plan(engine, "G45 age two")
        untouched = cleanup(engine, {"max_tasks": 100, "older_than_ms": 3600000})
        check("young tasks survive age filter", untouched.get("removed_count") == 0, untouched)
        time.sleep(0.03)
        aged = cleanup(engine, {"max_tasks": 100, "older_than_ms": 1})
        check("old candidates are pruned", aged.get("removed_count") == 2, aged)
        check("age cleanup keeps current plan", status(engine, second) is not None, second)
        check("age cleanup drops prior current", status(engine, ids[3]) is None, ids[3])
        check("age cleanup drops intermediate plan", status(engine, first) is None, first)

        for bad in ({"max_tasks": 0}, {"max_tasks": "many"}, {"older_than_ms": -1}, {"older_than_ms": "old"}):
            reply = engine.call("tools/call", {"name": "task.cleanup", "arguments": bad})
            structured = reply.get("result", {}).get("structuredContent", {})
            check(
                f"invalid {bad} rejected",
                structured.get("ok") is False and structured.get("code") == "invalid_params",
                structured,
            )

    # Simulate a crash in the rename window: the main file is gone and only the
    # complete atomic backup remains. The next editor start must restore it.
    backup_store = store.with_name(store.name + ".bak")
    backup_store.write_text(store.read_text(encoding="utf-8"), encoding="utf-8")
    store.unlink()
    with V2Engine(exe=args.exe, project=project, token="g45-b") as engine:
        restored = status(engine, second)
        check(
            "cleanup result survives restart", restored is not None and restored.get("title") == "G45 age two", restored
        )
        check("pruned task stays pruned after restart", status(engine, ids[3]) is None, ids[3])
        again = cleanup(engine, {"max_tasks": 50})
        check("restart cleanup is idempotent", again.get("removed_count") == 0, again)
finally:
    shutil.rmtree(root, ignore_errors=True)
    store.unlink(missing_ok=True)

print(f"G45_RESULT passed={passed} failed={failed}")
sys.exit(1 if failed else 0)
