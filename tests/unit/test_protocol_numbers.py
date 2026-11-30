"""协议帧与 JSON 数字归一：不碰 socket，只测编解码的形状。"""

from __future__ import annotations

import importlib.util
import json
import struct
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]


def _load(name: str, path: Path):
    spec = importlib.util.spec_from_file_location(name, path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"无法加载 {path}")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


ws = _load("unit_ws_client", REPO / "tests" / "integration" / "ws_client.py")


def test_short_text_frame_header() -> None:
    frame = ws.encode_frame(ws.OP_TEXT, b"hi", mask=False)
    assert frame == b"\x81\x02hi"


def test_126_length_boundary() -> None:
    payload = b"x" * 126
    frame = ws.encode_frame(ws.OP_TEXT, payload, mask=False)
    assert frame[:4] == b"\x81\x7e\x00\x7e"
    assert frame[4:] == payload


def test_64k_length_boundary() -> None:
    payload = b"y" * 65536
    frame = ws.encode_frame(ws.OP_TEXT, payload, mask=False)
    assert frame[:2] == b"\x81\x7f"
    assert struct.unpack("!Q", frame[2:10])[0] == 65536
    assert frame[10:] == payload


def test_masked_frame_has_mask_bit_and_roundtrips() -> None:
    payload = b"hello-agent"
    frame = ws.encode_frame(ws.OP_BINARY, payload, mask=True)
    assert frame[0] == 0x82
    assert frame[1] & 0x80  # mask bit 必须置上
    n = frame[1] & 0x7F
    assert n == len(payload)
    key = frame[2:6]
    assert ws._apply_mask(frame[6:], key) == payload


def test_jsonrpc_id_normalizes_int_and_float() -> None:
    """42 与 42.0 归到同一个键：类型错误由断言抓，不该伪装成超时。"""
    assert ws.JsonRpcClient.id_key(42) == ws.JsonRpcClient.id_key(42.0)
    assert ws.JsonRpcClient.id_key(42) != ws.JsonRpcClient.id_key("42")
    assert ws.JsonRpcClient.id_key(True) == ("bool", True)
    assert ws.JsonRpcClient.id_key(42) != ws.JsonRpcClient.id_key(True)


def test_envelope_keeps_id_as_integer_text() -> None:
    client = ws.JsonRpcClient.__new__(ws.JsonRpcClient)
    frame = client._frame("tools.call", {"name": "scene.tree.get"}, 100)
    text = json.dumps(frame, ensure_ascii=False, separators=(",", ":"))
    assert '"id":100' in text
    assert '"id":100.0' not in text
    assert frame["params"]["name"] == "scene.tree.get"


def test_frame_omits_params_when_none() -> None:
    client = ws.JsonRpcClient.__new__(ws.JsonRpcClient)
    frame = client._frame("engine.ping", None, 7)
    assert "params" not in frame
    assert frame["jsonrpc"] == "2.0"
    assert frame["id"] == 7
