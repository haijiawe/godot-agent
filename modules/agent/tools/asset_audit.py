#!/usr/bin/env python3
"""Audit a project's asset ledger against the files on disk.

`.agent/assets.toml` is the contract: every runtime asset should have a path,
a source/provenance and (when third-party) a license file. This tool catches the
boring release failures: a path typo, a missing font license, an asset that is
no longer referenced, or a sprite that was added without being registered.

Examples:
  python tools/asset_audit.py --root tests/fixtures/g101-project
  python tools/asset_audit.py --root . --strict --out artifacts/assets.json
"""
from __future__ import annotations

import argparse
import hashlib
import json
import sys
import tomllib
from pathlib import Path

SCHEMA = 1
ASSET_SUFFIXES = {
    ".png", ".jpg", ".jpeg", ".webp", ".svg", ".ttf", ".otf", ".woff", ".woff2",
    ".wav", ".ogg", ".mp3", ".flac", ".glb", ".gltf", ".obj", ".fbx", ".res",
    ".tres", ".tscn", ".gdshader", ".gdshaderinc",
}
LICENSE_SUFFIXES = {".txt", ".md"}
IGNORE_SUFFIXES = {".import", ".uid", ".md5", ".tmp"}


def _sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def _iter_entries(data: dict, prefix: str = ""):
    for key, value in data.items():
        if not isinstance(value, dict):
            continue
        label = f"{prefix}.{key}" if prefix else key
        if isinstance(value.get("path"), str):
            yield label, value
        else:
            yield from _iter_entries(value, label)


def _project_text(root: Path) -> str:
    chunks = []
    for suffix in (".tscn", ".tres", ".gd", ".godot", ".cfg", ".json", ".toml"):
        for path in root.rglob(f"*{suffix}"):
            if ".godot" in path.parts or ".agent" in path.parts:
                continue
            if "build" in path.parts or "qa/out" in path.as_posix():
                continue
            try:
                chunks.append(path.read_text(encoding="utf-8", errors="ignore"))
            except OSError:
                continue
    return "\n".join(chunks)


def audit(root: Path, ledger_path: Path | None = None, strict: bool = False) -> dict:
    root = root.resolve()
    ledger_path = ledger_path or root / ".agent" / "assets.toml"
    errors = []
    warnings = []
    entries = []
    if not ledger_path.exists():
        errors.append({"kind": "ledger_missing", "path": str(ledger_path)})
        data = {}
    else:
        try:
            data = tomllib.loads(ledger_path.read_text(encoding="utf-8"))
        except (OSError, tomllib.TOMLDecodeError) as exc:
            return {"schema": SCHEMA, "root": str(root), "ok": False,
                    "errors": [{"kind": "ledger_invalid", "detail": str(exc)}],
                    "warnings": [], "entries": []}
    text = _project_text(root)
    ledger_paths: set[str] = set()
    license_paths: set[str] = set()
    for _label, entry in _iter_entries(data):
        license_path = entry.get("license")
        if isinstance(license_path, str) and license_path.strip():
            license_paths.add(license_path)
    for label, entry in _iter_entries(data):
        raw_path = str(entry["path"])
        path = (root / raw_path).resolve()
        ledger_paths.add(raw_path)
        record = {"name": label, "path": raw_path, "exists": path.exists()}
        if entry.get("enabled") is False:
            record["enabled"] = False
        if path.is_dir():
            files = [item for item in path.rglob("*") if item.is_file()
                     and item.suffix.lower() not in IGNORE_SUFFIXES]
            record["kind"] = "directory"
            record["files"] = len(files)
            expected = entry.get("count")
            if expected is not None and int(expected) != len(files):
                errors.append({"kind": "count_mismatch", "name": label,
                               "expected": int(expected), "actual": len(files)})
            if not files:
                errors.append({"kind": "empty_directory", "name": label, "path": raw_path})
            for item in files:
                if not any(item.name in source for source in (text,)):
                    warnings.append({"kind": "unreferenced_file", "name": label,
                                     "file": str(item.relative_to(root))})
        elif path.is_file():
            record["kind"] = "file"
            record["size"] = path.stat().st_size
            record["sha256"] = _sha256(path)
            record["suffix"] = path.suffix.lower()
            is_license = raw_path in license_paths
            if path.suffix.lower() not in ASSET_SUFFIXES and not (
                    is_license and path.suffix.lower() in LICENSE_SUFFIXES):
                warnings.append({"kind": "unexpected_type", "name": label, "suffix": path.suffix})
            if not entry.get("source"):
                warnings.append({"kind": "missing_source", "name": label})
            license_path = entry.get("license")
            if license_path:
                license_file = (root / str(license_path)).resolve()
                record["license"] = str(license_path)
                if not license_file.is_file():
                    errors.append({"kind": "license_missing", "name": label,
                                   "license": str(license_path)})
            if not is_license and raw_path not in text and path.name not in text:
                warnings.append({"kind": "unreferenced", "name": label, "path": raw_path})
        else:
            errors.append({"kind": "asset_missing", "name": label, "path": raw_path})
        entries.append(record)

    actual = set()
    ledger_dirs: set[str] = set()
    for label, entry in _iter_entries(data):
        path = (root / str(entry["path"])).resolve()
        if path.is_dir():
            ledger_dirs.add(str(entry["path"]).rstrip("/"))
    assets_root = root / "assets"
    if assets_root.is_dir():
        for path in assets_root.rglob("*"):
            if path.is_file() and path.suffix.lower() not in IGNORE_SUFFIXES | {".import"}:
                actual.add(path.relative_to(root).as_posix())
    for rel in sorted(actual):
        if any(rel == directory or rel.startswith(directory + "/") for directory in ledger_dirs):
            continue
        if rel not in ledger_paths:
            warnings.append({"kind": "unregistered_asset", "path": rel})
    for rel in sorted(ledger_paths - actual):
        if (root / rel).is_dir():
            continue

    result = {
        "schema": SCHEMA,
        "root": str(root),
        "ledger": str(ledger_path),
        "entries": entries,
        "actual_assets": len(actual),
        "ledger_paths": len(ledger_paths),
        "errors": errors,
        "warnings": warnings,
        "ok": not errors and (not strict or not warnings),
    }
    return result


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="asset ledger audit")
    parser.add_argument("command", nargs="?", default="audit", choices=["audit"])
    parser.add_argument("--root", type=Path, default=Path("."))
    parser.add_argument("--ledger", type=Path)
    parser.add_argument("--out", type=Path)
    parser.add_argument("--strict", action="store_true")
    args = parser.parse_args(argv)
    try:
        report = audit(args.root, args.ledger, args.strict)
        text = json.dumps(report, ensure_ascii=False, indent=2)
        if args.out:
            args.out.parent.mkdir(parents=True, exist_ok=True)
            args.out.write_text(text + "\n", encoding="utf-8")
        print(text)
        return 0 if report["ok"] else 1
    except (OSError, ValueError, KeyError, json.JSONDecodeError, tomllib.TOMLDecodeError) as exc:
        print(f"asset audit: FAIL: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
