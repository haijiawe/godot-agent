"""引擎 ParamSpec → OpenAI function schema 的转换断言。"""

from __future__ import annotations

import importlib.util
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]


def _load(name: str, path: Path):
    spec = importlib.util.spec_from_file_location(name, path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"无法加载 {path}")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


llm = _load("unit_llm_e2e", REPO / "tests" / "integration" / "llm_e2e.py")


def test_float_maps_to_number_not_integer() -> None:
    spec = llm.param_to_schema({"name": "ratio", "type": "float",
                                "min": 0, "max": 1, "description": "比例"})
    assert spec["type"] == "number"
    assert "minimum" not in spec  # float 的边界不能借给 int 的 minimum


def test_handle_is_integer_with_zero_minimum() -> None:
    spec = llm.param_to_schema({"name": "handle", "type": "handle",
                                "description": "节点句柄"})
    assert spec["type"] == "integer"
    assert spec["minimum"] == 0


def test_enum_values_and_default() -> None:
    spec = llm.param_to_schema({"name": "mode", "type": "enum",
                                "values": ["a", "b"], "default": "a",
                                "description": "模式"})
    assert spec["type"] == "string"
    assert spec["enum"] == ["a", "b"]
    assert spec["default"] == "a"


def test_array_gets_empty_items() -> None:
    spec = llm.param_to_schema({"name": "xs", "type": "array",
                                "description": "数组"})
    assert spec["type"] == "array"
    assert spec["items"] == {}


def test_tools_to_oai_keeps_required_and_name_mapping() -> None:
    tools = [{
        "name": "scene.node.set",
        "summary": "改属性",
        "tier": "T1",
        "dry_run": True,
        "params": [
            {"name": "handle", "type": "handle", "required": True, "description": "句柄"},
            {"name": "properties", "type": "object", "required": True, "description": "属性包"},
        ],
    }]
    out = llm.tools_to_oai(tools)
    assert len(out) == 1
    fn = out[0]["function"]
    assert fn["name"] == "scene_node_set"
    assert fn["parameters"]["required"] == ["handle", "properties"]
    assert "dry_run" in fn["description"]
