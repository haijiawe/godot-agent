#!/usr/bin/env python3
"""G95: resource.save compress flag for binary resources."""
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


def raw(engine: V2Engine, name: str, args: dict, *, dry_run: bool = False, confirm: bool = False) -> dict:
    reply = engine.call("tools/call", {
        "name": name,
        "arguments": args,
        "dry_run": dry_run,
        "confirm": confirm,
    })
    if "error" in reply:
        raise RuntimeError(f"{name}: JSON-RPC error {reply['error']}")
    return reply["result"]["structuredContent"]


def create_resource(engine: V2Engine, type_name: str) -> int:
    reply = engine.tool("resource.mutate", {"action": "create", "type": type_name})
    handle = int(reply.get("data", {}).get("handle", 0))
    check(f"created {type_name}", bool(reply.get("ok")) and handle > 0, reply)
    return handle


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--headless", action="store_true")
    args = parser.parse_args()

    root = Path(tempfile.mkdtemp(prefix="g95-resource-compress-"))
    project = root / "project"
    try:
        shutil.copytree(REPO / "tests" / "fixtures" / "g68-project", project,
                        ignore=shutil.ignore_patterns(".godot", "*.uid"))
        (project / "generated").mkdir()
        with V2Engine(exe=args.exe, project=project, token="g95save", headless=args.headless) as engine:
            print(f"EDITOR_LOG={engine.log_path}")
            deadline = time.monotonic() + 10.0
            probe = {}
            while time.monotonic() < deadline:
                probe = raw(engine, "scene.query", {"root": "/root/G68Game", "depth": 1})
                if probe.get("ok"):
                    break
                time.sleep(0.05)
            check("editor is ready", bool(probe.get("ok")), probe)

            plain_handle = create_resource(engine, "Environment")
            plain_path = "res://generated/env_plain.res"
            dry = raw(engine, "resource.save", {
                "handle": plain_handle,
                "path": plain_path,
                "compress": True,
            }, dry_run=True)
            check("compress dry run reports the flag",
                  dry.get("ok") is True and dry.get("data", {}).get("compress") is True
                  and dry.get("data", {}).get("would_write") is True, dry)
            check("compress dry run writes no file", not (project / "generated" / "env_plain.res").exists())

            plain = raw(engine, "resource.save", {
                "handle": plain_handle,
                "path": plain_path,
            }, confirm=True)
            plain_file = project / "generated" / "env_plain.res"
            check("plain binary resource saves",
                  plain.get("ok") is True and plain.get("data", {}).get("compress") is False
                  and plain_file.is_file() and plain_file.stat().st_size > 0, plain)
            plain_bytes = plain_file.read_bytes() if plain_file.is_file() else b""
            check("plain binary resource uses the RSRC header", plain_bytes.startswith(b"RSRC"), plain_bytes[:8])

            compressed_handle = create_resource(engine, "Environment")
            compressed_path = "res://generated/env_compressed.res"
            compressed = raw(engine, "resource.save", {
                "handle": compressed_handle,
                "path": compressed_path,
                "compress": True,
            }, confirm=True)
            compressed_file = project / "generated" / "env_compressed.res"
            check("compressed binary resource saves",
                  compressed.get("ok") is True and compressed.get("data", {}).get("compress") is True
                  and compressed_file.is_file() and compressed_file.stat().st_size > 0, compressed)
            compressed_bytes = compressed_file.read_bytes() if compressed_file.is_file() else b""
            check("compressed binary resource uses the RSCC header",
                  compressed_bytes.startswith(b"RSCC"), compressed_bytes[:8])

            loaded = raw(engine, "resource.query", {"path": compressed_path})
            check("compressed resource loads back",
                  loaded.get("ok") is True and loaded.get("data", {}).get("type") == "Environment", loaded)

            existing = raw(engine, "resource.save", {
                "handle": compressed_handle,
                "path": compressed_path,
                "compress": True,
            }, confirm=True)
            check("compressed save still guards existing files",
                  existing.get("code") == "precondition_failed", existing)

            replaced = raw(engine, "resource.save", {
                "handle": compressed_handle,
                "path": compressed_path,
                "compress": True,
                "overwrite": True,
            }, confirm=True)
            check("compressed save overwrites with confirmation",
                  replaced.get("ok") is True and replaced.get("data", {}).get("overwrite") is True, replaced)
            replaced_bytes = compressed_file.read_bytes() if compressed_file.is_file() else b""
            check("overwritten compressed file stays compressed",
                  replaced_bytes.startswith(b"RSCC"), replaced_bytes[:8])

            text = raw(engine, "resource.save", {
                "handle": plain_handle,
                "path": "res://generated/env_plain.tres",
                "compress": True,
            }, confirm=True)
            text_file = project / "generated" / "env_plain.tres"
            check("text resources still save with compress=true",
                  text.get("ok") is True and text_file.is_file()
                  and text_file.read_text(encoding="utf-8").startswith("[gd_resource"), text)
            check("text resource is not a binary RSCC file",
                  not text_file.read_bytes().startswith(b"RSCC"), text_file.read_bytes()[:8])
    finally:
        shutil.rmtree(root, ignore_errors=True)
    print(f"G95_RESULT={'PASS' if FAILED == 0 else 'FAIL'} checks={PASSED + FAILED} failed={FAILED}")
    return 0 if FAILED == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
