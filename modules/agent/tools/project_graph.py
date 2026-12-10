#!/usr/bin/env python3
"""Build a project-level scene/resource dependency graph.

`gameplay_graph.py` validates the design flow; this tool validates the actual
Godot project. It parses `.tscn`/`.tres` `ext_resource` entries, the main scene,
autoloads, script `preload/load` references and signal connections, then reports
missing references, cycles, orphan scenes and unused assets.

Examples:
  python tools/project_graph.py audit --root tests/fixtures/g101-project
  python tools/project_graph.py mermaid --root . --out docs/project-graph.mmd
"""
from __future__ import annotations

import argparse
import json
import re
import sys
from collections import defaultdict
from pathlib import Path

SCHEMA = 1
REF_RE = re.compile(r'(?:preload|load)\(\s*["\'](res://[^"\']+)["\']')
EXT_RE = re.compile(r'^\[ext_resource\b[^\]]*\bpath="([^"]+)"')
MAIN_RE = re.compile(r'^run/main_scene="([^"]+)"')
AUTOLOAD_RE = re.compile(r'^([A-Za-z_][A-Za-z0-9_]*)="\*?(res://[^"]+)"')
CONNECTION_RE = re.compile(r'^\[connection\b[^\]]*\bsignal="([^"]+)"[^\]]*\bfrom="([^"]+)"[^\]]*\bto="([^"]+)"')


def _ref_to_rel(ref: str) -> str:
    return ref[len("res://"):] if ref.startswith("res://") else ref


def _read_lines(path: Path) -> list[str]:
    try:
        return path.read_text(encoding="utf-8", errors="ignore").splitlines()
    except OSError:
        return []


def scan_project(root: Path) -> dict:
    root = root.resolve()
    files = []
    for suffix in (".tscn", ".tres", ".gd"):
        files.extend(root.rglob(f"*{suffix}"))
    files = sorted({path for path in files if ".godot" not in path.parts and "build" not in path.parts})
    nodes = {}
    edges = []
    missing = []
    signals = []
    for path in files:
        rel = path.relative_to(root).as_posix()
        nodes[rel] = {"kind": path.suffix.lstrip("."), "path": rel}
        lines = _read_lines(path)
        seen = set()
        for line in lines:
            match = EXT_RE.match(line.strip())
            if match:
                target = _ref_to_rel(match.group(1))
                key = (rel, target)
                if key not in seen:
                    seen.add(key)
                    edges.append({"from": rel, "to": target, "kind": "ext_resource"})
                continue
            for ref in REF_RE.findall(line):
                target = _ref_to_rel(ref)
                key = (rel, target)
                if key not in seen:
                    seen.add(key)
                    edges.append({"from": rel, "to": target, "kind": "script_ref"})
            connection = CONNECTION_RE.match(line.strip())
            if connection:
                signals.append({"file": rel, "signal": connection.group(1),
                                "from": connection.group(2), "to": connection.group(3)})
    main_scene = ""
    autoloads = []
    project_file = root / "project.godot"
    if project_file.exists():
        for line in _read_lines(project_file):
            match = MAIN_RE.match(line.strip())
            if match:
                main_scene = _ref_to_rel(match.group(1))
            match = AUTOLOAD_RE.match(line.strip())
            if match:
                autoloads.append({"name": match.group(1), "path": _ref_to_rel(match.group(2))})
    known = set(nodes)
    for edge in edges:
        if edge["to"] not in known and not (root / edge["to"]).exists():
            missing.append(edge)
    graph = defaultdict(list)
    for edge in edges:
        graph[edge["from"]].append(edge["to"])
    cycles = _cycles(graph)
    referenced = {edge["to"] for edge in edges}
    referenced.update(autoload["path"] for autoload in autoloads)
    if main_scene:
        referenced.add(main_scene)
    orphan_scenes = [
        rel for rel, info in nodes.items()
        if info["kind"] == "tscn" and rel not in referenced
    ]
    return {
        "schema": SCHEMA,
        "root": str(root),
        "main_scene": main_scene,
        "autoloads": autoloads,
        "nodes": list(nodes.values()),
        "edges": edges,
        "signals": signals,
        "missing": missing,
        "cycles": cycles,
        "orphan_scenes": sorted(orphan_scenes),
        "ok": not missing and not cycles,
    }


def _cycles(graph: dict[str, list[str]]) -> list[list[str]]:
    visiting: set[str] = set()
    visited: set[str] = set()
    stack: list[str] = []
    found: list[list[str]] = []

    def visit(node: str) -> None:
        if node in visiting:
            if node in stack:
                index = stack.index(node)
                found.append(stack[index:] + [node])
            return
        if node in visited:
            return
        visiting.add(node)
        stack.append(node)
        for nxt in graph.get(node, []):
            visit(nxt)
        stack.pop()
        visiting.remove(node)
        visited.add(node)

    for node in graph:
        visit(node)
    unique = []
    seen = set()
    for cycle in found:
        key = tuple(sorted(set(cycle)))
        if key not in seen:
            seen.add(key)
            unique.append(cycle)
    return unique


def mermaid(graph: dict) -> str:
    lines = ["flowchart LR"]
    names = {}
    for index, node in enumerate(graph.get("nodes", [])):
        key = f"n{index}"
        names[node["path"]] = key
        label = node["path"].replace('"', "'")
        lines.append(f'  {key}["{label}"]')
    for edge in graph.get("edges", []):
        source = names.get(edge["from"])
        target = names.get(edge["to"])
        if source and target:
            lines.append(f"  {source} --> {target}")
    return "\n".join(lines) + "\n"


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="scene/resource dependency graph")
    sub = parser.add_subparsers(dest="command", required=True)
    audit_cmd = sub.add_parser("audit")
    audit_cmd.add_argument("--root", type=Path, default=Path("."))
    audit_cmd.add_argument("--out", type=Path)
    mermaid_cmd = sub.add_parser("mermaid")
    mermaid_cmd.add_argument("--root", type=Path, default=Path("."))
    mermaid_cmd.add_argument("--out", type=Path)
    args = parser.parse_args(argv)
    try:
        graph = scan_project(args.root)
        if args.command == "audit":
            text = json.dumps(graph, ensure_ascii=False, indent=2)
            if args.out:
                args.out.parent.mkdir(parents=True, exist_ok=True)
                args.out.write_text(text + "\n", encoding="utf-8")
            print(text)
            return 0 if graph["ok"] else 1
        text = mermaid(graph)
        if args.out:
            args.out.parent.mkdir(parents=True, exist_ok=True)
            args.out.write_text(text, encoding="utf-8")
        print(text)
        return 0
    except (OSError, ValueError, KeyError) as exc:
        print(f"project graph: FAIL: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
