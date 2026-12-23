#!/usr/bin/env python3
"""G2 patch-boundary acceptance driver for the v2 agent workspace.

Runs a real (headless) Godot editor with the G2 probe plugin and checks
patch boundaries, workspace.search, workspace.diagnostics, and Git checkpoints.
Standard library only.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g2-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")

PASS_RE = re.compile(r"^G2_PASS=(.+)$")
FAIL_RE = re.compile(r"^G2_FAIL=(.+?)(?:\s+(\{.*\}))?$")
FAILURES_RE = re.compile(r"^G2_FAILURES=(\d+)$")
RESULT_RE = re.compile(r"^G2_RESULT=(PASS|FAIL)$")

REQUIRED_CHECKS = {
    "default_session_exists",
    "danger_tier",
    "product_tool_count",
    "git_checkpoint_visible",
    "git_restore_visible",
    "git_checkpoint_no_changes",
    "git_checkpoint_message_empty",
    "git_checkpoint_path_denied",
    "git_checkpoint_dry_run",
    "git_checkpoint_creates",
    "git_checkpoint_files",
    "git_restore_dry_conflict",
    "git_restore_requires_force",
    "git_restore_force",
    "git_restore_force_content",
    "git_restore_missing",
    "git_restore_invalid_id",
    "git_restore_subset_rejected",
    "git_restore_no_conflict",
    "git_checkpoint_journal_cleared",
    "update_applies",
    "update_idempotent",
    "base_hash_mismatch_conflict",
    "base_hash_match_applies",
    "delete_applies",
    "delete_idempotent",
    "multi_conflict_atomic",
    "multi_applies",
    "create_existing_conflict",
    "rename_rejected",
    "batch_failure_atomic",
    "dry_create_no_backup",
    "w6_replace_failed",
    "w6_rolled_back",
    "search_visible",
    "symbols_visible",
    "symbols_ok",
    "symbols_script",
    "symbols_class",
    "symbols_signal",
    "symbols_enum",
    "symbols_const_var",
    "symbols_nested",
    "symbols_function",
    "symbols_kind_filter",
    "symbols_query",
    "symbols_pagination",
    "symbols_directory",
    "symbols_cache_hit",
    "symbols_cache_invalidate",
    "symbols_invalid_kind",
    "symbols_missing",
    "symbols_path_denied",
    "symbols_user_path_denied",
    "search_text_finds",
    "search_case_insensitive",
    "search_case_sensitive",
    "search_context_lines",
    "search_include_filter",
    "search_exclude_filter",
    "search_regex",
    "search_symbol",
    "search_pagination",
    "search_invalid_regex",
    "search_catastrophic_rejected",
    "search_default_excludes",
    "diag_clean_zero",
    "diag_clean_no_reason",
    "diag_error_detected",
    "diag_error_location",
    "diag_warning_detected",
    "diag_missing_not_found",
    "diag_user_path_denied",
    "diag_traversal_denied",
    "diag_invalid_utf8",
    "diag_no_active_scene",
}


class CheckFailure(RuntimeError):
    pass


def require(condition: bool, message: str) -> None:
    if not condition:
        raise CheckFailure(message)


def copy_project() -> tuple[Path, Path]:
    tmp = Path(tempfile.mkdtemp(prefix="g2-smoke-")).resolve()
    project = tmp / "project"
    shutil.copytree(
        FIXTURE,
        project,
        ignore=shutil.ignore_patterns(".godot", "*.uid", "g2_dry.txt", "g2_bad?.txt"),
    )
    return tmp, project


def find_git() -> Path:
    candidates = [shutil.which("git"), r"D:\Dev\Git\cmd\git.exe"]
    for candidate in candidates:
        if candidate and Path(candidate).is_file():
            return Path(candidate)
    raise CheckFailure("git executable not found")


def run_git(git: Path, project: Path, *args: str) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [str(git), "-C", str(project), *args],
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        check=False,
    )


def prepare_repo(project: Path) -> tuple[Path, str]:
    git = find_git()
    steps = [
        ("init", "--quiet"),
        ("config", "user.name", "g2 fixture"),
        ("config", "user.email", "g2@example.invalid"),
        ("config", "core.autocrlf", "false"),
        ("add", "."),
        ("commit", "--quiet", "-m", "fixture baseline"),
    ]
    for step in steps:
        result = run_git(git, project, *step)
        require(result.returncode == 0, f"git {' '.join(step)} failed: {result.stderr.strip()}")
    head = run_git(git, project, "rev-parse", "HEAD").stdout.strip()
    require(len(head) == 40, f"unexpected baseline HEAD: {head!r}")
    (project / "user_staged.txt").write_bytes(b"user draft\n")
    result = run_git(git, project, "add", "user_staged.txt")
    require(result.returncode == 0, f"git add user file failed: {result.stderr.strip()}")
    return git, head


def check_repo_state(git: Path, project: Path, baseline_head: str, text: str) -> None:
    head = run_git(git, project, "rev-parse", "HEAD").stdout.strip()
    require(head == baseline_head, f"checkpoint moved HEAD from {baseline_head} to {head}")

    staged = run_git(git, project, "diff", "--cached", "--name-only").stdout.splitlines()
    require(staged == ["user_staged.txt"], f"checkpoint changed the index: {staged!r}")
    staged_content = run_git(git, project, "show", ":user_staged.txt").stdout
    require(staged_content == "user draft\n", f"staged content changed: {staged_content!r}")

    match = re.search(r"^G2_CHECKPOINT_ID=(.+)$", text, re.MULTILINE)
    require(match is not None, "probe did not report a checkpoint id")
    checkpoint_id = json.loads(match.group(1).strip())
    ref = f"refs/agent/checkpoints/{checkpoint_id}"
    resolved = run_git(git, project, "rev-parse", "--verify", ref)
    require(resolved.returncode == 0, f"checkpoint ref missing: {resolved.stderr.strip()}")
    changed = run_git(git, project, "show", "--format=", "--name-only", ref).stdout.splitlines()
    require(changed == ["g2_update.txt"], f"checkpoint contains unexpected paths: {changed!r}")


def run_editor(exe: Path, project: Path, timeout: int, git: Path) -> tuple[int, str]:
    cmd = [
        str(exe),
        "--headless",
        "--editor",
        "--path",
        str(project),
        "--agent-write",
        "--agent-allow-danger",
        "--agent-g2-probe",
    ]
    started = time.monotonic()
    env = os.environ.copy()
    env["GIT_EXECUTABLE"] = str(git)
    try:
        proc = subprocess.run(
            cmd,
            cwd=str(project),
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout,
            env=env,
        )
    except subprocess.TimeoutExpired as exc:
        raise CheckFailure(f"editor timed out after {timeout}s") from exc
    text = (proc.stdout or "") + "\n" + (proc.stderr or "")
    print(f"  editor exit={proc.returncode} elapsed={time.monotonic() - started:.1f}s")
    if proc.returncode != 0:
        print("  --- editor tail ---")
        print("\n".join(text.splitlines()[-50:]))
        print("  -------------------")
    return proc.returncode, text


def parse(text: str) -> tuple[list[str], list[str], int | None, str | None]:
    passed: list[str] = []
    failed: list[str] = []
    failures_count: int | None = None
    result: str | None = None
    for raw in text.splitlines():
        line = raw.strip()
        match = PASS_RE.match(line)
        if match:
            passed.append(match.group(1).strip())
            continue
        match = FAIL_RE.match(line)
        if match:
            failed.append(match.group(1).strip())
            continue
        match = FAILURES_RE.match(line)
        if match:
            failures_count = int(match.group(1))
            continue
        match = RESULT_RE.match(line)
        if match:
            result = match.group(1)
    return passed, failed, failures_count, result


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", default=os.environ.get("GODOT_EXE", str(DEFAULT_EXE)))
    parser.add_argument("--timeout", type=int, default=180)
    parser.add_argument("--keep", action="store_true", help="keep the temporary project for inspection")
    parser.add_argument("--log", default="", help="write the full editor output to this file")
    args = parser.parse_args()

    exe = Path(args.exe)
    if not exe.is_file():
        print(f"ERROR: engine binary not found: {exe}", file=sys.stderr)
        return 2

    print(f"engine: {exe}")
    tmp, project = copy_project()
    try:
        git, baseline_head = prepare_repo(project)
        code, text = run_editor(exe, project, args.timeout, git)
        if args.log:
            Path(args.log).write_text(text, encoding="utf-8", errors="replace")
        passed, failed, failures_count, result = parse(text)
        print(
            f"  checks: {len(passed)} passed, {len(failed)} failed, declared_failures={failures_count}, result={result}"
        )
        if failed:
            print("  failed: " + ", ".join(failed))
        require(code == 0, f"editor exited {code}")
        require(result == "PASS", f"probe result was {result!r}")
        require(failures_count == 0, f"probe reported {failures_count} failures")
        require(len(failed) == 0, "probe printed G2_FAIL lines")
        require(len(passed) >= 103, f"only {len(passed)} checks passed")
        missing = REQUIRED_CHECKS - set(passed)
        require(not missing, "required checks missing: " + ", ".join(sorted(missing)))
        check_repo_state(git, project, baseline_head, text)
        print(f"G2 PASS: {len(passed)} checks")
        print(json.dumps({"checks": len(passed)}, ensure_ascii=False))
        return 0
    except CheckFailure as exc:
        print(f"\nG2 FAIL: {exc}", file=sys.stderr)
        return 1
    finally:
        if args.keep:
            print(f"kept: {project}")
        else:
            shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
