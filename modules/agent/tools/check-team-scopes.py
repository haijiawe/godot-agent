#!/usr/bin/env python3
"""Team scope gate: shared baseline + named bundles + exclusive owners.

Every tool in specs/tools/*.toml must live in exactly one place:

  - the shared baseline (every game-team job),
  - a shared bundle (referenced by two or more jobs),
  - an exclusive bundle (owner set, referenced only by that owner).

A job names bundles only; its effective allow list is shared + bundle tools.
This gate expands bundles, rejects overlaps/orphans/leaks, prints the effective
count per job, and compares the matrix with tests/fixtures/team_scopes_game.json.
Use --write-snapshot only after an intentional policy change.
"""

from __future__ import annotations

import json
import re
import sys
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
POLICY = ROOT / "core" / "team_policy.cpp"
SPECS = ROOT / "specs" / "tools"
SNAPSHOT = ROOT / "tests" / "fixtures" / "g250-team-scopes" / "team_scopes_game.json"

SHARED_RE = re.compile(r"static const char \*const shared_tools\[\] = \{(.*?)\};", re.S)
BUNDLE_BLOCK_RE = re.compile(r"static const BundleDef bundles\[\] = \{(.*?)\n\t\};", re.S)
BUNDLE_RE = re.compile(r'\{\s*"([^"]+)",\s*"([^"]*)",\s*"([^"]*)"\s*\}')
ROLE_RE = re.compile(
    r'add_job\("([^"]+)",\s*(?:TTR\()?"(?:[^"\\]|\\.)*"\)?,\s*(?:TTR\()?"(?:[^"\\]|\\.)*"\)?,\s*\{(.*?)\}\);',
    re.S,
)
PATTERN_RE = re.compile(r'"([^"]+)"')


def load_tools() -> tuple[list[str], list[str]]:
    names: list[str] = []
    errors: list[str] = []
    for path in sorted(SPECS.glob("*.toml")):
        data = tomllib.loads(path.read_text(encoding="utf-8"))
        for tool in data.get("tool", []):
            name = tool.get("name", "")
            if not name:
                errors.append(f"{path.name}: tool without a name")
            elif name in names:
                errors.append(f"{path.name}: duplicate tool name {name}")
            else:
                names.append(name)
    return names, errors


def load_policy() -> tuple[list[str], dict[str, tuple[str, list[str]]], dict[str, list[str]]]:
    text = POLICY.read_text(encoding="utf-8", errors="replace")
    start = text.index("bool TeamPolicy::_load_game_preset")
    end = text.index("\nbool TeamPolicy::", start + 10)
    body = text[start:end]

    shared_match = SHARED_RE.search(body)
    if not shared_match:
        raise ValueError("shared_tools[] not found")
    shared = PATTERN_RE.findall(shared_match.group(1))

    bundle_match = BUNDLE_BLOCK_RE.search(body)
    if not bundle_match:
        raise ValueError("bundles[] not found")
    bundles: dict[str, tuple[str, list[str]]] = {}
    for name, owner, tools in BUNDLE_RE.findall(bundle_match.group(1)):
        bundles[name] = (owner, [tool.strip() for tool in tools.split(",") if tool.strip()])

    roles: dict[str, list[str]] = {}
    for match in ROLE_RE.finditer(body):
        roles[match.group(1)] = PATTERN_RE.findall(match.group(2))
    return shared, bundles, roles


def effective(shared: list[str], bundles: dict[str, tuple[str, list[str]]], refs: list[str]) -> set[str]:
    out = set(shared)
    for ref in refs:
        out.update(bundles[ref][1])
    return out


