#!/usr/bin/env python3
"""G80 acceptance: export a real Windows binary with a custom template and run it."""

from __future__ import annotations

import argparse
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

DEFAULT_TEMPLATE = Path(r"D:\godot-master\godot-master\bin\godot.windows.template_debug.x86_64.exe")
PASSED = 0
FAILED = 0


def check(name: str, condition: bool, detail: object = "") -> None:
    global PASSED, FAILED
    if condition:
        PASSED += 1
        print(f"PASS {name}")
    else:
        FAILED += 1
        print(f"FAIL {name} {detail}")


def raw_tool(engine: V2Engine, name: str, args: dict) -> dict:
    reply = engine.call("tools/call", {"name": name, "arguments": args, "dry_run": False})
    if "error" in reply:
        return {"ok": False, "code": "rpc_error", "message": str(reply["error"]), "data": {}}
    return reply["result"]["structuredContent"]


def preset_text(template: Path) -> str:
    path = template.as_posix()
    return f"""[preset.0]

name="Windows"
platform="Windows Desktop"
runnable=true
advanced_options=false
dedicated_server=false
custom_features=""
export_filter="all_resources"
include_filter=""
exclude_filter=""
export_path="build/game.exe"
patches=PackedStringArray()
encryption_include_filters=""
encryption_exclude_filters=""
seed=0
encrypt_pck=false
encrypt_directory=false
script_export_mode=2

[preset.0.options]

custom_template/debug="{path}"
custom_template/release=""
debug/export_console_wrapper=0
binary_format/embed_pck=false
binary_format/architecture="x86_64"
texture_format/s3tc_bptc=true
texture_format/etc2_astc=false
"""


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--template", type=Path, default=DEFAULT_TEMPLATE)
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()
    if not args.template.is_file():
        print(f"PROBE_SKIP=missing Windows export template {args.template}")
        return 0

    # The agent sandbox grants %TEMP% access to an AppContainer SID, and an
    # executable launched from there cannot always read sibling files. Export
    # under the user profile instead, which has a normal inherited ACL.
    root = Path(tempfile.mkdtemp(prefix="g80-export-", dir=Path.home()))
    project = root / "project"
    try:
        shutil.copytree(REPO / "tests" / "fixtures" / "g80-export", project)
        with V2Engine(exe=args.exe, project=project, token="g80export", headless=True) as engine:
            created = engine.tool(
                "export.preset",
                {
                    "action": "upsert",
                    "name": "Windows",
                    "platform": "Windows Desktop",
                    "export_path": "build/game.exe",
                    "runnable": True,
                    "options": {
                        "custom_template/debug": str(args.template),
                        "custom_template/release": "",
                        "debug/export_console_wrapper": 1,
                        "binary_format/embed_pck": False,
                        "binary_format/architecture": "x86_64",
                    },
                },
                confirm=True,
            )["data"]
            check("export preset is created", created.get("saved") is True, created)
            presets = engine.tool("export.preset", {"action": "list"})["data"]["presets"]
            check("export preset is visible", any(item.get("name") == "Windows" for item in presets), presets)
            dry = engine.tool(
                "export.run", {"name": "Windows", "output": "build/game.exe", "debug": True}, dry_run=True
            )["data"]
            check("export dry-run sees a runnable preset", dry.get("can_export") is True, dry)
            guard = raw_tool(engine, "export.run", {"name": "Windows", "output": "build/game.exe", "debug": True})
            check("export asks for confirmation", guard.get("code") == "confirmation_required", guard)
            result = engine.tool(
                "export.run",
                {
                    "name": "Windows",
                    "output": "build/game.exe",
                    "debug": True,
                },
                confirm=True,
            )["data"]
            check("export reports an output file", result.get("exported") is True, result)
            game = project / "build" / "game.exe"
            check("exported exe exists", game.is_file(), game)
            check(
                "exported exe is non-trivial",
                game.is_file() and game.stat().st_size > 1_000_000,
                game.stat().st_size if game.is_file() else 0,
            )
            pck = project / "build" / "game.pck"
            check("exported pck exists", pck.is_file() and pck.stat().st_size > 0, pck)
            console = project / "build" / "game.console.exe"
            check("exported console wrapper exists", console.is_file(), console)
            print(
                "BUILD_FILES="
                + ", ".join(f"{item.name}:{item.stat().st_size}" for item in sorted((project / "build").iterdir()))
            )
            run = subprocess.run(
                [str(console if console.is_file() else game), "--headless"],
                cwd=project / "build",
                capture_output=True,
                text=True,
                timeout=45,
            )
            check("exported game starts", run.returncode == 0, run.returncode)
            check(
                "exported game reaches the main scene",
                "EXPORTED_GAME_OK" in (run.stdout + run.stderr),
                run.stdout + run.stderr,
            )
            print(f"RESULT passed={PASSED} failed={FAILED}")
            return 0 if FAILED == 0 else 1
    finally:
        if args.keep:
            print(f"KEPT={root}")
        else:
            shutil.rmtree(root, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
