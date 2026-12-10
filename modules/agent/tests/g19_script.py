"""G19 high-level log-file read and script execution.

The fixture EditorPlugin writes user://logs/godot.log with a plain line, an
ANSI-coloured line, a CRLF line and a tail marker. script.run instantiates a
real res:// GDScript and calls methods on it in the editor process.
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


def check(name: str, condition: bool, detail: object = "") -> None:
    global passed, failed
    if condition:
        passed += 1
        print(f"PASS {name}")
    else:
        failed += 1
        print(f"FAIL {name} {detail}")


def call_tool(engine: V2Engine, name: str, arguments: dict) -> dict:
    reply = engine.call("tools/call", {"name": name, "arguments": arguments, "dry_run": False})
    if "error" in reply:
        return {"code": "rpc_error", "error": str(reply["error"])}
    envelope = reply.get("result", {}).get("structuredContent", {})
    data = dict(envelope.get("data") or {})
    data.setdefault("code", envelope.get("code"))
    return data


def file_text(data: dict) -> str:
    return "\n".join(str(line) for line in data.get("lines", []))


def file_data(engine: V2Engine, **extra: object) -> dict:
    return call_tool(engine, "logs.query", {"source": "file", **extra})


def script_data(engine: V2Engine, **extra: object) -> dict:
    return call_tool(engine, "script.run", dict(extra))


root = Path(tempfile.mkdtemp(prefix="g19-script-test-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g19-project", project)
    with V2Engine(exe=args.exe, project=project, token="g19") as engine:
        tools = engine.call("tools/list", {})["result"]["tools"]
        names = {tool["name"] for tool in tools}
        check("tools list has logs.query", "logs.query" in names, sorted(names))
        check("tools list has script.run", "script.run" in names, sorted(names))
        check("tools list has at least 59 tools", len(names) >= 59, len(names))

        bad_source = call_tool(engine, "logs.query", {"source": "bogus"})
        check("unknown source is invalid_params", bad_source.get("code") == "invalid_params", str(bad_source))
        check("unknown source reports param", bad_source.get("param") == "source", str(bad_source))

        logs = file_data(engine, lines=50)
        text = file_text(logs)
        check("source is file", logs.get("source") == "file", str(logs))
        check("path is user log", logs.get("path") == "user://logs/godot.log", str(logs))
        check("file exists", logs.get("exists") is True, str(logs))
        check("alpha line is present", "G19_FILE_ALPHA" in text, text)
        check("beta tail is present", "G19_FILE_BETA" in text, text)
        check("ANSI ESC is stripped", "\x1b" not in text, repr(text))
        check("ANSI text survives", "G19_FILE_RED" in text, text)
        check("CR is stripped", "\r" not in text, repr(text))
        check("returned matches line count", int(logs.get("returned", -1)) == len(logs.get("lines", [])), str(logs))

        filtered = file_data(engine, contains="g19_file_alpha")
        check("contains is case insensitive", int(filtered.get("matched", 0)) == 1, str(filtered))
        check("contains returns the marker", "G19_FILE_ALPHA" in file_text(filtered), file_text(filtered))
        missing = file_data(engine, contains="G19_NO_SUCH_LINE")
        check("missing filter returns nothing", int(missing.get("matched", -1)) == 0, str(missing))

        limited = file_data(engine, lines=1)
        check("line limit returns one row", int(limited.get("returned", -1)) == 1, str(limited))
        check("line limit reports truncation", limited.get("truncated") is True, str(limited))
        check("line limit keeps newest row", "G19_FILE_BETA" in file_text(limited), file_text(limited))

        bad_zero = file_data(engine, lines=0)
        check("zero lines is invalid_params", bad_zero.get("code") == "invalid_params", str(bad_zero))
        bad_many = file_data(engine, lines=2001)
        check("too many lines is invalid_params", bad_many.get("code") == "invalid_params", str(bad_many))

        run = script_data(engine, path="res://g19_script.gd", args=[2, 3])
        check("script run succeeds", run.get("ok") is True, str(run))
        check("script run returns path", run.get("path") == "res://g19_script.gd", str(run))
        check("script run returns method", run.get("method") == "run", str(run))
        result = run.get("result", {})
        check("script result is a dictionary", isinstance(result, dict), str(run))
        check("script result sum", isinstance(result, dict) and result.get("sum") == 5, str(run))
        check("script result tag", isinstance(result, dict) and result.get("tag") == "G19", str(run))
        script_logs = "\n".join(str(item.get("text", "")) for item in run.get("logs", []))
        check("script print is captured", "G19_SCRIPT_MARKER" in script_logs, script_logs)
        check("script print has args", "a=2 b=3" in script_logs, script_logs)

        ping = script_data(engine, path="res://g19_script.gd", method="ping")
        check("custom method succeeds", ping.get("ok") is True, str(ping))
        check("custom method returns pong", ping.get("result") == "pong", str(ping))

        no_method = script_data(engine, path="res://g19_script.gd", method="does_not_exist")
        check("missing method is precondition_failed", no_method.get("code") == "precondition_failed", str(no_method))
        check("missing method phase is call", no_method.get("phase") == "call", str(no_method))

        broken = script_data(engine, path="res://g19_broken.gd")
        check("broken script is precondition_failed", broken.get("code") == "precondition_failed", str(broken))
        check("broken script phase is load", broken.get("phase") == "load", str(broken))

        wrong_ext = script_data(engine, path="res://project.godot")
        check("non gd path is invalid_params", wrong_ext.get("code") == "invalid_params", str(wrong_ext))
        missing_file = script_data(engine, path="res://missing.gd")
        check("missing script is not_found", missing_file.get("code") == "not_found", str(missing_file))
        escaped = script_data(engine, path="res://../escape.gd")
        check("path escape is rejected", escaped.get("code") in ("invalid_params", "path_denied"), str(escaped))
        no_path = script_data(engine)
        check("missing path is invalid_params", no_path.get("code") == "invalid_params", str(no_path))
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"\nG19 script/logs.query source=file: {passed} passed, {failed} failed")
sys.exit(1 if failed else 0)
