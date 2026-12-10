#!/usr/bin/env python3
"""Build and query a compact Godot class-reference index.

The engine's ClassDB reflection knows method names and argument types, but not
what a method means, which default is safe, or whether an API is deprecated.
Godot ships the authoritative XML under ``doc/classes``. This tool turns that
XML into a small JSON index that an external agent or CI job can query without
starting the engine.

Examples:
  python tools/godot_docs.py build --classes-dir D:/godot-master/godot-master/doc/classes
  python tools/godot_docs.py class --name Node --members
  python tools/godot_docs.py method --class Node --name add_child
  python tools/godot_docs.py search --query "physics ray"
  python tools/godot_docs.py export --out docs/reference/godot-api.md --top 40
"""
from __future__ import annotations

import argparse
import json
import re
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

SCHEMA = 1
DEFAULT_INDEX = Path("docs/reference/godot-api-index.json")
DEFAULT_CLASSES = Path(r"D:/godot-master/godot-master/doc/classes")
TOP_CLASSES = [
    "Node", "Node2D", "Node3D", "SceneTree", "Viewport", "Window",
    "Control", "Label", "RichTextLabel", "Button", "TextureRect", "Panel",
    "CharacterBody2D", "CharacterBody3D", "RigidBody2D", "RigidBody3D",
    "Area2D", "Area3D", "CollisionShape2D", "CollisionShape3D",
    "Sprite2D", "AnimatedSprite2D", "AnimationPlayer", "AnimationTree",
    "TileMapLayer", "TileMap", "Camera2D", "Camera3D", "Light2D", "Light3D",
    "AudioStreamPlayer", "AudioStreamPlayer2D", "AudioStreamPlayer3D",
    "Resource", "PackedScene", "Material", "ShaderMaterial", "Theme",
    "Input", "InputMap", "InputEvent", "InputEventKey", "InputEventMouseButton",
    "PhysicsDirectSpaceState2D", "PhysicsDirectSpaceState3D",
    "NavigationAgent2D", "NavigationAgent3D", "NavigationRegion2D",
    "Tween", "Timer", "Engine", "OS", "Time", "FileAccess", "DirAccess",
    "JSON", "RandomNumberGenerator", "Vector2", "Vector3", "Rect2", "Color",
]


def _text(node: ET.Element | None, limit: int = 1200) -> str:
    if node is None:
        return ""
    value = " ".join("".join(node.itertext()).split())
    return value[:limit]


def _bool_attr(node: ET.Element, name: str) -> bool:
    return node.get(name, "").lower() in {"true", "1", "yes"}


def _member(node: ET.Element, desc_limit: int) -> dict:
    item = {
        "name": node.get("name", ""),
        "type": node.get("type", ""),
        "description": _text(node.find("description"), desc_limit),
    }
    default = node.get("default")
    if default is not None:
        item["default"] = default
    if _bool_attr(node, "deprecated"):
        item["deprecated"] = True
    if _bool_attr(node, "experimental"):
        item["experimental"] = True
    enum = node.get("enum")
    if enum:
        item["enum"] = enum
    return item


def _method(node: ET.Element, desc_limit: int) -> dict:
    item = {
        "name": node.get("name", ""),
        "return": node.get("return", ""),
        "description": _text(node.find("description"), desc_limit),
        "args": [],
    }
    if _bool_attr(node, "deprecated"):
        item["deprecated"] = True
    if _bool_attr(node, "experimental"):
        item["experimental"] = True
    qualifiers = node.get("qualifiers")
    if qualifiers:
        item["qualifiers"] = qualifiers
    for arg in node.findall("./param"):
        arg_item = {"name": arg.get("name", ""), "type": arg.get("type", "")}
        default = arg.get("default")
        if default is not None:
            arg_item["default"] = default
        enum = arg.get("enum")
        if enum:
            arg_item["enum"] = enum
        item["args"].append(arg_item)
    return item


