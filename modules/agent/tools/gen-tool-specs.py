#!/usr/bin/env python3
"""Generate engine/modules/agent/register_tools.cpp from specs/tools/*.toml.

The generated file is the only place where product ToolDef metadata is written.
`--check` is the CI/pre-commit gate: it fails when the checked-in file drifts
from specs, or when specs name a capability that C++ does not implement.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

import tomllib
from _gen_header import license_header

ROOT = Path(__file__).resolve().parents[1]
SPECS_DIR = ROOT / "specs"
TOOLS_DIR = SPECS_DIR / "tools"
OUTPUT = ROOT / "register_tools.cpp"
CAPABILITY_CPP = ROOT / "core" / "capability.cpp"
FACTS_OUTPUT = ROOT / "docs" / "FACTS.md"
CORE_OUTPUT = ROOT / "llm" / "core_tools.inc"

PROBE_NAME_RE = re.compile(r"^(?:g\d+[a-z]?_[a-z0-9_]+|c6_game|harness|real_model_e2e)\.py$")
NUMBERED_DOC_RE = re.compile(r"^\d{2,3}-[a-z0-9-]+\.md$")

TYPE_TO_CPP = {
    "string": "STRING",
    "bool": "BOOL",
    "int": "INT",
    "float": "FLOAT",
    "array": "ARRAY",
    "array_string": "ARRAY_STRING",
    "object": "OBJECT",
    "any": "ANY",
}

TOOL_KEYS = {
    "name",
    "summary",
    "capability",
    "requires",
    "tier",
    "thread",
    "undo",
    "dry_run",
    "requires_confirmation",
    "async",
    "editor_only",
    "parallel_safe",
    "header",
    "impl",
    "params",
    "core",
}
PARAM_KEYS = {"name", "type", "required", "default", "min", "max", "description", "enum"}


class SpecError(RuntimeError):
    pass


def load_toml(path: Path) -> dict:
    try:
        with path.open("rb") as fh:
            return tomllib.load(fh)
    except OSError as exc:
        raise SpecError(f"cannot read {path.relative_to(ROOT)}: {exc}") from exc
    except tomllib.TOMLDecodeError as exc:
        raise SpecError(f"invalid TOML in {path.relative_to(ROOT)}: {exc}") from exc


def require_keys(obj: dict, allowed: set[str], where: str) -> None:
    unknown = sorted(set(obj) - allowed)
    if unknown:
        raise SpecError(f"{where}: unknown key(s): {', '.join(unknown)}")


def cxx_string(value: str) -> str:
    # ASCII-only output keeps generated C++ independent of source encoding.
    return json.dumps(value, ensure_ascii=True)


def load_capabilities() -> list[str]:
    data = load_toml(SPECS_DIR / "capabilities.toml")
    if data.get("schema") != 1:
        raise SpecError("specs/capabilities.toml: schema must be 1")
    caps = data.get("capability")
    if not isinstance(caps, list) or not caps:
        raise SpecError("specs/capabilities.toml: [[capability]] is required")
    names: list[str] = []
    for index, cap in enumerate(caps):
        where = f"specs/capabilities.toml: capability[{index}]"
        if not isinstance(cap, dict):
            raise SpecError(f"{where}: must be a table")
        require_keys(cap, {"name", "summary"}, where)
        name = cap.get("name")
        if not isinstance(name, str) or not re.fullmatch(r"[a-z]+\.[a-z]+", name):
            raise SpecError(f"{where}: invalid capability name {name!r}")
        if name in names:
            raise SpecError(f"{where}: duplicate capability {name}")
        if not isinstance(cap.get("summary"), str) or not cap["summary"].strip():
            raise SpecError(f"{where}: summary must be non-empty")
        names.append(name)

    source = CAPABILITY_CPP.read_text(encoding="utf-8")
    table = re.search(r"CAPABILITIES\[\]\s*=\s*\{(.*?)\};", source, re.S)
    if table:
        cpp_names = set(re.findall(r'"([a-z]+\.[a-z]+)"', table.group(1)))
    else:
        match = re.search(r"bool CapabilitySet::has_name_static\(.*?\n}", source, re.S)
        if not match:
            raise SpecError("core/capability.cpp: cannot find capability name table or has_name_static()")
        cpp_names = set(re.findall(r'"([a-z]+\.[a-z]+)"', match.group(0)))
    spec_names = set(names)
    if cpp_names != spec_names:
        missing = sorted(cpp_names - spec_names)
        extra = sorted(spec_names - cpp_names)
        raise SpecError("capability drift: C++ only=" + repr(missing) + " specs only=" + repr(extra))
    return names


def validate_param(tool_name: str, index: int, param: object) -> dict:
    where = f"{tool_name}: params[{index}]"
    if not isinstance(param, dict):
        raise SpecError(f"{where}: must be a table")
    require_keys(param, PARAM_KEYS, where)
    name = param.get("name")
    if not isinstance(name, str) or not re.fullmatch(r"[a-z][a-z0-9_]*", name):
        raise SpecError(f"{where}: invalid param name {name!r}")
    ptype = param.get("type")
    if ptype not in TYPE_TO_CPP:
        raise SpecError(f"{where}: type must be one of {sorted(TYPE_TO_CPP)}")
    required = param.get("required", False)
    if not isinstance(required, bool):
        raise SpecError(f"{where}: required must be bool")
    description = param.get("description")
    if description is not None and (not isinstance(description, str) or not description.strip()):
        raise SpecError(f"{where}: description must be a non-empty string")
    has_default = "default" in param
    if required and has_default:
        raise SpecError(f"{where}: required params cannot have a default")
    if has_default:
        default = param["default"]
        if ptype == "string" and not isinstance(default, str):
            raise SpecError(f"{where}: default must be a string")
        if ptype == "bool" and not isinstance(default, bool):
            raise SpecError(f"{where}: default must be a bool")
        if ptype == "int" and (not isinstance(default, int) or isinstance(default, bool)):
            raise SpecError(f"{where}: default must be an int")
        if ptype == "float" and (not isinstance(default, (int, float)) or isinstance(default, bool)):
            raise SpecError(f"{where}: default must be a number")
        if ptype == "array_string" and (not isinstance(default, list) or not all(isinstance(v, str) for v in default)):
            raise SpecError(f"{where}: default must be an array of strings")
        if ptype == "array" and not isinstance(default, list):
            raise SpecError(f"{where}: default must be an array")
        if ptype == "object" and (not isinstance(default, dict) or default):
            raise SpecError(f"{where}: object defaults must be an empty table")

    has_enum = "enum" in param
    if has_enum:
        if ptype != "string":
            raise SpecError(f"{where}: enum only applies to string")
        values = param["enum"]
        if not isinstance(values, list) or not values:
            raise SpecError(f"{where}: enum must be a non-empty array")
        if not all(isinstance(v, str) and v for v in values):
            raise SpecError(f"{where}: enum values must be non-empty strings")
        if len(set(values)) != len(values):
            raise SpecError(f"{where}: duplicate enum value")
        if has_default and param["default"] not in values:
            raise SpecError(f"{where}: default is not in enum")

    has_min = "min" in param
    has_max = "max" in param
    if has_min != has_max:
        raise SpecError(f"{where}: min and max must be provided together")
    if has_min:
        if ptype != "int":
            raise SpecError(f"{where}: min/max only apply to int")
        pmin, pmax = param["min"], param["max"]
        if not isinstance(pmin, int) or not isinstance(pmax, int) or isinstance(pmin, bool) or isinstance(pmax, bool):
            raise SpecError(f"{where}: min/max must be ints")
        if pmin > pmax:
            raise SpecError(f"{where}: min > max")
        if has_default and not (pmin <= param["default"] <= pmax):
            raise SpecError(f"{where}: default is outside min/max")
    return param


def validate_tool(raw: object, capabilities: set[str]) -> dict:
    if not isinstance(raw, dict):
        raise SpecError("specs/tools/*.toml: each [[tool]] must be a table")
    name = raw.get("name")
    where = f"tool {name!r}" if isinstance(name, str) else "tool"
    require_keys(raw, TOOL_KEYS, where)
    if not isinstance(name, str) or not re.fullmatch(r"[a-z][a-z0-9_]*\.[a-z][a-z0-9_]*", name):
        raise SpecError(f"{where}: invalid tool name")
    summary = raw.get("summary")
    if not isinstance(summary, str) or not summary.strip():
        raise SpecError(f"{where}: summary must be non-empty")
    capability = raw.get("capability")
    if capability not in capabilities:
        raise SpecError(f"{where}: unknown capability {capability!r}")
    requires = raw.get("requires", [])
    if not isinstance(requires, list) or not all(isinstance(v, str) for v in requires):
        raise SpecError(f"{where}: requires must be an array of strings")
    if len(set(requires)) != len(requires):
        raise SpecError(f"{where}: duplicate requires")
    for req in requires:
        if req not in capabilities:
            raise SpecError(f"{where}: unknown required capability {req!r}")
        if req == capability:
            raise SpecError(f"{where}: capability cannot require itself")
    tier = raw.get("tier")
    if tier not in {"T1", "T2", "T3"}:
        raise SpecError(f"{where}: tier must be T1/T2/T3")
    thread = raw.get("thread", "main")
    if thread not in {"main", "worker"}:
        raise SpecError(f"{where}: thread must be 'main' or 'worker'")
    for key in ("undo", "dry_run", "requires_confirmation", "async", "editor_only", "parallel_safe", "core"):
        if not isinstance(raw.get(key, False), bool):
            raise SpecError(f"{where}: {key} must be bool")
    header = raw.get("header")
    if not isinstance(header, str) or not header.endswith(".h"):
        raise SpecError(f"{where}: header must be a .h path")
    impl = raw.get("impl")
    if not isinstance(impl, str) or not re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", impl):
        raise SpecError(f"{where}: impl must be a C++ identifier")

    params = raw.get("params", [])
    if not isinstance(params, list):
        raise SpecError(f"{where}: params must be an array")
    seen: set[str] = set()
    clean_params: list[dict] = []
    for index, param in enumerate(params):
        checked = validate_param(name, index, param)
        if checked["name"] in seen:
            raise SpecError(f"{where}: duplicate param {checked['name']}")
        seen.add(checked["name"])
        clean_params.append(checked)

    return {
        "name": name,
        "summary": summary,
        "capability": capability,
        "requires": requires,
        "tier": tier,
        "thread": thread,
        "undo": raw.get("undo", False),
        "dry_run": raw.get("dry_run", False),
        "requires_confirmation": raw.get("requires_confirmation", False),
        "async": raw.get("async", False),
        "editor_only": raw.get("editor_only", False),
        "parallel_safe": raw.get("parallel_safe", False),
        "header": header,
        "impl": impl,
        "params": clean_params,
        "core": raw.get("core", False),
    }


def load_tools(capabilities: set[str]) -> list[dict]:
    paths = sorted(TOOLS_DIR.glob("*.toml"))
    if not paths:
        raise SpecError("specs/tools/*.toml: no tool specs found")
    tools: list[dict] = []
    for path in paths:
        data = load_toml(path)
        if data.get("schema") != 1:
            raise SpecError(f"{path.relative_to(ROOT)}: schema must be 1")
        raw_tools = data.get("tool")
        if not isinstance(raw_tools, list) or not raw_tools:
            raise SpecError(f"{path.relative_to(ROOT)}: [[tool]] is required")
        for raw in raw_tools:
            tool = validate_tool(raw, capabilities)
            if any(existing["name"] == tool["name"] for existing in tools):
                raise SpecError(f"duplicate tool {tool['name']} across specs")
            tools.append(tool)
    return tools


def default_expr(ptype: str, value: object) -> str:
    if ptype == "string":
        return cxx_string(value)
    if ptype == "bool":
        return "true" if value else "false"
    if ptype == "int":
        return str(value)
    if ptype == "float":
        return f"{float(value)}f"
    if ptype == "array_string":
        # ToolDef only ever needs the empty-array default today.
        if value:
            raise SpecError("array_string defaults must be empty in generated ToolDef")
        return "Array()"
    if ptype == "array":
        if value:
            raise SpecError("array defaults must be empty in generated ToolDef")
        return "Array()"
    if ptype == "object":
        if value:
            raise SpecError("object defaults must be empty in generated ToolDef")
        return "Dictionary()"
    raise AssertionError(ptype)


def emit_param(param: dict) -> str:
    ptype = TYPE_TO_CPP[param["type"]]
    required = "true" if param.get("required", False) else "false"
    expr = f"ParamSpec({cxx_string(param['name'])}, ParamType::{ptype}, {required})"
    if "default" in param:
        expr += f".with_default({default_expr(param['type'], param['default'])})"
    if "min" in param:
        expr += f".with_range({param['min']}, {param['max']})"
    if param.get("description"):
        expr += f".with_description({cxx_string(param['description'])})"
    if "enum" in param:
        values = ", ".join(cxx_string(v) for v in param["enum"])
        expr += f".with_enum({{ {values} }})"
    return expr


def emit(tools: list[dict]) -> str:
    headers = sorted({tool["header"] for tool in tools})
    engine_prefixes = ("core/", "drivers/", "editor/", "main/", "scene/", "servers/", "tests/")
    local_headers = [h for h in headers if not h.startswith(engine_prefixes)]
    engine_headers = [h for h in headers if h.startswith(engine_prefixes)]
    lines: list[str] = [
        "// Generated by tools/gen-tool-specs.py from specs/tools/*.toml.",
        "// Do not edit by hand; run `python tools/gen-tool-specs.py`.",
        '#include "register_tools.h"',
        "",
    ]
    lines.extend(f'#include "{header}"' for header in local_headers)
    if engine_headers:
        lines.append("")
        lines.extend(f'#include "{header}"' for header in engine_headers)
    lines.extend([
        "",
        "// clang-format off",
        "namespace agent {",
        "",
        "void register_g0_tools(ToolRegistry &r_registry) {",
    ])
    for tool in tools:
        lines.append("\t{")
        lines.append("\t\tToolDef def;")
        lines.append(f"\t\tdef.name = {cxx_string(tool['name'])};")
        lines.append(f"\t\tdef.summary = {cxx_string(tool['summary'])};")
        lines.append(f"\t\tdef.capability = {cxx_string(tool['capability'])};")
        if tool["requires"]:
            requires = ", ".join(cxx_string(v) for v in tool["requires"])
            lines.append(f"\t\tdef.requires = {{ {requires} }};")
        lines.append(f"\t\tdef.tier = {cxx_string(tool['tier'])};")
        if tool["parallel_safe"]:
            lines.append("\t\tdef.parallel_safe = true;")
        for key in ("undo", "dry_run", "requires_confirmation", "async", "editor_only"):
            if tool[key]:
                lines.append(f"\t\tdef.{key} = true;")
        lines.append(f"\t\tdef.thread = {cxx_string(tool['thread'])};")
        if tool["params"]:
            lines.append("\t\tdef.params = {")
            for param in tool["params"]:
                lines.append(f"\t\t\t{emit_param(param)},")
            lines.append("\t\t};")
        lines.append(f"\t\tdef.fn = {tool['impl']};")
        lines.append("\t\tr_registry.add(def);")
        lines.append("\t}")
    lines.extend(["}", "", "} // namespace agent", "// clang-format on", ""])
    return license_header("register_tools.cpp") + "\n" + "\n".join(lines)


def emit_core_inc(tools: list[dict]) -> str:
    """Resident tool allowlist for the model request surface (B1).

    Core tools are always sent to the provider; every other tool is only added
    after `tool_search` returns it. The list lives in specs (`core = true`) so
    the C++ side has no hand-maintained copy.
    """
    names = sorted(tool["name"] for tool in tools if tool["core"])
    if not names:
        raise SpecError("specs/tools/*.toml: at least one tool must set core = true")
    lines: list[str] = [
        "// Generated by tools/gen-tool-specs.py from specs/tools/*.toml (`core = true`).",
        "// Do not edit by hand; run `python tools/gen-tool-specs.py`.",
        "static const char *const kCoreToolNames[] = {",
    ]
    lines.extend(f'\t"{name}",' for name in names)
    lines.extend(["\tnullptr", "};", ""])
    return license_header("core_tools.inc") + "\n" + "\n".join(lines)


def collect_facts(tools: list[dict], capabilities: list[str]) -> dict:
    """Numbers that docs quote by value; FACTS.md is their single source.

    check.py recomputes the same values independently and fails on drift, so a
    new tool/probe/doc that is not reflected in FACTS.md stops the build.
    """
    tiers = {"T1": 0, "T2": 0, "T3": 0}
    for tool in tools:
        tiers[tool["tier"]] += 1
    tests_dir = ROOT / "tests"
    tools_dir = ROOT / "tools"
    tests_py = sorted(p.name for p in tests_dir.glob("*.py"))
    probes = [name for name in tests_py if PROBE_NAME_RE.match(name) and name != "harness.py"]
    python_files = len(tests_py) + len(list(tools_dir.glob("*.py")))
    playbooks = len(list((ROOT / "playbooks").glob("*.md")))
    role_skills = len(list((ROOT / "skills").glob("role-*/SKILL.md")))
    bundled_skill_files = len(list((ROOT / "skills").glob("*/*.md")))
    numbered_docs = len([p for p in (ROOT / "docs").glob("*.md") if NUMBERED_DOC_RE.match(p.name)])
    return {
        "tools": len(tools),
        "core_tools": len([tool for tool in tools if tool["core"]]),
        "capabilities": len(capabilities),
        "tiers": tiers,
        "python_files": python_files,
        "probes": len(probes),
        "playbooks": playbooks,
        "role_skills": role_skills,
        "bundled_skill_files": bundled_skill_files,
        "numbered_docs": numbered_docs,
    }


def emit_facts(tools: list[dict], capabilities: list[str]) -> str:
    facts = collect_facts(tools, capabilities)
    rows = [
        ("Product tools (specs/tools/*.toml)", facts["tools"]),
        ("Core tools (core = true, llm/core_tools.inc)", facts["core_tools"]),
        ("Capability bits (specs/capabilities.toml)", facts["capabilities"]),
        ("T1 / T2 / T3 tools", f"{facts['tiers']['T1']} / {facts['tiers']['T2']} / {facts['tiers']['T3']}"),
        ("Python files (tools/ + tests/)", facts["python_files"]),
        ("Probe scripts (tests/)", facts["probes"]),
        ("Builtin playbooks (playbooks/*.md)", facts["playbooks"]),
        ("Role skill packs (skills/role-*/SKILL.md)", facts["role_skills"]),
        ("Bundled skill files (skills/*/*.md)", facts["bundled_skill_files"]),
        ("Numbered docs (docs/NNN-*.md)", facts["numbered_docs"]),
    ]
    lines: list[str] = [
        "<!-- Generated by tools/gen-tool-specs.py from specs/tools/*.toml, specs/capabilities.toml and the tree. -->",
        "<!-- Do not edit by hand; run `python tools/gen-tool-specs.py`. check.py fails when this file drifts. -->",
        "",
        "# Agent facts",
        "",
        "Single source for counts quoted in AGENTS.md, plans and reviews. When prose and this",
        "table disagree, this table wins; regenerate instead of editing numbers by hand.",
        "",
        "| Fact | Value |",
        "| --- | ---: |",
    ]
    lines.extend(f"| {label} | {value} |" for label, value in rows)
    lines.extend([
        "",
        "```json agent-facts",
        json.dumps(facts, indent=2, sort_keys=True),
        "```",
        "",
    ])
    return "\n".join(lines)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="fail if generated file is stale")
    args = parser.parse_args(argv)
    try:
        capabilities = load_capabilities()
        tools = load_tools(set(capabilities))
        text = emit(tools)
        facts_text = emit_facts(tools, capabilities)
        core_text = emit_core_inc(tools)
    except SpecError as exc:
        print(f"tool-contracts: ERROR: {exc}", file=sys.stderr)
        return 1

    if args.check:
        try:
            current = OUTPUT.read_text(encoding="utf-8")
        except OSError as exc:
            print(f"tool-contracts: ERROR: cannot read {OUTPUT.relative_to(ROOT)}: {exc}", file=sys.stderr)
            return 1
        if current != text:
            print(
                f"tool-contracts: STALE: {OUTPUT.relative_to(ROOT)} does not match specs; "
                "run `python tools/gen-tool-specs.py`",
                file=sys.stderr,
            )
            return 1
        try:
            current_facts = FACTS_OUTPUT.read_text(encoding="utf-8")
        except OSError as exc:
            print(f"tool-contracts: ERROR: cannot read {FACTS_OUTPUT.relative_to(ROOT)}: {exc}", file=sys.stderr)
            return 1
        if current_facts != facts_text:
            print(
                f"tool-contracts: STALE: {FACTS_OUTPUT.relative_to(ROOT)} does not match the tree; "
                "run `python tools/gen-tool-specs.py`",
                file=sys.stderr,
            )
            return 1
        try:
            current_core = CORE_OUTPUT.read_text(encoding="utf-8")
        except OSError as exc:
            print(f"tool-contracts: ERROR: cannot read {CORE_OUTPUT.relative_to(ROOT)}: {exc}", file=sys.stderr)
            return 1
        if current_core != core_text:
            print(
                f"tool-contracts: STALE: {CORE_OUTPUT.relative_to(ROOT)} does not match specs core = true; "
                "run `python tools/gen-tool-specs.py`",
                file=sys.stderr,
            )
            return 1
        print(f"tool-contracts: OK ({len(tools)} tools, {len(capabilities)} capabilities)")
        return 0

    OUTPUT.write_text(text, encoding="utf-8", newline="\n")
    FACTS_OUTPUT.write_text(facts_text, encoding="utf-8", newline="\n")
    CORE_OUTPUT.write_text(core_text, encoding="utf-8", newline="\n")
    print(f"tool-contracts: wrote {OUTPUT.relative_to(ROOT)} ({len(tools)} tools)")
    print(f"tool-contracts: wrote {FACTS_OUTPUT.relative_to(ROOT)}")
    print(f"tool-contracts: wrote {CORE_OUTPUT.relative_to(ROOT)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
