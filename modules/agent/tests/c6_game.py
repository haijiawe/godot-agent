#!/usr/bin/env python3
"""C6 acceptance driver: real game process, no editor, no crash.

Starts the game binary (no ``--editor``) with the C6 probe scene and checks
that AgentHost reports game mode, exposes the expected tool surface for each
tier, hides every ``editor.*`` tool, and still serves workspace/scene/symbol
reads. Standard library only.
"""

from __future__ import annotations

import argparse
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g1-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")

REQUIRED_CHECKS = {
    "singleton_present",
    "mode_game",
    "tier_expected",
    "default_session_exists",
    "tool_count",
    "has_workspace_read",
    "has_workspace_symbols",
    "has_workspace_search",
    "has_workspace_diagnostics",
    "has_scene_query",
    "write_visibility",
    "runtime_visibility",
    "git_visibility",
    "no_editor_tools",
    "workspace_read_ok",
    "scene_query_ok",
    "scene_query_current_unsupported",
    "workspace_symbols_ok",
    "mode_still_game",
    "calls_recorded",
}

CASES = (
    ("read_only", (), "read-only", 23),
    ("write", ("--agent-write",), "write", 42),
    ("danger", ("--agent-allow-danger",), "danger", 53),
)


def copy_project() -> tuple[Path, Path]:
    tmp = Path(tempfile.mkdtemp(prefix="c6-game-"))
    project = tmp / "project"
    shutil.copytree(
        FIXTURE,
        project,
        ignore=shutil.ignore_patterns(
            ".godot",
            "g1_target.txt",
            "g1_bind.txt",
            "g1_big.txt",
            "*.uid",
        ),
    )
    return tmp, project


def decode(data: bytes) -> str:
    return data.decode("utf-8", errors="replace")


def run_case(exe: Path, name: str, flags: tuple[str, ...], tier: str, count: int, keep: bool, timeout: float) -> str:
    tmp, project = copy_project()
    cmd = [str(exe), "--headless", "--path", str(project), *flags, "res://c6_game.tscn"]
    if "--editor" in cmd:
        raise AssertionError("C6 must launch without --editor")
    try:
        completed = subprocess.run(cmd, cwd=project, capture_output=True, timeout=timeout)
        output = decode(completed.stdout) + decode(completed.stderr)
    except subprocess.TimeoutExpired as exc:
        output = decode(exc.stdout or b"") + decode(exc.stderr or b"")
        raise RuntimeError(f"C6 {name} timed out after {timeout}s\n{output[-4000:]}") from exc

    log_path = tmp / "c6.log"
    log_path.write_text(output, encoding="utf-8")
    if completed.returncode != 0:
        raise RuntimeError(f"C6 {name} exited with {completed.returncode}\n{output[-4000:]}")
    if "C6_RESULT=PASS" not in output:
        raise RuntimeError(f"C6 {name} did not report PASS\n{output[-4000:]}")
    if "C6_FAILURES=0" not in output:
        raise RuntimeError(f"C6 {name} reported failures\n{output[-4000:]}")
    missing = sorted(check for check in REQUIRED_CHECKS if f"C6_PASS={check}" not in output)
    if missing:
        raise RuntimeError(f"C6 {name} missing checks: {missing}\n{output[-4000:]}")
    if f"C6_TIER={tier}" not in output:
        raise RuntimeError(f"C6 {name} expected tier {tier}\n{output[-4000:]}")
    if f"C6_TOOL_COUNT={count}" not in output:
        raise RuntimeError(f"C6 {name} expected {count} tools\n{output[-4000:]}")
    if output.count("C6_PASS=") != len(REQUIRED_CHECKS):
        raise RuntimeError(f"C6 {name} unexpected check count {output.count('C6_PASS=')}\n{output[-4000:]}")
    print(f"C6_CASE_PASS={name} tier={tier} tools={count} log={log_path}")
    if keep:
        return str(log_path)
    shutil.rmtree(tmp, ignore_errors=True)
    return ""


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--case", choices=[case[0] for case in CASES], action="append")
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=90.0)
    args = parser.parse_args()

    if not args.exe.exists():
        print(f"C6_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    selected = [case for case in CASES if not args.case or case[0] in args.case]
    passed = 0
    for name, flags, tier, count in selected:
        try:
            run_case(args.exe, name, flags, tier, count, args.keep, args.timeout)
            passed += 1
        except Exception as exc:  # noqa: BLE001 - driver reports every case
            print(f"C6_CASE_FAIL={name}: {exc}", file=sys.stderr)
    print(f"C6_SUMMARY={passed}/{len(selected)}")
    return 0 if passed == len(selected) else 1


if __name__ == "__main__":
    sys.exit(main())