def parse_class(path: Path, desc_limit: int = 800, member_limit: int = 300) -> dict:
    root = ET.parse(path).getroot()
    methods = [_method(n, member_limit) for n in root.findall("./methods/method")]
    properties = [_member(n, member_limit) for n in root.findall("./members/member")]
    signals = [_member(n, member_limit) for n in root.findall("./signals/signal")]
    constants = [_member(n, member_limit) for n in root.findall("./constants/constant")]
    enums = []
    for enum in root.findall("./constants/enum"):
        enums.append({
            "name": enum.get("name", ""),
            "values": [
                {"name": c.get("name", ""), "value": c.get("value", ""),
                 "description": _text(c.find("description"), member_limit)}
                for c in enum.findall("./constant")
            ],
        })
    item = {
        "name": root.get("name", path.stem),
        "inherits": root.get("inherits", ""),
        "api_type": root.get("api_type", ""),
        "brief": _text(root.find("brief_description"), 400),
        "description": _text(root.find("description"), desc_limit),
        "methods": methods,
        "properties": properties,
        "signals": signals,
        "constants": constants,
    }
    if enums:
        item["enums"] = enums
    return item


def build_index(classes_dir: Path, desc_limit: int = 800, member_limit: int = 300) -> dict:
    if not classes_dir.is_dir():
        raise FileNotFoundError(f"Godot classes directory not found: {classes_dir}")
    classes = []
    for path in sorted(classes_dir.glob("*.xml")):
        try:
            classes.append(parse_class(path, desc_limit, member_limit))
        except ET.ParseError as exc:
            raise ValueError(f"cannot parse {path.name}: {exc}") from exc
    classes.sort(key=lambda row: row["name"].lower())
    return {
        "schema": SCHEMA,
        "source": str(classes_dir),
        "count": len(classes),
        "classes": classes,
    }


def _load(index_path: Path) -> dict:
    if not index_path.exists():
        raise FileNotFoundError(
            f"index not found: {index_path}; run `python tools/godot_docs.py build` first"
        )
    data = json.loads(index_path.read_text(encoding="utf-8"))
    if data.get("schema") != SCHEMA:
        raise ValueError(f"unsupported index schema: {data.get('schema')}")
    return data


def _find_class(index: dict, name: str) -> dict | None:
    low = name.lower()
    for item in index.get("classes", []):
        if item["name"].lower() == low:
            return item
    return None


def _signature(method: dict) -> str:
    args = []
    for arg in method.get("args", []):
        text = f"{arg.get('name', '')}: {arg.get('type', '')}".strip()
        if "default" in arg:
            text += f" = {arg['default']}"
        args.append(text)
    return f"{method.get('return') or 'void'} {method.get('name', '')}({', '.join(args)})"


def class_view(index: dict, name: str, members: bool = True) -> dict:
    item = _find_class(index, name)
    if item is None:
        raise KeyError(f"class not found: {name}")
    out = {k: item.get(k) for k in ("name", "inherits", "api_type", "brief", "description")}
    if members:
        out["methods"] = [
            {"signature": _signature(m), **m} for m in item.get("methods", [])
        ]
        out["properties"] = item.get("properties", [])
        out["signals"] = item.get("signals", [])
    else:
        out["method_count"] = len(item.get("methods", []))
        out["property_count"] = len(item.get("properties", []))
    return out


def method_view(index: dict, class_name: str, method_name: str) -> dict:
    item = _find_class(index, class_name)
    if item is None:
        raise KeyError(f"class not found: {class_name}")
    for method in item.get("methods", []):
        if method["name"].lower() == method_name.lower():
            return {"class": item["name"], "signature": _signature(method), **method}
    raise KeyError(f"method not found: {class_name}.{method_name}")


def search(index: dict, query: str, limit: int = 20) -> list[dict]:
    terms = [term.lower() for term in re.split(r"\s+", query.strip()) if term]
    if not terms:
        return []
    hits = []
    for item in index.get("classes", []):
        class_hay = f"{item['name']} {item.get('brief', '')} {item.get('description', '')}".lower()
        class_score = sum(3 if term in item["name"].lower() else 1 for term in terms if term in class_hay)
        if class_score:
            hits.append({
                "kind": "class", "class": item["name"], "score": class_score,
                "brief": item.get("brief", ""),
            })
        for method in item.get("methods", []):
            hay = f"{method['name']} {method.get('description', '')}".lower()
            score = sum(3 if term in method["name"].lower() else 1 for term in terms if term in hay)
            if score:
                hits.append({
                    "kind": "method", "class": item["name"], "name": method["name"],
                    "score": score, "signature": _signature(method),
                    "brief": method.get("description", "")[:240],
                })
    hits.sort(key=lambda row: (-row["score"], row["class"].lower(), row.get("name", "")))
    return hits[:limit]


