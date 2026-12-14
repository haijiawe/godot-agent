#!/usr/bin/env python3
"""C6 acceptance driver: real game process, no editor, no crash.

Starts the game binary (no ``--editor``) with the C6 probe scene and checks
that AgentHost reports game mode, exposes the expected tool surface for each
tier, hides every ``editor.*`` tool, and still serves workspace/scene/symbol
reads. Standard library only.
"""

from __future__ import annotations

import argparse
import json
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

# Tool counts are deliberately not pinned here: the surface grows every
# milestone, so a number only records how big it was when the probe was written.
# What the driver does check is the shape that must hold at any size: the three
# tiers are strictly nested, and the riskier tiers add the tools they advertise.
CASES = (
    ("read_only", (), "read-only"),
    ("write", ("--agent-write",), "write"),
    ("danger", ("--agent-allow-danger",), "danger"),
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


def run_case(exe: Path, name: str, flags: tuple[str, ...], tier: str, keep: bool, timeout: float) -> str:
    tmp, project = copy_project()
    # No --editor by construction: the whole point is that this is a game process.
    cmd = [str(exe), "--headless", "--path", str(project), *flags, "res://c6_game.tscn"]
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
    if "C6_TOOL_COUNT=" not in output:
        raise RuntimeError(f"C6 {name} did not report a tool count\n{output[-4000:]}")
    if output.count("C6_PASS=") != len(REQUIRED_CHECKS):
        raise RuntimeError(f"C6 {name} unexpected check count {output.count('C6_PASS=')}\n{output[-4000:]}")
    tools = tool_names(output)
    if not tools:
        raise RuntimeError(f"C6 {name} did not list its tools\n{output[-4000:]}")
    print(f"C6_CASE_PASS={name} tier={tier} tools={len(tools)} log={log_path}")
    if keep:
        return output
    shutil.rmtree(tmp, ignore_errors=True)
    return output


def tool_names(output: str) -> set[str]:
    for line in output.splitlines():
        if line.startswith("C6_TOOLS="):
            raw = line[len("C6_TOOLS="):]
            names = json.loads(raw)
            return {str(name) for name in names}
    return set()


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--case", choices=[case[0] for case in CASES], action="append")
    parser.add_argument("--keep", action="store_true")
    parser.add_argument(
        "--allow-partial",
        action="store_true",
        help="accept a green exit code without the tier nesting check (single-case iteration)",
    )
    parser.add_argument("--timeout", type=float, default=90.0)
    args = parser.parse_args()

    if not args.exe.exists():
        print(f"C6_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    selected = [case for case in CASES if not args.case or case[0] in args.case]
    passed = 0
    seen: dict[str, set[str]] = {}
    for name, flags, tier in selected:
        try:
            output = run_case(args.exe, name, flags, tier, args.keep, args.timeout)
            seen[name] = tool_names(output)
            passed += 1
        except Exception as exc:  # noqa: BLE001 - driver reports every case
            print(f"C6_CASE_FAIL={name}: {exc}", file=sys.stderr)
    partial = len(seen) != len(CASES)
    if not partial:
        try:
            check_tiers(seen)
        except AssertionError as exc:
            print(f"C6_CASE_FAIL=tiers: {exc}", file=sys.stderr)
            passed = min(passed, len(selected) - 1)
    else:
        # The nesting invariant is the reason this probe exists; a subset run
        # cannot check it, so it must not look like a pass.
        print(f"C6_TIERS=unchecked partial={len(seen)}/{len(CASES)}")
        if args.allow_partial:
            print("C6_PARTIAL=accepted")
        else:
            print(
                "C6_PARTIAL=refused (run all three cases, or pass --allow-partial)",
                file=sys.stderr,
            )
            passed = 0
    print(f"C6_SUMMARY={passed}/{len(selected)}")
    return 0 if passed == len(selected) else 1


def check_tiers(seen: dict[str, set[str]]) -> None:
    read_only = seen["read_only"]
    write = seen["write"]
    danger = seen["danger"]
    assert read_only <= write, sorted(read_only - write)
    assert write <= danger, sorted(write - danger)
    # Each step up must actually add something, otherwise the tier flag is inert.
    assert write - read_only, "write tier added nothing over read-only"
    assert danger - write, "danger tier added nothing over write"
    for name in ("runtime.run", "git.checkpoint"):
        assert name not in read_only, f"{name} must stay hidden at read-only"
        assert name in danger, f"{name} must be visible at danger"
    for name in ("workspace.apply_patch",):
        assert name not in read_only, f"{name} must stay hidden at read-only"
        assert name in write, f"{name} must be visible at write"


if __name__ == "__main__":
    sys.exit(main())
