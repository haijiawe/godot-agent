#!/usr/bin/env python3
"""G101 export gate: build a Windows release and run it outside the project.

This is the "clean machine" half of the G101 professional-floor claim:
  - export a single self-contained NullSignal.exe with the release template
  - copy only that executable to a fresh directory with no project files
  - run the in-package self test (`-- --g101-selftest`) from that directory
  - assert the report was produced by that executable and the process exits 0
  - assert the exported build has no AgentHost dependency and no engine errors

The test never claims a human played the build. `g101_playthrough.py` proves
the balance with input-only bots; `docs/107-g101-playtest-kit.md` is the human
protocol and must be filled by a real person.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "g101-project"
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.exe")
REPORT_NAME = "g101_selftest.json"
CHECKS = 0
FAILED = 0


def check(condition: bool, name: str, detail=None) -> None:
    global CHECKS, FAILED
    CHECKS += 1
    if condition:
        print(f"G101_EXPORT_PASS={name}")
    else:
        FAILED += 1
        print(f"G101_EXPORT_FAIL={name} {detail if detail is not None else ''}")


def run(cmd: list[str], cwd: Path, timeout: float) -> subprocess.CompletedProcess:
    started = time.monotonic()
    proc = subprocess.run(
        cmd,
        cwd=cwd,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=timeout,
    )
    print(f"G101_EXPORT_CMD={cmd[0]} rc={proc.returncode} wall={time.monotonic() - started:.1f}s")
    return proc


def export_release(editor: Path, project: Path, output: Path, timeout: float) -> None:
    output.parent.mkdir(parents=True, exist_ok=True)
    if output.exists():
        output.unlink()
    proc = run(
        [
            str(editor),
            "--headless",
            "--verbose",
            "--path",
            str(project),
            "--export-release",
            "Windows Desktop",
            str(output),
        ],
        cwd=project,
        timeout=timeout,
    )
    print(proc.stdout[-4000:])
    check(proc.returncode == 0, "export_exit_zero", proc.returncode)
    check(output.exists(), "export_file_exists", str(output))
    if output.exists():
        check(output.stat().st_size > 60_000_000, "export_size_over_60mb", output.stat().st_size)
        tail = output.read_bytes()[-4:]
        check(tail == b"GDPC", "export_embedded_pck_tail", tail)
        check(not output.with_suffix(".pck").exists(), "export_single_file_no_external_pck", str(output))


def locate_report() -> Path:
    appdata = os.environ.get("APPDATA")
    if not appdata:
        return Path()
    return Path(appdata) / "Godot" / "app_userdata" / "Null Signal G101" / REPORT_NAME


def run_clean(exported: Path, keep: bool, timeout: float) -> None:
    stage = Path(tempfile.mkdtemp(prefix="g101-export-", dir=ROOT))
    staged_exe = stage / exported.name
    try:
        shutil.copy2(exported, staged_exe)
        check(
            staged_exe.stat().st_size == exported.stat().st_size, "clean_copy_identical_size", staged_exe.stat().st_size
        )
        report = locate_report()
        if report.exists():
            report.unlink()
        proc = run(
            [str(staged_exe), "--headless", "--", "--g101-selftest"],
            cwd=stage,
            timeout=timeout,
        )
        output = proc.stdout or ""
        print(output[-4000:])
        check(proc.returncode == 0, "clean_selftest_exit_zero", proc.returncode)
        check("G101_SELFTEST_PASS" in output, "clean_selftest_passed", output[-800:])
        check(
            "Failed to retrieve non-existent singleton 'AgentHost'" not in output,
            "clean_no_agenthost_error",
            output[-1200:],
        )
        check("ERROR:" not in output, "clean_no_engine_errors", output[-1600:])
        check("leaked at exit" not in output, "clean_no_object_leaks", output[-1200:])
        check("G101_GAME_READY commands=0" in output, "clean_no_command_bridge", output[-1200:])
        check(report.exists(), "clean_report_written", str(report))
        if report.exists():
            data = json.loads(report.read_text(encoding="utf-8"))
            check(bool(data.get("ok")), "clean_report_ok", data.get("errors"))
            check(len(data.get("checks", [])) >= 24, "clean_report_checks", len(data.get("checks", [])))
            report_exe = Path(str(data.get("exe", "")))
            try:
                same_exe = report_exe.resolve() == staged_exe.resolve()
            except OSError:
                same_exe = False
            check(same_exe, "clean_report_from_staged_exe", {"report": str(report_exe), "staged": str(staged_exe)})
    finally:
        if not keep:
            shutil.rmtree(stage, ignore_errors=True)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--project", type=Path, default=FIXTURE)
    parser.add_argument("--skip-export", action="store_true", help="reuse build/windows/NullSignal.exe")
    parser.add_argument("--keep", action="store_true", help="keep the staged clean-run directory")
    parser.add_argument("--timeout", type=float, default=90.0)
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"G101_EXPORT_FAIL=missing_editor {args.exe}")
        return 2
    output = args.project / "build" / "windows" / "NullSignal.exe"
    print(f"G101_EXPORT_PROJECT={args.project}")
    print(f"G101_EXPORT_OUTPUT={output}")
    if not args.skip_export:
        # Exporting needs the Windows release template installed for this exact
        # build version. Without it the editor prints an error and the probe hangs
        # on a process that never writes the executable.
        templates = Path(os.environ.get("APPDATA", "")) / "Godot" / "export_templates"
        if not templates.exists() or not any(templates.glob("*/*windows_release*")):
            print(
                f"PROBE_SKIP=no Windows release export template under {templates}; "
                f"install the 4.8 release export templates to run this gate"
            )
            return 0
        export_release(args.exe, args.project, output, timeout=600.0)
    else:
        check(output.exists(), "reused_export_exists", str(output))
    if output.exists():
        run_clean(output, args.keep, args.timeout)
    print(f"G101_EXPORT_CHECKS={CHECKS} FAILED={FAILED}")
    if FAILED:
        return 1
    print("G101_EXPORT_RESULT=PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
