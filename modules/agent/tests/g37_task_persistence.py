"""G37 task persistence across engine restarts.

A plan is written to user://agent_tasks.json; after a full engine restart the
same task id is still readable, the counter does not reuse ids, and a fresh
session still has no implicit current task.
"""

from __future__ import annotations

import argparse
import os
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


def user_task_file() -> Path:
    if os.name == "nt":
        base = Path(os.environ.get("APPDATA", Path.home() / "AppData" / "Roaming")) / "Godot" / "app_userdata"
    else:
        base = Path(os.environ.get("XDG_DATA_HOME", Path.home() / ".local" / "share")) / "godot" / "app_userdata"
    return base / "G20 Fixture" / "agent_tasks.json"


root = Path(tempfile.mkdtemp(prefix="g37-task-persist-"))
project = root / "project"
store = user_task_file()
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g20-project", project)
    store.unlink(missing_ok=True)

    with V2Engine(exe=args.exe, project=project, token="g37-a") as engine:
        plan = engine.tool(
            "task.plan",
            {
                "title": "G37 persisted plan",
                "steps": [{"id": "s1", "intent": "read project", "tool": "workspace.read"}],
                "acceptance": ["project read"],
            },
        )["data"]
        task_id = str(plan.get("task_id", ""))
        check("plan creates a task", plan.get("applied") is True and task_id.startswith("task-"), str(plan))
        check("store file exists", store.is_file(), str(store))
        current = engine.tool("task.status", {})["data"]
        check("current task is returned", current.get("task_id") == task_id, str(current))

    with V2Engine(exe=args.exe, project=project, token="g37-b") as engine:
        restored = engine.tool("task.status", {"task_id": task_id})["data"]
        check("restored task is found", restored.get("found") is True, str(restored))
        check("restored title survives", restored.get("title") == "G37 persisted plan", str(restored))
        check("restored state survives", restored.get("state") == "planning", str(restored))
        check("restored steps survive", [step.get("id") for step in restored.get("steps", [])] == ["s1"], str(restored))

        implicit = engine.call("tools/call", {"name": "task.status", "arguments": {}})
        check(
            "new session has no implicit current task", bool(implicit.get("result", {}).get("isError")), str(implicit)
        )

        second = engine.tool(
            "task.plan",
            {"title": "G37 second plan", "steps": [{"id": "s1", "intent": "noop"}]},
        )["data"]
        second_id = str(second.get("task_id", ""))
        check("counter does not reuse ids", second_id != task_id and second_id == "task-2", second_id)
        both = engine.tool("task.status", {"task_id": task_id})["data"]
        check("older task still readable", both.get("title") == "G37 persisted plan", str(both))
finally:
    shutil.rmtree(root, ignore_errors=True)
    store.unlink(missing_ok=True)

print(f"G37_RESULT passed={passed} failed={failed}")
sys.exit(1 if failed else 0)
