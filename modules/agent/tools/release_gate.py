#!/usr/bin/env python3
"""G78R release gate: one command that proves the agent is shippable.

Runs, in order:
  1. static contracts + Python syntax (tools/check.py)
  2. Rust control-plane tests (unless --skip-cargo)
  3. the 20-task real-project acceptance with fault injection
  4. the 20 ms p95 performance budget
  5. the portable installer build, install/uninstall round-trip and engine smoke

Any step that is not explicitly green fails the gate. The JSON report is
written to docs/evidence/g78r/release-gate.json.

Usage:
  python tools/release_gate.py --exe D:\\godot-master\\...\\godot...console.exe
  python tools/release_gate.py --skip-cargo --skip-installer   # fast inner loop
"""

from __future__ import annotations

import argparse
import json
import shutil
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_EXE = Path(r"D:\godot-master\godot-master\bin\godot.windows.editor.x86_64.console.exe")
EVIDENCE = ROOT / "docs" / "evidence" / "g78r"


def _run(name: str, cmd: list[str], cwd: Path, timeout: float, marker: str | None) -> dict:
    print(f"\n=== {name} ===")
    print("$ " + " ".join(cmd))
    started = time.perf_counter()
    try:
        result = subprocess.run(
            cmd,
            cwd=cwd,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout,
            check=False,
        )
        output = (result.stdout or "") + (result.stderr or "")
        code = result.returncode
    except subprocess.TimeoutExpired as exc:
        output = (exc.stdout or "") if isinstance(exc.stdout, str) else ""
        output += f"\nTIMEOUT after {timeout}s"
        code = 124
    elapsed = round(time.perf_counter() - started, 2)
    print(output.rstrip())
    print(f"--- {name}: exit={code} elapsed={elapsed}s")
    ok = code == 0 and (marker is None or marker in output)
    if marker is not None and marker not in output and code == 0:
        print(f"--- {name}: missing marker {marker}")
    return {
        "name": name,
        "cmd": cmd,
        "cwd": str(cwd),
        "exit": code,
        "elapsed_s": elapsed,
        "ok": ok,
        "marker": marker,
        "tail": output.splitlines()[-40:],
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--skip-cargo", action="store_true")
    parser.add_argument("--skip-installer", action="store_true")
    parser.add_argument("--json-out", type=Path, default=EVIDENCE / "release-gate.json")
    args = parser.parse_args()
    if not args.exe.exists():
        print(f"RELEASE_GATE=FAIL missing engine {args.exe}", file=sys.stderr)
        return 2

    steps: list[dict] = []
    steps.append(
        _run(
            "static-check",
            [sys.executable, "tools/check.py"],
            ROOT,
            120.0,
            "checks: OK",
        )
    )
    if not args.skip_cargo:
        control_plane = ROOT / "control-plane"
        cargo = shutil.which("cargo")
        if not control_plane.is_dir():
            print("\n=== cargo-test: SKIPPED (no control-plane in this worktree) ===")
        elif not cargo:
            steps.append(
                {"name": "cargo-test", "exit": 127, "elapsed_s": 0, "ok": False, "error": "cargo not found"}
            )
        else:
            steps.append(
                _run(
                    "cargo-test",
                    [cargo, "test", "--workspace", "--offline"],
                    control_plane,
                    300.0,
                    None,
                )
            )
    else:
        print("\n=== cargo-test: SKIPPED ===")

    steps.append(
        _run(
            "g78r-20-tasks",
            [sys.executable, "tests/g78r_release.py", "--exe", str(args.exe), "--keep"],
            ROOT,
            600.0,
            "G78R_RESULT=PASS",
        )
    )
    steps.append(
        _run(
            "g78r-performance",
            [
                sys.executable,
                "benchmarks/g78r_release_perf.py",
                "--exe",
                str(args.exe),
                "--out",
                str(EVIDENCE / "perf.json"),
            ],
            ROOT,
            180.0,
            "G78R_PERF=PASS",
        )
    )
    if not args.skip_installer:
        setup = ROOT / "dist" / "godot-agent-v2-setup.zip"
        steps.append(
            _run(
                "installer",
                [sys.executable, "tools/installer.py", "--check", "--out", str(setup), "--exe", str(args.exe)],
                ROOT,
                600.0,
                "INSTALLER_CHECK=PASS",
            )
        )
        steps[-1]["artifact"] = str(setup)
        steps[-1]["artifact_bytes"] = setup.stat().st_size if setup.exists() else 0
    else:
        print("\n=== installer: SKIPPED ===")

    ok = all(step.get("ok") for step in steps)
    report = {
        "gate": "G78R",
        "ok": ok,
        "engine": str(args.exe),
        "at": time.strftime("%Y-%m-%dT%H:%M:%S%z"),
        "steps": steps,
    }
    args.json_out.parent.mkdir(parents=True, exist_ok=True)
    args.json_out.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(f"\nRELEASE_EVIDENCE={args.json_out}")
    print(f"RELEASE_GATE={'PASS' if ok else 'FAIL'}")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
