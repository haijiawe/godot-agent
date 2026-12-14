#!/usr/bin/env python3
"""G-DSH2 acceptance: multi-provider profiles, the dsh providers.<route> model.

Runs the real editor with an isolated EditorSettings, writes two provider
profiles, switches a conversation between them in one atomic selection, and
checks route validation, routability, per-session memory and deletion.
"""

from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g190-dsh2"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")

MARKERS = (
    "host_present",
    "upsert_first",
    "first_route_saved",
    "first_routable",
    "upsert_second",
    "missing_key_not_routable",
    "missing_key_reason",
    "invalid_route_rejected",
    "two_profiles_stored",
    "active_is_first",
    "groups_cross_provider",
    "chat_uses_active_route",
    "atomic_select_ok",
    "atomic_provider",
    "atomic_model",
    "atomic_effort",
    "selected_but_not_routable",
    "first_chat_kept_model",
    "first_chat_kept_provider",
    "reload_first_route",
    "unknown_route_rejected",
    "delete_profile",
    "one_profile_left",
)


def run(exe: Path, timeout: float, keep: bool) -> int:
    tmp = Path(tempfile.mkdtemp(prefix="g-dsh2-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid"))
    isolated_appdata = tmp / "appdata"
    isolated_localappdata = tmp / "localappdata"
    isolated_appdata.mkdir(parents=True, exist_ok=True)
    isolated_localappdata.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    env["APPDATA"] = str(isolated_appdata)
    env["LOCALAPPDATA"] = str(isolated_localappdata)
    log_path = tmp / "g-dsh2.log"
    try:
        cmd = [str(exe), "--editor", "--path", str(project)]
        try:
            completed = subprocess.run(
                cmd,
                cwd=project,
                capture_output=True,
                text=True,
                encoding="utf-8",
                errors="replace",
                timeout=timeout,
                env=env,
            )
        except subprocess.TimeoutExpired as exc:
            output = (exc.stdout or "") + (exc.stderr or "")
            log_path.write_text(output, encoding="utf-8")
            print(f"DSH2_TIMEOUT after {timeout}s")
            print(output[-4000:])
            return 2
        output = (completed.stdout or "") + (completed.stderr or "")
        log_path.write_text(output, encoding="utf-8")
        print(f"DSH2_LOG={log_path}")
        for line in output.splitlines():
            if line.startswith("DSH2_"):
                print(line)
        if "DSH2_RESULT=PASS" not in output or "DSH2_FAILURES=0" not in output:
            print(output[-4000:])
            return 1
        missing = [name for name in MARKERS if f"DSH2_PASS={name}" not in output]
        if missing:
            print("DSH2_MISSING=" + ",".join(missing))
            return 1
        return 0
    finally:
        if not keep:
            shutil.rmtree(tmp, ignore_errors=True)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--timeout", type=float, default=180.0)
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"DSH2_ERROR=missing executable {args.exe}", file=sys.stderr)
        return 2
    return run(args.exe, args.timeout, args.keep)


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    raise SystemExit(main())
