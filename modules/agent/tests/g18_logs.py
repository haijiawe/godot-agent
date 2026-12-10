"""G18 in-memory engine log query.

The fixture EditorPlugin emits one info, one warning and one error line during
startup. The test then exercises level filtering, tail limits and the sequence
cursor through the real external bridge.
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


def query(engine: V2Engine, **extra: object) -> dict:
    return engine.tool("logs.query", dict(extra))["data"]


def lines_text(data: dict) -> str:
    return "\n".join(str(item.get("text", "")) for item in data.get("lines", []))


def structured_reply(engine: V2Engine, arguments: dict) -> dict:
    reply = engine.call("tools/call", {"name": "logs.query", "arguments": arguments, "dry_run": False})
    if "error" in reply:
        return {"code": "rpc_error", "error": str(reply["error"])}
    return reply.get("result", {}).get("structuredContent", {})


root = Path(tempfile.mkdtemp(prefix="g18-logs-test-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g18-project", project)
    with V2Engine(exe=args.exe, project=project, token="g18") as engine:
        tools = engine.call("tools/list", {})["result"]["tools"]
        names = {tool["name"] for tool in tools}
        check("tools list has logs.query", "logs.query" in names, sorted(names))
        check("tools list has at least 59 tools", len(names) >= 59, len(names))

        all_logs = query(engine)
        deadline = time.monotonic() + 5.0
        while "G18_ERROR_MARKER" not in lines_text(all_logs) and time.monotonic() < deadline:
            time.sleep(0.1)
            all_logs = query(engine)
        check("source is engine", all_logs["source"] == "engine", str(all_logs))
        check("capacity is 2000", all_logs["capacity"] == 2000, str(all_logs))
        check("total lines is positive", int(all_logs["total_lines"]) > 0, str(all_logs))
        check("info marker is captured", "G18_INFO_MARKER" in lines_text(all_logs), lines_text(all_logs))
        check("warning marker is captured", "G18_WARNING_MARKER" in lines_text(all_logs), lines_text(all_logs))
        check("error marker is captured", "G18_ERROR_MARKER" in lines_text(all_logs), lines_text(all_logs))
        check("returned does not exceed matched", int(all_logs["returned"]) <= int(all_logs["matched"]), str(all_logs))
        check("oldest seq is not after first line", int(all_logs["oldest_seq"]) <= int(all_logs["lines"][0]["seq"]), str(all_logs))

        info_logs = query(engine, level="info")
        info_text = lines_text(info_logs)
        check("info filter keeps info", "G18_INFO_MARKER" in info_text, info_text)
        check("info filter drops warning", "G18_WARNING_MARKER" not in info_text, info_text)
        check("info filter drops error", "G18_ERROR_MARKER" not in info_text, info_text)
        check("info lines are tagged info", all(item["level"] == "info" for item in info_logs["lines"]), str(info_logs))

        warning_logs = query(engine, level="warning")
        warning_text = lines_text(warning_logs)
        check("warning filter keeps warning", "G18_WARNING_MARKER" in warning_text, warning_text)
        check("warning filter drops info", "G18_INFO_MARKER" not in warning_text, warning_text)
        check("warning filter drops error", "G18_ERROR_MARKER" not in warning_text, warning_text)
        check("warning lines are tagged warning", all(item["level"] == "warning" for item in warning_logs["lines"]), str(warning_logs))

        error_logs = query(engine, level="error")
        error_text = lines_text(error_logs)
        check("error filter keeps error", "G18_ERROR_MARKER" in error_text, error_text)
        check("error filter drops info", "G18_INFO_MARKER" not in error_text, error_text)
        check("error lines are tagged error", all(item["level"] == "error" for item in error_logs["lines"]), str(error_logs))

        uppercase = query(engine, level="ERROR")
        check("level is case insensitive", "G18_ERROR_MARKER" in lines_text(uppercase), lines_text(uppercase))

        limited = query(engine, lines=1)
        check("lines limits returned rows", int(limited["returned"]) == 1, str(limited))
        check("line limit reports truncation", limited["truncated"] is True, str(limited))
        check("line limit keeps newest rows", int(limited["lines"][0]["seq"]) == int(limited["next_seq"]) - 1, str(limited))

        baseline = query(engine)
        cursor = int(baseline["next_seq"])
        tail = query(engine, since_seq=cursor)
        check("cursor returns no old rows", int(tail["returned"]) == 0, str(tail))
        check("cursor preserves next seq", int(tail["next_seq"]) >= cursor, str(tail))

        bad_level = structured_reply(engine, {"level": "debug"})
        check("unknown level is invalid_params", bad_level.get("code") == "invalid_params", str(bad_level))
        check("unknown level lists allowed values", "all" in bad_level.get("data", {}).get("allowed", []), str(bad_level))

        bad_lines = structured_reply(engine, {"lines": 0})
        check("zero lines is invalid_params", bad_lines.get("code") == "invalid_params", str(bad_lines))
        bad_since = structured_reply(engine, {"since_seq": -1})
        check("negative cursor is invalid_params", bad_since.get("code") == "invalid_params", str(bad_since))
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"\nG18 logs: {passed} passed, {failed} failed")
sys.exit(1 if failed else 0)
