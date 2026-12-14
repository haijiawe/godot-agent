#!/usr/bin/env python3
"""G275 acceptance driver: agent writes keep the editor's project settings in sync.

The modal "Files have been modified outside Godot" appears when project.godot on
disk is newer than the timestamp the editor holds. Two things keep it away:
  * in-process writes restamp the editor via note_written_file(), so memory and
    disk agree the moment the write lands;
  * an out-of-process write is reloaded silently instead of prompting.
This probe covers the first: after workspace.write + changes.keep touch
project.godot, ProjectSettings.get_setting() must already see the new key.

Negative control (proves the probe is not green by construction):
    set AGENT_DISABLE_EDITOR_FILE_SYNC=1, then the memory_in_sync_* checks fail
    while disk_has_value_* still pass.
"""

from __future__ import annotations

import argparse
import shutil
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g275-file-sync"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")

REQUIRED = [
    "host_present",
    "session_present",
    "value_absent_before_write",
    "read_project_file_first",
    "write_ok_first",
    "write_landed_first",
    "disk_has_value_first",
    "memory_in_sync_first",
    "read_project_file_second",
    "write_ok_second",
    "write_landed_second",
    "disk_has_value_second",
    "memory_in_sync_second",
]


def run(exe: Path, keep: bool, timeout: float) -> None:
    tmp = Path(tempfile.mkdtemp(prefix="g275-file-sync-"))
    project = tmp / "project"
    shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid", "*.import"))
    try:
        cmd = [
            str(exe), "--editor", "--headless", "--path", str(project),
            "--agent-allow-danger",
        ]
        log_path = tmp / "g275.log"
        with log_path.open("w", encoding="utf-8", errors="replace") as log_file:
            completed = subprocess.run(
                cmd, cwd=project, stdout=log_file, stderr=subprocess.STDOUT,
                timeout=timeout,
            )
        output = log_path.read_text(encoding="utf-8", errors="replace")
        if completed.returncode != 0:
            raise RuntimeError(f"editor exited {completed.returncode}\n{output[-30000:]}")
        if "G275_RESULT=PASS" not in output or "G275_FAILURES=0" not in output:
            raise RuntimeError(f"G275 probe did not pass\n{output[-30000:]}")
        missing = [name for name in REQUIRED if f"G275_PASS={name}" not in output]
        if missing:
            raise RuntimeError(f"missing G275_PASS entries: {missing}\n{output[-30000:]}")
        # The probe rewrites its own section, so the file must hold the last value
        # and no duplicated section header.
        project_file = project / "project.godot"
        text = project_file.read_text(encoding="utf-8")
        if text.count("[g275]") != 1:
            raise RuntimeError(f"project.godot has duplicated [g275] sections\n{text[-4000:]}")
        if 'probe_value="second"' not in text:
            raise RuntimeError(f"project.godot lost the final value\n{text[-4000:]}")
        print(f"G275_CHECKS={len(REQUIRED)}")
        print(f"G275_LOG={log_path}")
        if keep:
            print(f"G275_PROJECT={project}")
        else:
            shutil.rmtree(tmp, ignore_errors=True)
    except Exception:
        print(f"G275_TMP={tmp}")
        raise


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--keep", action="store_true")
    parser.add_argument("--timeout", type=float, default=300.0)
    args = parser.parse_args()
    run(args.exe, args.keep, args.timeout)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())