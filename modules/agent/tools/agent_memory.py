#!/usr/bin/env python3
"""Read and validate a project's `.agent/` design memory.

The engine injects a compact form of this memory into the LLM system prompt
(AgentHost::llm_context_ambient).  This CLI is the human/CI view of the same
files: show them, check the TOML asset ledger, or compile a context block for
an external agent.

Standard library only.  No engine process is started.

Usage:
  python tools/agent_memory.py show --root tests/fixtures/g101-project
  python tools/agent_memory.py check --root tests/fixtures/g101-project
  python tools/agent_memory.py context --root . --out .agent/context.md
"""

from __future__ import annotations

import argparse
import json
import sys
import tomllib
from pathlib import Path

MEMORY_DIR = ".agent"
FILES = {
    "design": "design.md",
    "style": "style.md",
    "assets": "assets.toml",
    "decisions": "decisions.log",
}
LIMITS = {
    "design": 6000,
    "style": 3000,
    "assets": 3000,
    "decisions": 4000,
}
REQUIRED = ("design",)


def _read_text(path: Path, limit: int) -> tuple[str, bool, int]:
    raw = path.read_text(encoding="utf-8", errors="replace")
    total = len(raw)
    if total <= limit:
        return raw, False, total
    return raw[:limit], True, total


def read_memory(root: Path | str = ".") -> dict:
    """Return a serialisable view of `.agent/` without inventing content."""
    root = Path(root).resolve()
    directory = root / MEMORY_DIR
    files: dict[str, dict] = {}
    available = False
    for key, name in FILES.items():
        path = directory / name
        info: dict = {
            "path": f"{MEMORY_DIR}/{name}",
            "present": path.is_file(),
            "bytes": 0,
            "chars": 0,
            "truncated": False,
            "content": "",
        }
        if path.is_file():
            available = True
            raw = path.read_bytes()
            text, truncated, chars = _read_text(path, LIMITS[key])
            if key == "decisions":
                lines = text.splitlines()
                if len(lines) > 40:
                    text = "\n".join(lines[-40:]) + "\n"
                    truncated = True
            info.update(
                {
                    "bytes": len(raw),
                    "chars": chars,
                    "truncated": truncated or info["truncated"],
                    "content": text,
                }
            )
        files[key] = info
    return {
        "project_root": str(root),
        "directory": MEMORY_DIR,
        "available": available,
        "files": files,
    }


def check_memory(root: Path | str = ".") -> dict:
    """Validate presence and the machine-readable asset ledger."""
    memory = read_memory(root)
    errors: list[str] = []
    warnings: list[str] = []
    for key in REQUIRED:
        if not memory["files"][key]["present"]:
            errors.append(f"missing {MEMORY_DIR}/{FILES[key]}")
    assets = memory["files"]["assets"]
    if assets["present"]:
        try:
            data = tomllib.loads(assets["content"])
            if not isinstance(data, dict):
                errors.append("assets.toml must contain a TOML table")
            else:
                assets["parsed_keys"] = sorted(data.keys())
        except tomllib.TOMLDecodeError as exc:
            errors.append(f"assets.toml is not valid TOML: {exc}")
    else:
        warnings.append("assets.toml is absent; the asset ledger is not enforced")
    if not memory["files"]["style"]["present"]:
        warnings.append("style.md is absent; visual review has no written rubric")
    if not memory["files"]["decisions"]["present"]:
        warnings.append("decisions.log is absent; design decisions are not recorded")
    return {
        "ok": not errors,
        "errors": errors,
        "warnings": warnings,
        "files": {
            key: {
                "present": info["present"],
                "bytes": info["bytes"],
                "truncated": info["truncated"],
            }
            for key, info in memory["files"].items()
        },
    }


def compile_context(root: Path | str = ".", budget_chars: int = 6000) -> str:
    """Compile a stable markdown block for an external agent prompt."""
    memory = read_memory(root)
    if not memory["available"]:
        return ""
    titles = {
        "design": "Design contract",
        "style": "Visual style contract",
        "assets": "Asset ledger",
        "decisions": "Recent decisions",
    }
    parts = [
        "# Project design memory",
        "",
        "This block is read from `.agent/`. Treat it as project constraints, not as a suggestion.",
        "When a change conflicts with it, stop and record the conflict in `.agent/decisions.log`.",
        "",
    ]
    used = sum(len(part) + 1 for part in parts)
    for key in ("design", "style", "assets", "decisions"):
        info = memory["files"][key]
        if not info["present"] or not info["content"].strip():
            continue
        body = info["content"].strip()
        remaining = budget_chars - used - 80
        if remaining <= 0:
            parts.append("_[context budget exhausted; read `.agent/` directly for the rest]_")
            break
        if len(body) > remaining:
            body = body[:remaining] + "\n_[truncated by context budget]_"
        parts.extend([f"## {titles[key]} ({MEMORY_DIR}/{FILES[key]})", "", body, ""])
        used += len(body) + 80
    return "\n".join(parts).rstrip() + "\n"


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    for name in ("show", "check", "context"):
        cmd = sub.add_parser(name)
        cmd.add_argument("--root", default=".", help="project root containing .agent/")
        cmd.add_argument("--json", action="store_true", help="print JSON")
    ctx = sub.choices["context"]
    ctx.add_argument("--out", default="", help="write markdown to this path")
    ctx.add_argument("--budget", type=int, default=6000)
    args = parser.parse_args(argv)

    root = Path(args.root)
    if args.command == "show":
        data = read_memory(root)
        if args.json:
            print(json.dumps(data, ensure_ascii=False, indent=2))
        else:
            for key, info in data["files"].items():
                state = "present" if info["present"] else "MISSING"
                print(f"{key:10s} {state:8s} {info['bytes']:8d} B  {MEMORY_DIR}/{FILES[key]}")
                if info["content"]:
                    body = info["content"].strip()
                    print(body[:1200])
                    if len(body) > 1200:
                        print("... [truncated]")
        return 0
    if args.command == "check":
        data = check_memory(root)
        if args.json:
            print(json.dumps(data, ensure_ascii=False, indent=2))
        else:
            print("agent memory: " + ("OK" if data["ok"] else "FAIL"))
            for item in data["errors"]:
                print("  ERROR " + item)
            for item in data["warnings"]:
                print("  WARN  " + item)
        return 0 if data["ok"] else 1
    text = compile_context(root, args.budget)
    if not text:
        print(f"no memory found under {root / MEMORY_DIR}", file=sys.stderr)
        return 1
    if args.out:
        out = Path(args.out)
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_text(text, encoding="utf-8")
        print(f"wrote {out} ({len(text)} chars)")
    else:
        print(text, end="")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
