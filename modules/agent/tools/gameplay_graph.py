#!/usr/bin/env python3
"""Validate and render a high-level gameplay/content graph.

Atomic scene tools can build a level; they cannot tell you whether the quest,
dialogue, encounter and state-machine flow is coherent.  This sidecar defines a
small JSON graph that the agent can write and validate before translating it
into scenes, dialogue resources and encounter scripts.

Node types: quest, dialogue, encounter, state, checkpoint.
Edges are `next` ids.  Cycles are allowed, but reported for quest/dialogue
nodes because they usually mean an accidental loop.

Usage:
  python tools/gameplay_graph.py validate --graph content/graph.json
  python tools/gameplay_graph.py summary  --graph content/graph.json
  python tools/gameplay_graph.py mermaid  --graph content/graph.json --out flow.md
"""

from __future__ import annotations

import argparse
import json
import sys
from collections import Counter, deque
from pathlib import Path

NODE_TYPES = {"quest", "dialogue", "encounter", "state", "checkpoint"}
TYPE_COLORS = {
    "quest": "#4C78A8",
    "dialogue": "#72B7B2",
    "encounter": "#E45756",
    "state": "#F2CF5B",
    "checkpoint": "#54A24B",
}


def _as_list(value) -> list:
    if value is None:
        return []
    if isinstance(value, str):
        return [value]
    if isinstance(value, list):
        return value
    return [value]


def validate_graph(data: dict) -> dict:
    errors: list[str] = []
    warnings: list[str] = []
    if not isinstance(data, dict):
        return {"ok": False, "errors": ["graph root must be a JSON object"], "warnings": []}
    if data.get("schema") != 1:
        errors.append("schema must be 1")
    nodes = data.get("nodes")
    if not isinstance(nodes, list) or not nodes:
        return {"ok": False, "errors": errors + ["nodes must be a non-empty array"], "warnings": []}
    by_id: dict[str, dict] = {}
    edges: list[tuple[str, str]] = []
    for index, node in enumerate(nodes):
        if not isinstance(node, dict):
            errors.append(f"nodes[{index}] must be an object")
            continue
        node_id = node.get("id")
        if not isinstance(node_id, str) or not node_id.strip():
            errors.append(f"nodes[{index}].id must be a non-empty string")
            continue
        if node_id in by_id:
            errors.append(f"duplicate node id: {node_id}")
            continue
        node_type = node.get("type")
        if node_type not in NODE_TYPES:
            errors.append(f"{node_id}: type must be one of {sorted(NODE_TYPES)}")
        by_id[node_id] = node
    entry = data.get("entry")
    if not isinstance(entry, str) or not entry:
        errors.append("entry must be a node id")
    elif entry not in by_id:
        errors.append(f"entry points to unknown node: {entry}")
    for node_id, node in by_id.items():
        for target in _as_list(node.get("next")):
            if not isinstance(target, str) or not target:
                errors.append(f"{node_id}: next entries must be non-empty strings")
                continue
            if target == node_id:
                errors.append(f"{node_id}: self edge")
            if target not in by_id:
                errors.append(f"{node_id}: next points to unknown node: {target}")
            else:
                edges.append((node_id, target))
    if not errors:
        reachable = set()
        queue = deque([entry])
        depth = {entry: 0}
        while queue:
            current = queue.popleft()
            if current in reachable:
                continue
            reachable.add(current)
            for target in _as_list(by_id[current].get("next")):
                if target not in depth:
                    depth[target] = depth[current] + 1
                    queue.append(target)
        for node_id in by_id:
            if node_id not in reachable:
                warnings.append(f"unreachable node: {node_id}")
        terminals = [node_id for node_id, node in by_id.items() if not _as_list(node.get("next"))]
        if not terminals:
            errors.append("graph has no terminal node")
        # Cycle detection (DFS color) for reporting.
        color = {node_id: 0 for node_id in by_id}
        cycles: list[str] = []

        def visit(node_id: str, stack: list[str]) -> None:
            color[node_id] = 1
            stack.append(node_id)
            for target in _as_list(by_id[node_id].get("next")):
                if target not in by_id:
                    continue
                if color[target] == 1:
                    start = stack.index(target) if target in stack else 0
                    cycles.append(" -> ".join(stack[start:] + [target]))
                elif color[target] == 0:
                    visit(target, stack)
            stack.pop()
            color[node_id] = 2

        for node_id in by_id:
            if color[node_id] == 0:
                visit(node_id, [])
        for cycle in cycles:
            warnings.append(f"cycle: {cycle}")
            for node_id in cycle.split(" -> "):
                node = by_id.get(node_id)
                if node and node.get("type") in {"quest", "dialogue"}:
                    warnings.append(f"cycle passes through {node.get('type')} node {node_id}")
                    break
    else:
        terminals = []
        depth = {}
        reachable = set()
    counts = Counter(node.get("type", "?") for node in by_id.values())
    return {
        "ok": not errors,
        "errors": errors,
        "warnings": list(dict.fromkeys(warnings)),
        "stats": {
            "nodes": len(by_id),
            "edges": len(edges),
            "types": dict(sorted(counts.items())),
            "entry": entry,
            "terminals": terminals,
            "reachable": len(reachable),
            "max_depth": max(depth.values()) if depth else 0,
        },
    }


def to_mermaid(data: dict) -> str:
    lines = ["flowchart TD"]
    for node in data.get("nodes", []):
        node_id = node.get("id")
        if not isinstance(node_id, str):
            continue
        label = str(node.get("title") or node_id).replace('"', "'")
        kind = node.get("type", "quest")
        color = TYPE_COLORS.get(kind, "#999999")
        lines.append(f'  {node_id}["{label}<br/><small>{kind}</small>"]')
        lines.append(f"  style {node_id} fill:{color},color:#fff,stroke:#222")
    for node in data.get("nodes", []):
        source = node.get("id")
        for target in _as_list(node.get("next")):
            if isinstance(source, str) and isinstance(target, str):
                lines.append(f"  {source} --> {target}")
    return "\n".join(lines) + "\n"


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    for name in ("validate", "summary", "mermaid"):
        cmd = sub.add_parser(name)
        cmd.add_argument("--graph", required=True)
        cmd.add_argument("--json", action="store_true")
        cmd.add_argument("--strict", action="store_true", help="treat warnings as failure")
        if name == "mermaid":
            cmd.add_argument("--out", default="")
    args = parser.parse_args(argv)
    try:
        data = json.loads(Path(args.graph).read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        print(f"gameplay_graph: {exc}", file=sys.stderr)
        return 2
    result = validate_graph(data)
    if args.command == "mermaid":
        text = to_mermaid(data)
        if args.out:
            Path(args.out).write_text(text, encoding="utf-8")
            print(f"wrote {args.out}")
        else:
            print(text, end="")
        return 0 if result["ok"] else 1
    if args.command == "summary":
        print(json.dumps({"valid": result["ok"], "stats": result.get("stats", {}), "errors": result["errors"], "warnings": result["warnings"]}, ensure_ascii=False, indent=2))
        return 0 if result["ok"] else 1
    if args.json:
        print(json.dumps(result, ensure_ascii=False, indent=2))
    else:
        print("graph: " + ("OK" if result["ok"] else "FAIL"))
        for item in result["errors"]:
            print("  ERROR " + item)
        for item in result["warnings"]:
            print("  WARN  " + item)
        print("  " + json.dumps(result.get("stats", {}), ensure_ascii=False))
    failed = not result["ok"] or (args.strict and bool(result["warnings"]))
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
