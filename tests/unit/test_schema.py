"""schema 生成器：默认值字面量、整数边界、重复名拒绝、生成物字段。"""

from __future__ import annotations

import contextlib
import importlib.util
import io
import json
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]


def _load(name: str, path: Path):
    spec = importlib.util.spec_from_file_location(name, path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"无法加载 {path}")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


gs = _load("unit_gen_schema", REPO / "tools" / "gen-schema.py")


def _quiet(fn, *args):
    """调 die() 会打印并 SystemExit；测试里把输出吞掉，只保留退出行为。"""
    out = io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
        return fn(*args)


def _tool(name: str = "demo.echo", **over):
    tool = {
        "name": name,
        "summary": "demo",
        "capability": "scene.read",
        "tier": "T1",
        "errors": ["invalid_params"],
        "params": [],
        "returns": [{"fields": ["ok"]}],
        "_source": "demo.toml",
        "_file_ns": name.split(".")[0],
    }
    tool.update(over)
    return tool


def test_default_literal_preserves_type() -> None:
    assert gs.default_json_literal(True, "x") == "true"
    assert gs.default_json_literal(2, "x") == "2"
    assert gs.default_json_literal(2.5, "x") == "2.5"
    assert gs.default_json_literal("2", "x") == '"2"'
    assert gs.default_json_literal([1, "a"], "x") == '[1,"a"]'


def test_as_int_rejects_bool_and_fraction() -> None:
    assert gs.as_int(2, "x") == 2
    assert gs.as_int(2.0, "x") == 2
    for bad in (True, False, 2.5, "2"):
        try:
            _quiet(gs.as_int, bad, "x")
        except SystemExit:
            continue
        raise AssertionError(f"as_int 应拒绝 {bad!r}")


def test_duplicate_tool_name_is_rejected() -> None:
    try:
        _quiet(gs.validate, [_tool(), _tool()])
    except SystemExit:
        return
    raise AssertionError("重复工具名必须失败")


def test_undo_requires_dry_run() -> None:
    try:
        _quiet(gs.validate, [_tool(undo=True, dry_run=False)])
    except SystemExit:
        return
    raise AssertionError("undo=true 但 dry_run=false 必须失败")


def test_render_json_keeps_number_types_and_fields() -> None:
    tool = _tool(params=[{
        "name": "count", "type": "int", "required": False,
        "description": "次数", "default": 2, "min": 1, "max": 5,
    }, {
        "name": "ratio", "type": "float", "required": False,
        "description": "比例", "min": 0, "max": 1,
    }])
    gs.validate([tool])
    text = gs.render_json(["demo.toml"], [tool], "2026-01-01T00:00:00Z")
    doc = json.loads(text)
    assert doc["count"] == 1
    assert doc["tools"][0]["name"] == "demo.echo"
    assert doc["tools"][0]["returns"]["fields"] == ["ok"]
    params = {p["name"]: p for p in doc["tools"][0]["params"]}
    assert params["count"]["type"] == "int"
    assert params["count"]["min"] == 1
    assert params["count"]["max"] == 5
    assert params["ratio"]["type"] == "float"
    # 原始 JSON 文本里 2 不能写成 2.0：类型漂移是真实发生过的回归
    assert '"default": 2' in text
    assert '"default": 2.0' not in text
