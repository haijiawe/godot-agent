#!/usr/bin/env python3
"""Repository checks that do not need a Godot binary.

Runs the directory-layout gate, the tool-contract drift gate, and byte-compiles
every Python entry point. The real-engine suites (tests/g1_smoke.py,
tests/g2_smoke.py, tests/g0_smoke.py) are separate because they need
bin/godot.windows.editor.x86_64.console.exe.
"""

from __future__ import annotations

import py_compile
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

ROOT_DIRS = {
    "benchmarks",
    "dist",
    "docs",
    "examples",
    "patches",
    # Markdown-only: the reviewable playbook sources compiled into
    # playbook/playbook_builtin.cpp.
    "playbooks",
    # Markdown-only: installable capability packs compiled into
    # skill/skill_bundled.cpp (`skills/<pack>/SKILL.md` + reference files).
    "skills",
    "qa",
    "specs",
    "tests",
    "tools",
}
ROOT_FILES = {
    ".gitignore",
    "AGENTS.md",
    "HANDOFF.md",
    "LICENSE.txt",
    "PATCHES.md",
    "README.md",
    "SCsub",
    "VERSION",
    "config.py",
}

DOC_NAME_RE = re.compile(r"^(\d{2,3})-[a-z0-9-]+\.md$")
TEST_NAME_RE = re.compile(
    r"^(?:g\d+[a-z]?_[a-z0-9_]+|c6_game|harness|real_model_e2e)\.py$"
)
FIXTURE_NAME_RE = re.compile(r"^(?:g\d+[a-z]?-[a-z0-9-]+|real-model-project)$")
EVIDENCE_DIR_RE = re.compile(r"^g\d+[a-z]?$")
QA_NAME_RE = re.compile(r"^(?:g\d+-[a-z0-9-]+\.json|README\.md)$")


def _layout_errors() -> list[str]:
    errors: list[str] = []

    for entry in ROOT.iterdir():
        if entry.name == ".git" or entry.name.startswith("."):
            continue
        if entry.is_dir():
            # C++ domain directories live beside the module build files.
            is_cpp_domain = any(entry.glob("*.cpp")) or any(entry.glob("*.h"))
            if entry.name not in ROOT_DIRS and not is_cpp_domain:
                errors.append(f"root: unregistered directory {entry.name}/")
        elif entry.is_file():
            if entry.name in ROOT_FILES or entry.suffix in {".cpp", ".h", ".md", ".py"}:
                continue
            errors.append(f"root: unregistered file {entry.name}")

    docs = ROOT / "docs"
    index_text = (docs / "INDEX.md").read_text(encoding="utf-8")
    seen_doc_numbers: dict[int, str] = {}
    for entry in docs.iterdir():
        if entry.is_dir():
            if entry.name not in {"reference", "evidence", "design"}:
                errors.append(f"docs: unregistered directory {entry.name}/")
            continue
        if entry.name in {"INDEX.md", "README.md"}:
            continue
        match = DOC_NAME_RE.match(entry.name)
        if not match:
            errors.append(f"docs: expected NNN-<slug>.md, got {entry.name}")
            continue
        number = int(match.group(1))
        if number in seen_doc_numbers:
            errors.append(
                f"docs: duplicate document number {number:03d}: "
                f"{seen_doc_numbers[number]} and {entry.name}"
            )
        seen_doc_numbers[number] = entry.name
        if f"]({entry.name})" not in index_text:
            errors.append(f"docs: {entry.name} is missing from INDEX.md")

    if (docs / "images").exists():
        errors.append("docs: images/ is retired; put screenshots under evidence/gMMM/")

    reference = docs / "reference"
    if reference.exists():
        for entry in reference.iterdir():
            if entry.is_dir():
                errors.append(f"docs/reference: unexpected directory {entry.name}/")
            elif entry.suffix not in {".md", ".json"}:
                errors.append(f"docs/reference: unexpected file {entry.name}")

    evidence = docs / "evidence"
    if evidence.exists():
        for entry in evidence.iterdir():
            if entry.is_dir() and not EVIDENCE_DIR_RE.match(entry.name):
                errors.append(
                    f"docs/evidence: expected gMMM/ or gMMM<letter>/, got {entry.name}/"
                )
            elif entry.is_file():
                errors.append(f"docs/evidence: files must live under gMMM/, got {entry.name}")

    tests = ROOT / "tests"
    for entry in tests.iterdir():
        if entry.is_dir():
            if entry.name != "fixtures":
                errors.append(f"tests: unregistered directory {entry.name}/")
        elif entry.name == "README.md":
            continue
        elif entry.suffix in {".cpp", ".h", ".hpp"}:
            continue
        elif entry.suffix == ".py":
            if not TEST_NAME_RE.match(entry.name):
                errors.append(
                    f"tests: expected gMMM_<slug>.py or registered entry, got {entry.name}"
                )
        else:
            errors.append(f"tests: unexpected file {entry.name}")

    fixtures = tests / "fixtures"
    if fixtures.exists():
        for entry in fixtures.iterdir():
            if not entry.is_dir():
                errors.append(f"tests/fixtures: expected directories, got {entry.name}")
            elif not FIXTURE_NAME_RE.match(entry.name):
                errors.append(
                    f"tests/fixtures: expected gMMM-<slug>/ or registered fixture, got {entry.name}/"
                )

    qa = ROOT / "qa"
    if qa.exists():
        for entry in qa.iterdir():
            if entry.is_dir():
                errors.append(f"qa: subdirectories are not allowed, got {entry.name}/")
            elif not QA_NAME_RE.match(entry.name):
                errors.append(
                    f"qa: expected gMMM-<slug>.json or README.md, got {entry.name}"
                )

    return errors


