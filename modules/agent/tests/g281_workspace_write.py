#!/usr/bin/env python3
"""G281 regression: the direct `workspace.write` file-creation entry.

The G280 failures showed the tool loop had no way to create two new files in
one obvious step. This test runs the real editor and pins the contract:

- `workspace.write` is visible in `tools/list` (danger tier, T2);
- a write without confirmation is refused by the dispatcher;
- `dry_run` plans without touching disk;
- `overwrite=false` refuses an existing file;
- `overwrite=true` replaces it and the bytes are the UTF-8 size;
- `create_dirs=true` creates missing parents, `create_dirs=false` refuses.
"""

from __future__ import annotations

import argparse
import shutil
import sys
import tempfile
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


def call(engine: V2Engine, name: str, args: dict, *, dry_run: bool = False, confirm: bool = False) -> dict:
    params = {"name": name, "arguments": args, "dry_run": dry_run}
    if confirm:
        params["confirm"] = True
    reply = engine.call("tools/call", params)
    if "error" in reply:
        return {"ok": False, "code": "rpc_error", "message": str(reply["error"]), "data": {}}
    return reply["result"]["structuredContent"]


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    args = parser.parse_args()

    root = Path(tempfile.mkdtemp(prefix="g281-write-"))
    project = root / "project"
    try:
        shutil.copytree(REPO / "tests" / "fixtures" / "g76-project", project,
                        ignore=shutil.ignore_patterns(".godot", "*.uid"))
        with V2Engine(exe=args.exe, project=project, token="g281write", headless=True) as engine:
            listed = {tool["name"] for tool in engine.call("tools/list", {})["result"]["tools"]}
            check("workspace_write_listed", "workspace.write" in listed, sorted(listed)[:4])

            target = "res://g281_write/nested/hello.gd"
            text = "extends Node\n\n# 中文注释\n"
            refused = call(engine, "workspace.write", {
                "path": target, "content": text, "overwrite": True, "create_dirs": True,
            })
            check("needs_confirmation", refused.get("code") == "confirmation_required", refused)

            planned = call(engine, "workspace.write", {
                "path": target, "content": text, "overwrite": True, "create_dirs": True,
            }, dry_run=True)
            check("dry_run_ok", planned.get("ok") is True, planned)
            check("dry_run_does_not_write", not (project / "g281_write").exists(), planned)

            created = call(engine, "workspace.write", {
                "path": target, "content": text, "overwrite": False, "create_dirs": True,
            }, confirm=True)
            check("created", created.get("ok") is True and created.get("data", {}).get("written") is True, created)
            disk = project / "g281_write" / "nested" / "hello.gd"
            check("file_exists", disk.exists(), disk)
            check("content_roundtrip", disk.read_text(encoding="utf-8") == text, disk)
            check("utf8_byte_count", created.get("data", {}).get("bytes") == len(text.encode("utf-8")), created)

            blocked = call(engine, "workspace.write", {
                "path": target, "content": "x", "overwrite": False, "create_dirs": True,
            }, confirm=True)
            check("refuses_overwrite_false", blocked.get("code") == "precondition_failed", blocked)

            replaced = call(engine, "workspace.write", {
                "path": target, "content": "extends Node\n", "overwrite": True, "create_dirs": True,
            }, confirm=True)
            check("overwrite_true", replaced.get("ok") is True, replaced)
            check("replaced_disk", disk.read_text(encoding="utf-8") == "extends Node\n", disk)

            missing_parent = call(engine, "workspace.write", {
                "path": "res://g281_write/no_parent/file.gd", "content": "x",
                "overwrite": True, "create_dirs": False,
            }, confirm=True)
            check("create_dirs_false_refuses", missing_parent.get("code") == "not_found", missing_parent)
            check("no_partial_file", not (project / "g281_write" / "no_parent" / "file.gd").exists(), project)

            directory = call(engine, "workspace.write", {
                "path": "res://g281_write", "content": "x", "overwrite": True, "create_dirs": True,
            }, confirm=True)
            check("directory_target_refused", directory.get("code") == "precondition_failed", directory)

            empty = call(engine, "workspace.write", {
                "path": "", "content": "x", "overwrite": True, "create_dirs": True,
            }, confirm=True)
            check("empty_path_refused", empty.get("code") == "invalid_params", empty)

            bad_content = call(engine, "workspace.write", {
                "path": target, "content": 3, "overwrite": True, "create_dirs": True,
            }, confirm=True)
            check("non_string_content_refused", bad_content.get("code") == "invalid_params", bad_content)

            # G284: tools must accept the words a model naturally writes.
            search_path = call(engine, "workspace.search", {
                "query": "Main", "path": "res://main.tscn", "max_results": 3,
            })
            check("search_path_alias_ok", search_path.get("ok") is True and bool(search_path.get("data", {}).get("matches")), search_path)

            search_scalar = call(engine, "workspace.search", {
                "query": "Main", "include": "main.tscn", "max_results": 3,
            })
            check("search_scalar_include_ok", search_scalar.get("ok") is True and bool(search_scalar.get("data", {}).get("matches")), search_scalar)

            opened = call(engine, "scene.open", {"path": "res://main.tscn"}, dry_run=False)
            check("scene_open_ok", opened.get("ok") is True, opened)

            alias_created = call(engine, "scene.mutate", {
                "scene": "res://main.tscn",
                "operations": [{
                    "operation": "instance",
                    "parent_path": ".",
                    "node_name": "G284AliasProbe",
                    "scene": "res://main2d.tscn",
                }],
            }, dry_run=False, confirm=True)
            check("scene_alias_create_ok",
                  alias_created.get("ok") is True and alias_created.get("data", {}).get("applied") is True,
                  alias_created)

            alias_query = call(engine, "scene.query", {
                "root": "/root/Main/G284AliasProbe", "depth": 0,
            })
            check("scene_alias_node_exists",
                  alias_query.get("ok") is True and bool(alias_query.get("data", {}).get("nodes")),
                  alias_query)

            overlap = call(engine, "scene.mutate", {
                "scene": "res://main.tscn",
                "operations": [
                    {"operation": "create", "parent_path": ".", "node_name": "OverlapProbe", "type": "Node"},
                    {"operation": "set", "node_path": ".", "properties": {"process_mode": 0}},
                ],
            }, dry_run=False, confirm=True)
            check("overlap_error_explains_split",
                  overlap.get("code") == "invalid_params"
                  and "separate scene.mutate calls" in str(overlap.get("message", "")),
                  overlap)
    finally:
        shutil.rmtree(root, ignore_errors=True)
    print(f"RESULT passed={PASSED} failed={FAILED}")
    return 0 if FAILED == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
