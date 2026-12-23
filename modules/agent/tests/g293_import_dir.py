#!/usr/bin/env python3
"""G293: resource.import_settings accepts a directory, one call after writing art.

A real model wrote ten PNGs into res://breakout/art/ and then called
`resource.import_settings {action:"import", paths:"res://breakout/art"}`. The
tool answered "import source file does not exist — write the source file first",
which is the opposite of the truth, and the game ran with every Sprite2D blank
while the 12-item acceptance still passed (no pixel assertion). This test pins
the fix: one call with a directory expands to the importable files, queues one
task, and produces the .import sidecars.
"""

from __future__ import annotations

import argparse
import shutil
import sys
import tempfile
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

ART = REPO / "tests" / "fixtures" / "g293-breakout-art" / "breakout" / "art"


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    args = parser.parse_args()

    root = Path(tempfile.mkdtemp(prefix="g293-import-dir-"))
    project = root / "project"
    failures: list[str] = []
    checks = 0

    def check(name: str, condition: bool, detail: object = "") -> None:
        nonlocal checks
        checks += 1
        if not condition:
            failures.append(f"{name}: {detail}")
        print(("PASS " if condition else "FAIL ") + name + ("" if condition else f" -> {detail}"))

    try:
        shutil.copytree(
            REPO / "tests" / "fixtures" / "g291-breakout-start",
            project,
            ignore=shutil.ignore_patterns(".godot", "*.uid", "*.import"),
        )
        (project / "art").mkdir()
        # Headless avoids the Xvfb/llvmpipe frame-rate dependency: the queue
        # advances one import per editor tick, so a software-rendered editor
        # took several seconds per file and raced the probe's 6 s check.
        with V2Engine(exe=args.exe, project=project, token="g293dir", headless=True) as engine:
            print(f"EDITOR_LOG={engine.log_path}")
            # Written after boot: the editor scan cannot have seen them, so this is
            # exactly the state the model was in when its import call was refused.
            for src in sorted(ART.glob("*.png")):
                shutil.copy2(src, project / "art" / src.name)
            check("no_sidecars_before", not list((project / "art").glob("*.import")))

            reply = engine.call(
                "tools/call",
                {
                    "name": "resource.import_settings",
                    "arguments": {"action": "import", "paths": ["res://art"]},
                    "confirm": True,
                },
            )
            data = reply.get("result", {}).get("structuredContent", reply)
            payload = data.get("data") or {}
            check("directory_import_ok", bool(data.get("ok")), data.get("code"))
            check("expanded_all_files", int(payload.get("count", 0)) == 10, payload.get("count"))
            check("queued_task", bool(payload.get("queued")), payload)
            check(
                "paths_are_files",
                all(str(p).endswith(".png") for p in (payload.get("paths") or [])),
                payload.get("paths"),
            )

            time.sleep(6)
            sidecars = sorted((project / "art").glob("*.import"))
            check("sidecars_written", len(sidecars) == 10, len(sidecars))

            missing = engine.call(
                "tools/call",
                {
                    "name": "resource.import_settings",
                    "arguments": {"action": "import", "paths": ["res://nope"]},
                },
            )
            missing_data = missing.get("result", {}).get("structuredContent", missing)
            check("missing_path_not_found", missing_data.get("code") == "not_found", missing_data.get("code"))
            check(
                "missing_path_hint",
                "既不是文件也不是目录" in str((missing_data.get("data") or {}).get("fix", "")),
                missing_data.get("data"),
            )

            (project / "empty").mkdir()
            (project / "empty" / "notes.txt").write_text("no importer here\n", encoding="utf-8")
            empty = engine.call(
                "tools/call",
                {
                    "name": "resource.import_settings",
                    "arguments": {"action": "import", "paths": ["res://empty"]},
                },
            )
            empty_data = empty.get("result", {}).get("structuredContent", empty)
            check(
                "dir_without_source_has_hint",
                "没有可导入的源文件" in str((empty_data.get("data") or {}).get("fix", "")),
                empty_data.get("data"),
            )
    finally:
        shutil.rmtree(root, ignore_errors=True)

    print(
        f"G293_IMPORT_DIR_RESULT={'PASS' if not failures else 'FAIL'} "
        f"passed={checks - len(failures)} failed={len(failures)}"
    )
    for item in failures:
        print("  " + item)
    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main())