def main(argv: list[str]) -> int:
    write_snapshot = "--write-snapshot" in argv
    tools, errors = load_tools()
    try:
        shared, bundles, roles = load_policy()
    except ValueError as exc:
        print(f"team scopes: FAIL {exc}", file=sys.stderr)
        return 1
    if not roles:
        print("team scopes: FAIL no game-team roles parsed from team_policy.cpp", file=sys.stderr)
        return 1

    tool_set = set(tools)
    if len(shared) != len(set(shared)):
        errors.append("shared baseline repeats a tool")
    for tool in shared:
        if tool not in tool_set:
            errors.append(f"shared baseline names unknown tool {tool}")

    owner_of: dict[str, str] = {tool: "<shared>" for tool in shared}
    for name, (owner, items) in bundles.items():
        if not items:
            errors.append(f"bundle {name}: empty")
        if len(items) != len(set(items)):
            errors.append(f"bundle {name}: repeats a tool")
        for tool in items:
            if tool not in tool_set:
                errors.append(f"bundle {name}: unknown tool {tool}")
            if tool in owner_of:
                errors.append(f"tool {tool} is in both {owner_of[tool]} and {name}")
            owner_of[tool] = name
        if owner and owner not in roles:
            errors.append(f"bundle {name}: owner {owner} is not a role")

    refs_by_bundle: dict[str, list[str]] = {name: [] for name in bundles}
    for role, refs in roles.items():
        if len(refs) != len(set(refs)):
            errors.append(f"{role}: repeats a bundle")
        if not refs:
            errors.append(f"{role}: names no bundles")
        for ref in refs:
            if ref not in bundles:
                errors.append(f"{role}: unknown bundle {ref}")
                continue
            refs_by_bundle[ref].append(role)

    for name, (owner, items) in bundles.items():
        refs = refs_by_bundle[name]
        if owner:
            if refs != [owner]:
                errors.append(f"exclusive bundle {name} must be referenced only by {owner}, got {refs}")
        elif len(refs) < 2:
            errors.append(f"shared bundle {name} is referenced by {len(refs)} role(s); mark an owner or merge it")

    effective_sets: dict[str, set[str]] = {}
    reachable: set[str] = set()
    for role in sorted(roles):
        refs = [ref for ref in roles[role] if ref in bundles]
        current = effective(shared, bundles, refs)
        effective_sets[role] = current
        reachable.update(current)
        print(
            f"team scopes: {role:12s} {len(shared):2d} shared + {len(refs):2d} bundles = {len(current):3d} tools"
        )

    missing = sorted(tool_set - reachable)
    if missing:
        errors.append(f"tools unreachable from every role: {', '.join(missing)}")
    unused = sorted(set(bundles) - {ref for refs in roles.values() for ref in refs})
    if unused:
        errors.append(f"bundles referenced by no role: {', '.join(unused)}")

    exclusive_count = sum(1 for owner, _ in bundles.values() if owner)
    print(
        f"team scopes: {len(roles)} roles, {len(tools)} tools, {len(reachable)} reachable, "
        f"{len(bundles)} bundles ({len(bundles) - exclusive_count} shared / {exclusive_count} exclusive)"
    )

    if not errors:
        snapshot = {
            "schema": 1,
            "tool_count": len(tools),
            "roles": {role: sorted(effective_sets[role]) for role in sorted(effective_sets)},
        }
        if write_snapshot:
            SNAPSHOT.parent.mkdir(parents=True, exist_ok=True)
            SNAPSHOT.write_text(json.dumps(snapshot, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
            print(f"team scopes: wrote snapshot {SNAPSHOT.relative_to(ROOT)}")
        else:
            if not SNAPSHOT.exists():
                errors.append(f"missing snapshot {SNAPSHOT.relative_to(ROOT)}; run with --write-snapshot")
            else:
                saved = json.loads(SNAPSHOT.read_text(encoding="utf-8"))
                if saved.get("tool_count") != len(tools):
                    errors.append(f"snapshot tool_count {saved.get('tool_count')} != {len(tools)}")
                if saved.get("roles") != snapshot["roles"]:
                    errors.append("snapshot role matrix changed; review and run with --write-snapshot")
                    saved_roles = saved.get("roles", {})
                    for role in sorted(set(saved_roles) | set(snapshot["roles"])):
                        before = set(saved_roles.get(role, []))
                        after = set(snapshot["roles"].get(role, []))
                        if before != after:
                            print(
                                f"team scopes: diff {role}: +{sorted(after - before)} -{sorted(before - after)}",
                                file=sys.stderr,
                            )
                            break
                else:
                    print(f"team scopes: snapshot OK ({SNAPSHOT.relative_to(ROOT)})")

    if errors:
        for error in errors:
            print(f"team scopes: FAIL {error}", file=sys.stderr)
        return 1
    print("team scopes: OK")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
