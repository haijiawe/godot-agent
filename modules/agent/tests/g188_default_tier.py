#!/usr/bin/env python3
"""G188: interactive editor starts writable; --agent-read-only restores read-only.

Headful only: this exercises the real editor launch path. The same build keeps
headless automation and exported games read-only, which G166/G75 continue to
cover through their explicit flags.
"""

from __future__ import annotations

import argparse
import re
from pathlib import Path

from harness import DEFAULT_EXE, ROOT, ProjectSandbox, run_editor

FIXTURE = ROOT / "tests" / "fixtures" / "g188-default-tier"
USER_DIR_NAME = "g188_default_tier_probe"


def run_phase(exe: Path, extra: list[str], expected: str, timeout: float, keep: bool) -> int:
    """Run one launch and return the size of the exposed tool surface.

    The absolute count is not asserted on purpose: every feature that lands a
    tool changes it. What matters is the gap between the two tiers, which is
    compared in main().
    """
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
        match = re.search(r"G188_TOOLS=(\d+)", result.output)
        if match is None:
            raise RuntimeError(f"missing G188_TOOLS value\n{result.output[-6000:]}")
        tools = int(match.group(1))
        print(f"G188_{expected.upper()}_PASS")
        print(f"G188_LOG={sandbox.log_path}")
        if keep:
            print(f"G188_PROJECT={sandbox.project}")
        return tools


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--timeout", type=float, default=120.0)
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()
    write_tools = run_phase(args.exe, [], "write", args.timeout, args.keep)
    read_tools = run_phase(args.exe, ["--agent-read-only"], "read-only", args.timeout, args.keep)
    if write_tools <= read_tools:
        raise RuntimeError(
            f"write tier exposed {write_tools} tools, read-only exposed {read_tools}: "
            "the interactive editor should start with the write surface"
        )
    print(f"G188_TOOL_GAP=write {write_tools} > read-only {read_tools}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