def export_markdown(index: dict, out: Path, classes: list[str] | None = None,
                    top: int = 0) -> int:
    names = classes or TOP_CLASSES
    if top:
        names = names[:top]
    lines = [
        "# Godot 4.8 API quick reference",
        "",
        "> Generated from `doc/classes/*.xml` by `tools/godot_docs.py`.",
        "> Use `python tools/godot_docs.py search --query ...` for the full 833-class index.",
        "",
    ]
    written = 0
    for name in names:
        item = _find_class(index, name)
        if item is None:
            continue
        written += 1
        lines.append(f"## {item['name']}")
        if item.get("inherits"):
            lines.append(f"Inherits: `{item['inherits']}`")
        lines.append("")
        lines.append(item.get("brief") or item.get("description") or "")
        lines.append("")
        methods = item.get("methods", [])
        if methods:
            lines.append("| Signature | Notes |")
            lines.append("|---|---|")
            for method in methods[:120]:
                note = method.get("description", "").replace("|", "\\|")[:180]
                lines.append(f"| `{_signature(method)}` | {note} |")
            lines.append("")
            if len(methods) > 120:
                lines.append(f"_{len(methods) - 120} more methods omitted; query the JSON index._")
                lines.append("")
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text("\n".join(lines).rstrip() + "\n", encoding="utf-8")
    return written


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Godot class-reference index")
    parser.add_argument("--index", type=Path, default=DEFAULT_INDEX)
    sub = parser.add_subparsers(dest="command", required=True)

    build = sub.add_parser("build")
    build.add_argument("--classes-dir", type=Path, default=DEFAULT_CLASSES)
    build.add_argument("--out", type=Path, default=DEFAULT_INDEX)
    build.add_argument("--desc-limit", type=int, default=800)
    build.add_argument("--member-limit", type=int, default=300)

    cls = sub.add_parser("class")
    cls.add_argument("--name", required=True)
    cls.add_argument("--members", action="store_true")
    cls.add_argument("--json", action="store_true")

    method = sub.add_parser("method")
    method.add_argument("--class", dest="class_name", required=True)
    method.add_argument("--name", required=True)
    method.add_argument("--json", action="store_true")

    search_cmd = sub.add_parser("search")
    search_cmd.add_argument("--query", required=True)
    search_cmd.add_argument("--limit", type=int, default=20)
    search_cmd.add_argument("--json", action="store_true")

    export = sub.add_parser("export")
    export.add_argument("--out", type=Path, default=Path("docs/reference/godot-api.md"))
    export.add_argument("--classes", default="", help="comma-separated class names")
    export.add_argument("--top", type=int, default=0)

    sub.add_parser("stats")

    args = parser.parse_args(argv)
    try:
        if args.command == "build":
            index = build_index(args.classes_dir, args.desc_limit, args.member_limit)
            args.out.parent.mkdir(parents=True, exist_ok=True)
            args.out.write_text(json.dumps(index, ensure_ascii=False, separators=(",", ":")), encoding="utf-8")
            print(f"godot docs: OK ({index['count']} classes, {args.out})")
            return 0
        index = _load(args.index)
        if args.command == "class":
            data = class_view(index, args.name, args.members)
            if args.json:
                print(json.dumps(data, ensure_ascii=False, indent=2))
            else:
                print(f"{data['name']} inherits {data.get('inherits') or '-'}")
                print(data.get("brief") or data.get("description") or "")
                if args.members:
                    for method in data.get("methods", []):
                        print("  " + method["signature"])
        elif args.command == "method":
            data = method_view(index, args.class_name, args.name)
            print(json.dumps(data, ensure_ascii=False, indent=2) if args.json else data["signature"])
        elif args.command == "search":
            hits = search(index, args.query, args.limit)
            if args.json:
                print(json.dumps(hits, ensure_ascii=False, indent=2))
            else:
                for hit in hits:
                    if hit["kind"] == "class":
                        print(f"[class] {hit['class']}: {hit['brief'][:120]}")
                    else:
                        print(f"[method] {hit['class']}.{hit['signature']}")
        elif args.command == "export":
            names = [name.strip() for name in args.classes.split(",") if name.strip()] or None
            count = export_markdown(index, args.out, names, args.top)
            print(f"godot docs: exported {count} classes to {args.out}")
        elif args.command == "stats":
            print(json.dumps({"schema": index["schema"], "count": index["count"]}, ensure_ascii=False))
        return 0
    except (OSError, ValueError, KeyError, json.JSONDecodeError) as exc:
        print(f"godot docs: FAIL: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
