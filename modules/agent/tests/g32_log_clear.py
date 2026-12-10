"""G32 editor log clear.

Starts from the G18 fixture, waits for a known marker, clears the in-memory
tail with and without dry-run, and checks that sequence numbers keep moving
forward so incremental pollers do not silently miss entries.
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


def logs(engine: V2Engine) -> dict:
    return engine.tool("logs.query", {"lines": 2000})["data"]


def text(data: dict) -> str:
    return "\n".join(str(item.get("text", "")) for item in data.get("lines", []))


root = Path(tempfile.mkdtemp(prefix="g32-log-clear-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g18-project", project)
    with V2Engine(exe=args.exe, project=project, token="g32") as engine:
        names = {tool["name"] for tool in engine.call("tools/list", {})["result"]["tools"]}
        check("tool count is at least 59", len(names) >= 59, len(names))
        check("logs.clear is present", "logs.clear" in names, sorted(names))

        current = logs(engine)
        deadline = time.monotonic() + 5.0
        while "G18_ERROR_MARKER" not in text(current) and time.monotonic() < deadline:
            time.sleep(0.1)
            current = logs(engine)
        before_total = int(current["total_lines"])
        before_next = int(current["next_seq"])
        check("log tail is not empty", before_total > 0, str(current))
        check("known marker is present", "G18_ERROR_MARKER" in text(current), text(current))

        dry_before = logs(engine)
        dry = engine.tool("logs.clear", {}, dry_run=True)["data"]
        check("dry run reports dry_run", dry.get("dry_run") is True, str(dry))
        check("dry run reports would_clear", dry.get("would_clear") is True, str(dry))
        check("dry run reports removed count", int(dry.get("cleared_count", -1)) >= int(dry_before["total_lines"]), str(dry))
        check("dry run does not clear live tail", int(logs(engine)["total_lines"]) >= int(dry_before["total_lines"]), str(logs(engine)))

        clear_before = logs(engine)
        cleared = engine.tool("logs.clear", {})["data"]
        check("clear reports cleared", cleared.get("cleared") is True, str(cleared))
        check("clear reports removed count", int(cleared.get("cleared_count", -1)) >= int(clear_before["total_lines"]), str(cleared))
        check("clear keeps next sequence", int(cleared.get("next_seq", -1)) >= int(clear_before["next_seq"]), str(cleared))
        empty = logs(engine)
        check("clear empties returned rows", empty.get("returned") == 0, str(empty))
        check("clear empties total lines", empty.get("total_lines") == 0, str(empty))
        check("clear moves oldest to next", empty.get("oldest_seq") == empty.get("next_seq"), str(empty))
        check("clear keeps sequence monotonic", int(empty.get("next_seq", 0)) >= int(clear_before["next_seq"]), str(empty))

        since_old = engine.tool("logs.query", {"since_seq": int(clear_before["next_seq"]) - 1})["data"]
        check("old cursor sees no cleared rows", since_old.get("returned") == 0, str(since_old))

        again = engine.tool("logs.clear", {})["data"]
        check("second clear removes zero rows", again.get("cleared_count") == 0, str(again))
        check("second clear keeps next sequence", again.get("next_seq") == empty.get("next_seq"), str(again))

        dry_empty = engine.tool("logs.clear", {}, dry_run=True)["data"]
        check("dry clear on empty reports zero", dry_empty.get("cleared_count") == 0, str(dry_empty))
        check("dry clear on empty reports nothing to clear", dry_empty.get("would_clear") is False, str(dry_empty))
        check("dry clear on empty keeps empty", logs(engine)["total_lines"] == 0, str(logs(engine)))
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G32_RESULT passed={passed} failed={failed}")
sys.exit(0 if failed == 0 else 1)
