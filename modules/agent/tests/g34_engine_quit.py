"""G34 engine.quit process exit.

Checks the contract (dry-run, confirmation gate, range validation) and then
proves the real process exits with the requested code. The quit tool is the
only tool that terminates the host, so this test owns its engine instance.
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


def call_tool(engine: V2Engine, arguments: dict, *, dry_run: bool = False, confirm: bool = False) -> dict:
    params = {"name": "engine.quit", "arguments": arguments, "dry_run": dry_run}
    if confirm:
        params["confirm"] = True
    reply = engine.call("tools/call", params)
    if "error" in reply:
        return {"code": "rpc_error", "message": str(reply["error"])}
    return reply.get("result", {}).get("structuredContent", {})


root = Path(tempfile.mkdtemp(prefix="g34-engine-quit-"))
project = root / "project"
try:
    shutil.copytree(REPO / "tests" / "fixtures" / "g15-project", project)
    with V2Engine(exe=args.exe, project=project, token="g34") as engine:
        names = {tool["name"] for tool in engine.call("tools/list", {})["result"]["tools"]}
        check("tool count is at least 59", len(names) >= 59, len(names))
        check("engine.quit is listed", "engine.quit" in names, sorted(names))

        dry = call_tool(engine, {"exit_code": 7}, dry_run=True)
        check("dry-run succeeds", dry.get("ok") is True, str(dry))
        data = dry.get("data", {})
        check("dry-run reports would_quit", data.get("would_quit") is True, str(data))
        check("dry-run reports exit code", data.get("exit_code") == 7, str(data))
        check("dry-run reports pid", isinstance(data.get("pid"), int) and data.get("pid") > 0, str(data))
        time.sleep(0.3)
        check("dry-run keeps process alive", engine.proc.poll() is None, str(engine.proc.poll()))

        blocked = call_tool(engine, {"exit_code": 7})
        check("unconfirmed call is refused", blocked.get("code") == "confirmation_required", str(blocked))
        check("blocked call names the tool", blocked.get("data", {}).get("tool") == "engine.quit", str(blocked))
        check("blocked call keeps process alive", engine.proc.poll() is None, str(engine.proc.poll()))

        invalid = call_tool(engine, {"exit_code": 256}, dry_run=True)
        check("exit code 256 is invalid", invalid.get("code") == "invalid_params", str(invalid))
        check("invalid call keeps process alive", engine.proc.poll() is None, str(engine.proc.poll()))

        try:
            reply = engine.call(
                "tools/call",
                {"name": "engine.quit", "arguments": {"exit_code": 7}, "confirm": True},
            )
            quit_result = reply.get("result", {}).get("structuredContent", {})
            check("confirmed call returns ok", quit_result.get("ok") is True, str(quit_result))
            check("confirmed call reports quitting", quit_result.get("data", {}).get("quitting") is True, str(quit_result))
        except RuntimeError as exc:
            # The bridge may close before the reply is read; the exit code below is
            # the authoritative assertion.
            print(f"INFO confirmed call closed the bridge early: {exc}")

        deadline = time.perf_counter() + 20.0
        while engine.proc.poll() is None and time.perf_counter() < deadline:
            time.sleep(0.1)
        exit_code = engine.proc.poll()
        check("process exits after confirmed quit", exit_code is not None, str(exit_code))
        check("process uses the requested exit code", exit_code == 7, str(exit_code))
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G34 RESULT {passed}/{failed}")
sys.exit(1 if failed else 0)
