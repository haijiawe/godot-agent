#!/usr/bin/env python3
"""G188: interactive editor starts writable; --agent-read-only restores read-only.

Headful only: this exercises the real editor launch path. The same build keeps
headless automation and exported games read-only, which G166/G75 continue to
cover through their explicit flags.
"""

from __future__ import annotations

import argparse
from pathlib import Path

from harness import DEFAULT_EXE, ROOT, ProjectSandbox, run_editor

FIXTURE = ROOT / "tests" / "fixtures" / "g188-default-tier"
USER_DIR_NAME = "g188_default_tier_probe"


def run_phase(exe: Path, extra: list[str], expected: str, timeout: float, keep: bool) -> None:
    with ProjectSandbox(
        FIXTURE,
        prefix=f"g188-default-tier-{expected}-",
        user_dir_name=USER_DIR_NAME,
        keep=keep,
        log_name=f"g188-{expected}.log",
    ) as sandbox:
        assert sandbox.project is not None
        assert sandbox.log_path is not None
        result = run_editor(
            exe,
            sandbox.project,
            extra_args=extra,
            timeout=timeout,
            log_path=sandbox.log_path,
        )
        result.require_success()
        for marker in ("G188_TIER=", "G188_TOOLS=", "G188_CAPABILITIES=", "G188_RESULT=PASS"):
            if marker not in result.output:
                raise RuntimeError(f"missing {marker}\n{result.output[-6000:]}")
        if f"G188_TIER={expected}" not in result.output:
            raise RuntimeError(f"expected {expected} tier\n{result.output[-6000:]}")
        if expected == "write" and "G188_TOOLS=93" not in result.output:
            raise RuntimeError(f"write tier did not expose the write tool surface\n{result.output[-6000:]}")
        print(f"G188_{expected.upper()}_PASS")
        print(f"G188_LOG={sandbox.log_path}")
        if keep:
            print(f"G188_PROJECT={sandbox.project}")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--timeout", type=float, default=120.0)
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()
    run_phase(args.exe, [], "write", args.timeout, args.keep)
    run_phase(args.exe, ["--agent-read-only"], "read-only", args.timeout, args.keep)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
