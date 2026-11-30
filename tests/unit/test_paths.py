"""路径规则的单测：引擎进程匹配与目录校验器共用的归一逻辑。"""

from __future__ import annotations

import importlib.util
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]


def _load(name: str, path: Path):
    spec = importlib.util.spec_from_file_location(name, path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"无法加载 {path}")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


run_engine = _load("onboarding_run_engine", REPO / "tests" / "integration" / "run_engine.py")
check_layout = _load("onboarding_check_layout", REPO / "tools" / "check-layout.py")


def test_norm_is_case_and_separator_insensitive() -> None:
    assert run_engine._norm("C" + ":\\Repo\\Agent\\\\") == run_engine._norm("c:/repo/agent")
    assert run_engine._norm("/tmp/Agent/") == r"\tmp\agent"
    assert run_engine._norm("") == ""


def test_rel_is_posix_relative_to_repo() -> None:
    assert check_layout.rel(check_layout.ROOT / "docs" / "10-directory-rules.md") == \
        "docs/10-directory-rules.md"
    outside = Path(tempfile.gettempdir()).resolve()
    got = check_layout.rel(outside)
    assert got == outside.as_posix() or got == str(outside)


def test_depth_exemption_only_strips_prefix_once() -> None:
    exempt = ["engine/modules/agenthost"]
    assert check_layout.effective_depth("engine/modules/agenthost", exempt) == 1
    assert check_layout.effective_depth(
        "engine/modules/agenthost/tools/builtin", exempt) == 3
    # 豁免前缀只剥一次；再出现同名字段不能继续白送深度
    assert check_layout.effective_depth(
        "engine/modules/agenthost/x/engine/modules/agenthost", exempt) == 5


def test_parse_list_accepts_bracket_and_bare() -> None:
    assert check_layout.parse_list("[engine, tools]") == ["engine", "tools"]
    assert check_layout.parse_list('["engine", \'tools\']') == ["engine", "tools"]
    assert check_layout.parse_list("[]") == []
    assert check_layout.parse_list("engine") == ["engine"]
    assert check_layout.parse_list("  ") == []


def test_parse_header_requires_colon_form() -> None:
    text = """<!--
dir
purpose: demo
owner: root
layer: 2
depends: [engine, tools]
forbidden: []
-->
"""
    with tempfile.TemporaryDirectory() as td:
        p = Path(td) / "README.md"
        p.write_text(text, encoding="utf-8")
        got = check_layout.parse_header(p)
    assert got is not None
    assert got["purpose"] == "demo"
    assert got["layer"] == 2
    assert got["depends"] == ["engine", "tools"]
    assert got["forbidden"] == []


def test_parse_header_does_not_silently_accept_equals() -> None:
    """历史坑：`path = "..."` 用等号时解析不到字段，校验器会空过。"""
    text = """<!--
dir
purpose = "demo"
owner = "root"
-->
"""
    with tempfile.TemporaryDirectory() as td:
        p = Path(td) / "README.md"
        p.write_text(text, encoding="utf-8")
        got = check_layout.parse_header(p)
    assert got == {}
