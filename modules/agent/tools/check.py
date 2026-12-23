#!/usr/bin/env python3
"""Repository checks that do not need a Godot binary.

Runs the directory-layout gate, the tool-contract drift gate, and byte-compiles
every Python entry point. The real-engine suites (tests/g1_smoke.py,
tests/g2_smoke.py, tests/g0_smoke.py) are separate because they need
bin/godot.windows.editor.x86_64.console.exe.
"""

from __future__ import annotations

import json
import os
import py_compile
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

ROOT_DIRS = {
    # C++ UI package tree (shared / widgets / dock / chat / workbench / panels / tools).
    "ui",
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
TEST_NAME_RE = re.compile(r"^(?:g\d+[a-z]?_[a-z0-9_]+|c6_game|harness|real_model_e2e)\.py$")
FIXTURE_NAME_RE = re.compile(r"^(?:g\d+[a-z]?-[a-z0-9-]+|real-model-project)$")
# Support files under tests/ that are not probes and therefore carry no milestone.
TESTS_SUPPORT_FILES = {"run_all.py", "timings.json"}
EVIDENCE_DIR_RE = re.compile(r"^g\d+[a-z]?$")
QA_NAME_RE = re.compile(r"^(?:g\d+-[a-z0-9-]+\.json|README\.md)$")


def _engine_roles() -> list[str]:
    """Job roles the engine actually defines, in declaration order."""
    source = (ROOT / "core" / "team_policy.cpp").read_text(encoding="utf-8")
    return re.findall(r'add_job\("([a-z0-9-]+)"', source)


def _registered_tools() -> set[str]:
    source = (ROOT / "register_tools.cpp").read_text(encoding="utf-8")
    return set(re.findall(r'name = "([a-z0-9_]+\.[a-z0-9_.]+)"', source))


def _tool_name_errors(path: Path, text: str, tools: set[str]) -> list[str]:
    """Backticked identifiers that look like tools must be real tools.

    Tokens whose first segment is not a tool family (`track.add`, `key.insert`)
    are operation names of a tool, not tools themselves: those are skipped.
    """
    errors: list[str] = []
    families = {tool.split(".")[0] for tool in tools}
    for token in re.findall(r"`([a-z0-9_]+\.[a-z0-9_.]+)`", text):
        if token.split(".")[0] not in families:
            continue
        if token not in tools:
            errors.append(f"{path.relative_to(ROOT)} names unknown tool `{token}`")
    return errors


def _role_skill_errors() -> list[str]:
    roles = _engine_roles()
    if not roles:
        return ["no add_job() roles found in core/team_policy.cpp"]
    tools = _registered_tools()
    errors: list[str] = []
    for role in roles:
        path = ROOT / "skills" / f"role-{role}" / "SKILL.md"
        if not path.exists():
            errors.append(f"skills/role-{role}/SKILL.md is missing")
            continue
        text = path.read_text(encoding="utf-8")
        if not text.startswith("---\n"):
            errors.append(f"{path.relative_to(ROOT)} has no frontmatter")
            continue
        _, _, rest = text.partition("---\n")
        header, _, body = rest.partition("\n---\n")
        declared = re.findall(r"^roles:\s*(.+)$", header, re.MULTILINE)
        if not declared:
            errors.append(f"{path.relative_to(ROOT)} declares no roles")
        else:
            names = [part.strip() for part in declared[-1].strip("[]").split(",") if part.strip()]
            if names != [role]:
                errors.append(f"{path.relative_to(ROOT)} declares roles {names}, expected exactly ['{role}']")
        if len(body.strip().splitlines()) < 20:
            errors.append(f"{path.relative_to(ROOT)} body is too thin ({len(body.strip().splitlines())} lines)")
        errors.extend(_tool_name_errors(path, body, tools))
        # Deep pages are read on demand (`file=reference/<name>.md`), so they get
        # the same tool gate; a thin page is not worth a load.
        for page in sorted((path.parent / "reference").glob("*.md")):
            page_text = page.read_text(encoding="utf-8")
            if len(page_text.strip().splitlines()) < 20:
                errors.append(f"{page.relative_to(ROOT)} is too thin")
            errors.extend(_tool_name_errors(page, page_text, tools))
    shipped = {entry[0] for entry in _load_tool("gen_bundled_skills", "gen-bundled-skills.py").collect()}
    expected = {f"role-{role}" for role in roles}
    for extra in sorted(name for name in shipped if name.startswith("role-") and name not in expected):
        errors.append(f"shipped pack {extra} matches no engine role")
    return errors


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
        if entry.name in {"INDEX.md", "README.md", "FACTS.md"}:
            # FACTS.md is generated (tools/gen-tool-specs.py) and not a milestone doc.
            continue
        match = DOC_NAME_RE.match(entry.name)
        if not match:
            errors.append(f"docs: expected NNN-<slug>.md, got {entry.name}")
            continue
        number = int(match.group(1))
        if number in seen_doc_numbers:
            errors.append(f"docs: duplicate document number {number:03d}: {seen_doc_numbers[number]} and {entry.name}")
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
                errors.append(f"docs/evidence: expected gMMM/ or gMMM<letter>/, got {entry.name}/")
            elif entry.is_file():
                errors.append(f"docs/evidence: files must live under gMMM/, got {entry.name}")

    tests = ROOT / "tests"
    for entry in tests.iterdir():
        if entry.is_dir():
            if entry.name != "fixtures":
                errors.append(f"tests: unregistered directory {entry.name}/")
        elif entry.name == "README.md":
            continue
        elif entry.name in TESTS_SUPPORT_FILES:
            # The aggregate runner and the recorded timings are shared support
            # files, not probes: they do not carry a gMMM milestone number.
            continue
        elif entry.suffix in {".cpp", ".h", ".hpp"}:
            continue
        elif entry.suffix == ".py":
            if not TEST_NAME_RE.match(entry.name):
                errors.append(f"tests: expected gMMM_<slug>.py or registered entry, got {entry.name}")
        else:
            errors.append(f"tests: unexpected file {entry.name}")

    fixtures = tests / "fixtures"
    if fixtures.exists():
        for entry in fixtures.iterdir():
            if not entry.is_dir():
                errors.append(f"tests/fixtures: expected directories, got {entry.name}")
            elif not FIXTURE_NAME_RE.match(entry.name):
                errors.append(f"tests/fixtures: expected gMMM-<slug>/ or registered fixture, got {entry.name}/")

    qa = ROOT / "qa"
    if qa.exists():
        for entry in qa.iterdir():
            if entry.is_dir():
                errors.append(f"qa: subdirectories are not allowed, got {entry.name}/")
            elif not QA_NAME_RE.match(entry.name):
                errors.append(f"qa: expected gMMM-<slug>.json or README.md, got {entry.name}")

    errors.extend(_doc_link_errors())
    return errors


def _facts_errors() -> list[str]:
    """docs/FACTS.md is generated; recompute every fact here and report drift."""
    path = ROOT / "docs" / "FACTS.md"
    if not path.exists():
        return ["docs/FACTS.md is missing; run python tools/gen-tool-specs.py"]
    text = path.read_text(encoding="utf-8")
    match = re.search(r"```json agent-facts\n(.*?)\n```", text, re.S)
    if not match:
        return ["docs/FACTS.md has no ```json agent-facts block"]
    try:
        facts = json.loads(match.group(1))
    except json.JSONDecodeError as exc:
        return [f"docs/FACTS.md agent-facts block is not valid JSON: {exc}"]

    register_text = (ROOT / "register_tools.cpp").read_text(encoding="utf-8")
    tiers = {"T1": 0, "T2": 0, "T3": 0}
    for tier in re.findall(r'def\.tier = "(T[123])";', register_text):
        tiers[tier] += 1
    caps = re.findall(
        r'^name\s*=\s*"([a-z]+\.[a-z]+)"', (ROOT / "specs" / "capabilities.toml").read_text(encoding="utf-8"), re.M
    )
    tests_py = sorted((ROOT / "tests").glob("*.py"))
    probes = [p for p in tests_py if TEST_NAME_RE.match(p.name) and p.name != "harness.py"]
    expected = {
        "tools": len(_registered_tools()),
        "core_tools": len(
            re.findall(
                r'^\t"([a-z0-9_]+\.[a-z0-9_]+)",$', (ROOT / "llm" / "core_tools.inc").read_text(encoding="utf-8"), re.M
            )
        )
        if (ROOT / "llm" / "core_tools.inc").exists()
        else 0,
        "capabilities": len(caps),
        "tiers": tiers,
        "python_files": len(list((ROOT / "tools").glob("*.py"))) + len(tests_py),
        "probes": len(probes),
        "playbooks": len(list((ROOT / "playbooks").glob("*.md"))),
        "role_skills": len(list((ROOT / "skills").glob("role-*/SKILL.md"))),
        "bundled_skill_files": len(list((ROOT / "skills").glob("*/*.md"))),
        "numbered_docs": len([p for p in (ROOT / "docs").glob("*.md") if DOC_NAME_RE.match(p.name)]),
    }
    errors = []
    for key, value in expected.items():
        if facts.get(key) != value:
            errors.append(f"docs/FACTS.md {key}={facts.get(key)!r}, tree has {value!r}")
    for extra in sorted(set(facts) - set(expected)):
        errors.append(f"docs/FACTS.md has unknown fact {extra!r}")
    return errors


def _load_tool(name: str, filename: str):
    import importlib.util

    spec = importlib.util.spec_from_file_location(name, str(ROOT / "tools" / filename))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def _doc_link_errors() -> list[str]:
    """Every relative Markdown link under docs/ must point at a real file."""
    docs = ROOT / "docs"
    pattern = re.compile(r"\]\(([^)#\s]+\.(?:md|png|jpg|jpeg|gif|svg|webp|txt|json|log))\)")
    errors: list[str] = []
    for path in sorted(docs.rglob("*.md")):
        text = path.read_text(encoding="utf-8")
        for match in pattern.finditer(text):
            target = match.group(1)
            if target.startswith(("http://", "https://", "/", "mailto:")) or re.match(r"^[A-Za-z]:", target):
                continue
            if not (path.parent / target).exists():
                line = text[: match.start()].count("\n") + 1
                errors.append(f"docs: {path.relative_to(ROOT)}:{line} links missing file {target}")
    return errors


def _docs_errors() -> tuple[list[str], str]:
    """F4 docs gate: every docs/*.md is numbered and listed in docs/INDEX.md."""
    docs = ROOT / "docs"
    index_path = docs / "INDEX.md"
    if not index_path.exists():
        return ["docs/INDEX.md is missing"], ""
    index_text = index_path.read_text(encoding="utf-8")
    allowed = {"INDEX.md", "README.md", "FACTS.md"}
    errors: list[str] = []
    for path in sorted(docs.glob("*.md")):
        if path.name in allowed:
            continue
        if not re.match(r"^\d{2,3}-[a-z0-9][a-z0-9.-]*\.md$", path.name):
            errors.append(f"{path.name} does not match NNN-slug.md")
        if path.name not in index_text:
            errors.append(f"{path.name} is not referenced from docs/INDEX.md")
    for special in ("FACTS.md",):
        if not (docs / special).exists():
            errors.append(f"docs/{special} is missing")
        elif special not in index_text:
            errors.append(f"docs/{special} is not referenced from docs/INDEX.md")
    # Evidence logs are archived outside the repository (F4): they are
    # historical probe output, not build inputs. The checker validates the
    # in-repo directory if it exists, otherwise reports the external archive.
    evidence = docs / "evidence"
    archive = Path(os.environ.get("AGENT_EVIDENCE_DIR", str(ROOT.parents[2] / "agent-evidence")))
    size = 0
    where = "not found"
    if archive.exists():
        size = sum(p.stat().st_size for p in archive.rglob("*") if p.is_file())
        where = f"external {archive}"
    elif evidence.exists():
        size = sum(p.stat().st_size for p in evidence.rglob("*") if p.is_file())
        where = "in-repo"
    errors.extend(_doc_link_errors())
    return errors, f"{len(list(docs.glob('*.md')))} docs, evidence {size / (1024 * 1024):.1f} MB ({where})"


def main() -> int:
    if "--check-docs" in sys.argv[1:]:
        errors, summary = _docs_errors()
        if errors:
            for error in errors:
                print(f"docs: FAIL {error}", file=sys.stderr)
            return 1
        print(f"docs: OK ({summary})")
        return 0
    print("[1/8] layout")
    errors = _layout_errors()
    if errors:
        for error in errors:
            print(f"layout: FAIL {error}", file=sys.stderr)
        return 1
    print("layout: OK")

    print("[2/8] tool contracts")
    result = subprocess.run(
        [sys.executable, str(ROOT / "tools" / "gen-tool-specs.py"), "--check"],
        cwd=ROOT,
    )
    if result.returncode != 0:
        return result.returncode
    fact_errors = _facts_errors()
    if fact_errors:
        for error in fact_errors:
            print(f"facts: FAIL {error}", file=sys.stderr)
        return 1
    print("facts: OK (docs/FACTS.md matches the tree)")

    print("[3/8] team scopes")
    result = subprocess.run(
        [sys.executable, str(ROOT / "tools" / "check-team-scopes.py")],
        cwd=ROOT,
    )
    if result.returncode != 0:
        return result.returncode

    print("[4/8] playbooks")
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

    print("[5/8] bundled skills")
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

    print("[6/8] role skills")
    # One pack per job role. The pack must declare exactly its own role (otherwise
    # `skill.load role=` hands a member someone else's rulebook), the body must be
    # substantial, and every tool it names must exist in the registry - a role
    # skill that points at a renamed tool is worse than no skill at all.
    problems = _role_skill_errors()
    if problems:
        for problem in problems:
            print(f"role skills: FAIL {problem}", file=sys.stderr)
        return 1
    roles = _engine_roles()
    print(f"role skills: OK ({len(roles)} packs, tools verified)")

    print("[7/8] python syntax")
    files = sorted((ROOT / "tools").glob("*.py")) + sorted((ROOT / "tests").glob("*.py"))
    for path in files:
        try:
            py_compile.compile(str(path), doraise=True)
        except py_compile.PyCompileError as exc:
            print(f"python syntax: FAIL {path.relative_to(ROOT)}: {exc}", file=sys.stderr)
            return 1
    print(f"python syntax: OK ({len(files)} files)")

    print("[8/8] external protocol")
    result = subprocess.run(
        [sys.executable, str(ROOT / "tools" / "gen-external-methods.py"), "--check"],
        cwd=ROOT,
    )
    if result.returncode != 0:
        return result.returncode
    print("checks: OK")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
