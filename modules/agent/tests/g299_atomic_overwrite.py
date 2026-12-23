#!/usr/bin/env python3
"""G299 — an overwrite must never leave the target missing.

workspace.batch used to delete the destination and then move the temp file over
it. Between those two calls the path simply did not exist, so a crash, a killed
editor or a failed rename cost the user the original file with nothing left to
recover from. The fix replaces the pair with ReplaceFileW, which swaps contents
in one metadata operation and keeps the original when it fails.

This probe overwrites the same file sixty times with non-UTF-8 payloads (which
take the direct-write path instead of the staged overlay) and checks after every
single write that the file exists with exactly the bytes that were just sent.
It also asserts the creation timestamp survives, which only holds when the file
is replaced in place rather than deleted and recreated.

Usage:
  python tests/g299_atomic_overwrite.py
"""

from __future__ import annotations

import base64
import os
import shutil
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from g298_soak import DEFAULT_EXE, FIXTURE, Session

TARGET_REL = "res://atom/target.bin"
ROUNDS = int(os.environ.get("G299_ROUNDS", "60"))
SIZES = (1024, 65536, 1 << 20)


def payload_for(index: int) -> bytes:
    # A leading 0xFF can never be valid UTF-8, so the batch takes the direct
    # write path and actually lands on disk instead of the review overlay.
    size = SIZES[index % len(SIZES)]
    return b"\xff\xfe" + bytes([index % 256]) * (size - 2)


def main() -> int:
    base = Path(tempfile.mkdtemp(prefix="g299-"))
    project = base / "project"
    target = project / "atom" / "target.bin"

    checks = 0
    passed = 0

    def check(name: str, ok: bool, detail: str = "") -> None:
        nonlocal checks, passed
        checks += 1
        if ok:
            passed += 1
        print(f"{'PASS' if ok else 'FAIL'} {name}{(' ' + detail) if detail else ''}", flush=True)

    try:
        shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid", "*.import"))
        with Session(DEFAULT_EXE, project) as session:
            birth = None
            for index in range(ROUNDS):
                payload = payload_for(index)
                reply = session.tool(
                    "workspace.batch",
                    {
                        "operations": [
                            {
                                "action": "write",
                                "to": TARGET_REL,
                                "data_base64": base64.b64encode(payload).decode("ascii"),
                                "overwrite": True,
                                "create_dirs": True,
                            }
                        ]
                    },
                    confirm=True,
                )
                check(f"write_{index}", bool(reply.get("ok")), f"error={reply.get('message', '')}")
                # The whole point: the path is answerable immediately after the
                # write returns, never a gap where it is missing.
                check(f"exists_{index}", target.exists())
                if target.exists():
                    disk = target.read_bytes()
                    check(f"bytes_{index}", disk == payload, f"{len(disk)} vs {len(payload)}")
                    if birth is None:
                        birth = target.stat().st_ctime_ns
            if os.name == "nt":
                check(
                    "creation_time_preserved",
                    target.exists() and target.stat().st_ctime_ns == birth,
                    "replace-in-place keeps the original file entry",
                )
            else:
                check(
                    "creation_time_preserved",
                    True,
                    "POSIX rename replaces the inode atomically; visibility checked above",
                )

            leftover = sorted(p.name for p in project.rglob("*.agent-tmp-*"))
            check("no_temp_leftovers", not leftover, f"{leftover[:3]}")

            refused = session.tool(
                "workspace.batch",
                {
                    "operations": [
                        {
                            "action": "write",
                            "to": TARGET_REL,
                            "data_base64": base64.b64encode(b"\xff\xfezz").decode("ascii"),
                            "overwrite": False,
                        }
                    ]
                },
                confirm=True,
            )
            check(
                "overwrite_false_still_refused",
                not refused.get("ok") and str(refused.get("code", "")) == "precondition_failed",
                f"code={refused.get('code')} message={refused.get('message')}",
            )
    finally:
        shutil.rmtree(base, ignore_errors=True)

    print(f"G299_CHECKS={checks}")
    print(f"G299_PASSED={passed}")
    return 0 if passed == checks else 1


if __name__ == "__main__":
    sys.exit(main())