def _load_tool(name: str, filename: str):
    import importlib.util

    spec = importlib.util.spec_from_file_location(name, str(ROOT / "tools" / filename))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def main() -> int:
    print("[1/6] layout")
    errors = _layout_errors()
    if errors:
        for error in errors:
            print(f"layout: FAIL {error}", file=sys.stderr)
        return 1
    print("layout: OK")

    print("[2/6] tool contracts")
    result = subprocess.run(
        [sys.executable, str(ROOT / "tools" / "gen-tool-specs.py"), "--check"],
        cwd=ROOT,
    )
    if result.returncode != 0:
        return result.returncode

    print("[3/6] team scopes")
    result = subprocess.run(
        [sys.executable, str(ROOT / "tools" / "check-team-scopes.py")],
        cwd=ROOT,
    )
    if result.returncode != 0:
        return result.returncode

    print("[4/6] playbooks")
    # The compiled table must match the Markdown sources: a stale table means the
    # model reads a procedure the author already replaced.
    module = _load_tool("gen_playbooks", "gen-playbooks.py")
    rendered = module.render()
    target = ROOT / "playbook" / "playbook_builtin.cpp"
    if not target.exists():
        print("playbooks: FAIL playbook/playbook_builtin.cpp is missing", file=sys.stderr)
        return 1
    if target.read_text(encoding="utf-8") != rendered:
        print(
            "playbooks: FAIL playbook_builtin.cpp is stale; run python tools/gen-playbooks.py",
            file=sys.stderr,
        )
        return 1
    count = len(list((ROOT / "playbooks").glob("*.md")))
    print(f"playbooks: OK ({count} builtin)")

    print("[5/6] bundled skills")
    # Same contract for shipped packs: the archive in the binary must be exactly
    # what `skills/<pack>/**` says, or a first run installs yesterday's docs.
    module = _load_tool("gen_bundled_skills", "gen-bundled-skills.py")
    entries = module.collect()
    rendered = module.render()
    target = ROOT / "skill" / "skill_bundled.cpp"
    if not target.exists():
        print("bundled skills: FAIL skill/skill_bundled.cpp is missing", file=sys.stderr)
        return 1
    if target.read_text(encoding="utf-8") != rendered:
        print(
            "bundled skills: FAIL skill/skill_bundled.cpp is stale; run python tools/gen-bundled-skills.py",
            file=sys.stderr,
        )
        return 1
    if not entries:
        # Shipping no pack is legal (this tree ships none), but then the archive
        # must really be empty rather than carry a forgotten copy: the size line
        # generated from an empty stream is what gets compared above.
        print("bundled skills: OK (no shipped packs; skills/ is empty)")
    else:
        packs = sorted({entry[0] for entry in entries})
        print(f"bundled skills: OK ({len(entries)} files, packs={','.join(packs)})")

    print("[6/6] python syntax")
    files = sorted((ROOT / "tools").glob("*.py")) + sorted((ROOT / "tests").glob("*.py"))
    for path in files:
        try:
            py_compile.compile(str(path), doraise=True)
        except py_compile.PyCompileError as exc:
            print(f"python syntax: FAIL {path.relative_to(ROOT)}: {exc}", file=sys.stderr)
            return 1
    print(f"python syntax: OK ({len(files)} files)")
    print("checks: OK")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
