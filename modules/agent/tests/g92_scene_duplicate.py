#!/usr/bin/env python3
"""G92: scene.mutate duplicate operation, subtree copy, properties and undo."""

from __future__ import annotations

import argparse
import shutil
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402


def raw(engine: V2Engine, name: str, args: dict, *, dry_run: bool = False) -> dict:
    reply = engine.call("tools/call", {"name": name, "arguments": args, "dry_run": dry_run})
    if "error" in reply:
        raise RuntimeError(f"{name}: {reply['error']}")
    return reply["result"]["structuredContent"]


def query(engine: V2Engine, root: str, depth: int = 4, properties: bool = False) -> list[dict]:
    args: dict = {"root": root, "depth": depth}
    if properties:
        args["include_properties"] = True
    return engine.tool("scene.query", args)["data"]["nodes"]


def find(nodes: list[dict], name: str) -> dict | None:
    return next((node for node in nodes if node.get("name") == name), None)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--windowed", action="store_true")
    args = parser.parse_args()

    root = Path(tempfile.mkdtemp(prefix="g92-duplicate-"))
    project = root / "project"
    failures: list[str] = []
    checks = 0

    def check(name: str, condition: bool, detail: object = "") -> None:
        nonlocal checks
        checks += 1
        if not condition:
            failures.append(f"{name}: {detail}")

    try:
        shutil.copytree(REPO / "tests" / "fixtures" / "g92-project", project,
                        ignore=shutil.ignore_patterns(".godot", "*.uid"))

        with V2Engine(exe=args.exe, project=project, token="g92dup",
                      headless=not args.windowed) as engine:
            print(f"EDITOR_LOG={engine.log_path}")
            tools = engine.call("tools/list", {})["result"]["tools"]
            check("tool surface is shaped", len(tools) > 0
          and len({item["name"] for item in tools}) == len(tools)
          and all("." in item["name"] for item in tools), len(tools))

            engine.tool("scene.open", {"path": "res://main.tscn"})
            before = query(engine, "/root/Main")
            box = find(before, "Box")
            check("fixture source box is present", box is not None, before)
            check("fixture source has a child", find(before, "Child") is not None, before)
            check("fixture source is in a group",
                  "dup_group" in (box or {}).get("groups", []), box)

            ops = [{
                "op": "duplicate",
                "node": "/root/Main/Root/Box",
                "name": "BoxCopy",
                "properties": {"position": [4, 5, 6]},
            }]
            dry = raw(engine, "scene.mutate", {"operations": ops}, dry_run=True)
            check("duplicate dry run succeeds", dry.get("ok") is True, dry)
            check("duplicate dry run reports no write",
                  dry["data"].get("applied") is False, dry["data"])
            check("duplicate dry run plans the copy",
                  dry["data"]["steps"][0].get("op") == "duplicate"
                  and dry["data"]["steps"][0].get("name") == "BoxCopy"
                  and dry["data"]["steps"][0].get("source") == "/root/Main/Root/Box",
                  dry["data"]["steps"][0])
            check("duplicate dry run leaves the tree unchanged",
                  find(query(engine, "/root/Main"), "BoxCopy") is None)

            applied = engine.tool("scene.mutate", {"operations": ops})["data"]
            check("duplicate applies", applied.get("applied") is True, applied)
            check("duplicate returns the copy name",
                  applied.get("steps", [{}])[0].get("name") == "BoxCopy", applied)
            after = query(engine, "/root/Main", properties=True)
            copy = find(after, "BoxCopy")
            check("duplicate creates the copy", copy is not None, after)
            check("duplicate copies the subtree", find(after, "Marker") is not None, after)
            transform = (copy or {}).get("properties", {}).get("transform", "")
            check("duplicate applies property overrides", "O: (4.0, 5.0, 6.0)" in transform, copy)
            check("duplicate keeps the source", find(after, "Box") is not None, after)

            undo = engine.tool("editor.undo", {"mode": "undo", "steps": 1})["data"]
            check("undo removes the duplicate", undo.get("steps_applied") == 1, undo)
            check("duplicate is gone after undo",
                  find(query(engine, "/root/Main"), "BoxCopy") is None)
            redo = engine.tool("editor.undo", {"mode": "redo", "steps": 1})["data"]
            check("redo restores the duplicate", redo.get("steps_applied") == 1, redo)
            check("duplicate is back after redo",
                  find(query(engine, "/root/Main"), "BoxCopy") is not None)

            second = engine.tool("scene.mutate", {"operations": [{
                "op": "duplicate",
                "node": "/root/Main/Root/Box",
                "name": "BoxCopy",
            }]})["data"]
            check("duplicate resolves a name conflict",
                  second.get("steps", [{}])[0].get("name") == "BoxCopy2", second)
            check("duplicate reports a name conflict warning",
                  any(w.get("kind") == "name_conflict" for w in second.get("warnings", [])), second)

            attached = engine.tool("scene.mutate", {"operations": [{
                "op": "duplicate",
                "node": "/root/Main/Root/Box",
                "parent": "/root/Main/Other",
                "name": "Attached",
            }]})["data"]
            check("duplicate accepts an explicit parent", attached.get("applied") is True, attached)
            attached_nodes = query(engine, "/root/Main/Other", depth=1)
            check("duplicate lands under the requested parent",
                  find(attached_nodes, "Attached") is not None, attached_nodes)

            root_copy = raw(engine, "scene.mutate", {"operations": [{
                "op": "duplicate", "node": "/root/Main", "name": "RootCopy",
            }]})
            check("duplicate rejects the scene root", root_copy.get("code") == "invalid_params", root_copy)

            missing = raw(engine, "scene.mutate", {"operations": [{
                "op": "duplicate", "node": "/root/Main/Root/Missing", "name": "MissingCopy",
            }]})
            check("duplicate rejects a missing source", missing.get("code") == "invalid_params", missing)

            bad_name = raw(engine, "scene.mutate", {"operations": [{
                "op": "duplicate", "node": "/root/Main/Root/Box", "name": "bad/name",
            }]})
            check("duplicate rejects an invalid name", bad_name.get("code") == "invalid_params", bad_name)

            bad_property = raw(engine, "scene.mutate", {"operations": [{
                "op": "duplicate", "node": "/root/Main/Root/Box",
                "name": "BadCopy", "properties": {"not_a_property": 1},
            }]})
            check("duplicate rejects an unknown property",
                  bad_property.get("code") == "invalid_params", bad_property)
            check("rejected duplicate leaves no node",
                  find(query(engine, "/root/Main"), "BadCopy") is None)

    finally:
        shutil.rmtree(root, ignore_errors=True)

    print(f"G92 scene duplicate checks={checks} failures={len(failures)}")
    for failure in failures:
        print(f"FAIL {failure}")
    return 0 if not failures else 1


if __name__ == "__main__":
    raise SystemExit(main())
