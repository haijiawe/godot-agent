"""G12 compact create contract test.

Checks the external wire shape added in G12:
  {op:"create", type:"MeshInstance3D", parent:"/root/Main",
   count:3, name_prefix:"Node_"}
It must expand to Node_1..Node_3 as one undo action, reject malformed
count/name_prefix combinations, and survive UTF-8 split across TCP reads.
"""
from __future__ import annotations

import argparse
import json
import shutil
import socket
import sys
import tempfile
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "benchmarks"))
from g11_v2 import DEFAULT_EXE, DEFAULT_FIXTURE, V2Engine  # noqa: E402

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
args = parser.parse_args()

passed = 0
failed = 0


def check(name: str, condition: bool, detail: str = "") -> None:
    global passed, failed
    if condition:
        passed += 1
        print(f"PASS {name}")
    else:
        failed += 1
        print(f"FAIL {name} {detail}")


def error_code(engine: V2Engine, operations: list[dict]) -> str:
    try:
        engine.tool("scene.mutate", {"operations": operations})
    except RuntimeError as exc:
        text = str(exc)
        for code in ("invalid_params", "too_large", "confirmation_required"):
            if f": {code}:" in text:
                return code
        return text
    return "ok"


def names(engine: V2Engine) -> list[str]:
    data = engine.tool("scene.query", {"root": "/root/Main", "depth": 1})["data"]
    return [str(node.get("name", "")) for node in data["nodes"]]


def split_write(sock: socket.socket, payload: dict) -> None:
    raw = (json.dumps(payload, ensure_ascii=False) + "\n").encode("utf-8")
    for index, byte in enumerate(raw):
        sock.sendall(bytes([byte]))
        if index % 3 == 0:
            time.sleep(0.002)


def read_reply(stream) -> dict:
    line = stream.readline()
    if not line:
        raise RuntimeError("external bridge closed the connection")
    return json.loads(line.decode("utf-8"))


root = Path(tempfile.mkdtemp(prefix="g12-compact-test-"))
project = root / "project"
try:
    shutil.copytree(DEFAULT_FIXTURE, project)
    with V2Engine(exe=args.exe, project=project, token="g12") as engine:
        engine.tool("scene.open", {"path": "res://main.tscn"})

        engine.tool("scene.mutate", {"operations": [{
            "op": "create", "parent": "/root/Main", "type": "MeshInstance3D",
            "count": 3, "name_prefix": "Node_"}]})
        current = names(engine)
        check("compact creates exact names", all(f"Node_{i}" in current for i in (1, 2, 3)), str(current))
        check("compact creates only requested count", len([n for n in current if n.startswith("Node_")]) == 3, str(current))
        engine.tool("editor.undo", {"mode": "undo", "steps": 1})
        check("compact undo removes all", not any(n.startswith("Node_") for n in names(engine)))
        engine.tool("editor.undo", {"mode": "redo", "steps": 1})
        check("compact redo restores exact names", all(f"Node_{i}" in names(engine) for i in (1, 2, 3)))
        engine.tool("editor.undo", {"mode": "undo", "steps": 1})

        engine.tool("scene.mutate", {"operations": [
            {"op": "create", "parent": "/root/Main", "type": "MeshInstance3D", "count": 2, "name_prefix": "A_"},
            {"op": "create", "parent": "/root/Main", "type": "MeshInstance3D", "count": 2, "name_prefix": "B_"},
        ]})
        current = names(engine)
        check("multiple compact operations", all(n in current for n in ("A_1", "A_2", "B_1", "B_2")), str(current))
        engine.tool("editor.undo", {"mode": "undo", "steps": 1})
        check("multiple compact operations one undo", not any(n.startswith(("A_", "B_")) for n in names(engine)))

        base = {"op": "create", "parent": "/root/Main", "type": "MeshInstance3D"}
        check("count 0 rejected", error_code(engine, [dict(base, count=0, name_prefix="X_")]) == "invalid_params")
        check("count 257 rejected", error_code(engine, [dict(base, count=257, name_prefix="X_")]) == "invalid_params")
        check("count float rejected", error_code(engine, [dict(base, count=1.5, name_prefix="X_")]) == "invalid_params")
        check("count with name rejected", error_code(engine, [dict(base, count=2, name="X", name_prefix="X_")]) == "invalid_params")
        check("count without prefix rejected", error_code(engine, [dict(base, count=2)]) == "invalid_params")
        check("non-create count rejected", error_code(engine, [{"op": "delete", "path": "/root/Main/Anchor", "count": 2}]) == "invalid_params")
        check("expanded batch over limit", error_code(engine, [
            dict(base, count=256, name_prefix="Limit_"),
            {"op": "create", "parent": "/root/Main", "type": "MeshInstance3D", "name": "Extra"},
        ]) == "too_large")
        check("limit rejection mutates nothing", not any(n.startswith("Limit_") for n in names(engine)))

        stats = engine.external_stats()
        check("stats listening", stats.get("listening") is True)
        check("stats parse clean", stats.get("parse_errors") == 0, str(stats))
        check("stats saw traffic", stats.get("requests", 0) > 0 and stats.get("bytes_out", 0) > 0, str(stats))

        # Release the normal client; the bridge serves one client at a time.
        engine.stream.close()
        engine.stream = None
        engine.sock.close()
        engine.sock = None
        time.sleep(0.5)
        sock = socket.create_connection(("127.0.0.1", engine.port), timeout=5)
        sock.settimeout(30)
        stream = sock.makefile("rwb")
        try:
            split_write(sock, {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"token": "g12"}})
            init = read_reply(stream)
            check("split initialize", "error" not in init, str(init))
            split_write(sock, {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {
                "name": "scene.mutate",
                "arguments": {"operations": [{
                    "op": "create", "parent": "/root/Main", "type": "MeshInstance3D",
                    "count": 2, "name_prefix": "中文_"}]},
            }})
            created = read_reply(stream)
            check("split utf8 create", bool(created.get("result", {}).get("structuredContent", {}).get("ok")), str(created))
            split_write(sock, {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {
                "name": "scene.query", "arguments": {"root": "/root/Main", "depth": 1},
            }})
            queried = read_reply(stream)
            current = [str(node.get("name", "")) for node in queried["result"]["structuredContent"]["data"]["nodes"]]
            check("split utf8 exact names", "中文_1" in current and "中文_2" in current, str(current))
        finally:
            stream.close()
            sock.close()
finally:
    shutil.rmtree(root, ignore_errors=True)

print(f"G12_COMPACT={'PASS' if failed == 0 else 'FAIL'} PASS={passed} FAIL={failed}")
sys.exit(1 if failed else 0)
