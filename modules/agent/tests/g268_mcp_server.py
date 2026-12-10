#!/usr/bin/env python3
"""G268 acceptance: MCP stdio bridge forwards tools to the editor bridge."""

from __future__ import annotations

import argparse
import json
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "benchmarks"))
from g11_v2 import DEFAULT_EXE, V2Engine  # noqa: E402

PASSED = 0
FAILED = 0


def check(name: str, condition: bool, detail: object = "") -> None:
    global PASSED, FAILED
    if condition:
        PASSED += 1
        print(f"PASS {name}")
    else:
        FAILED += 1
        print(f"FAIL {name} {detail}")


def rpc(proc: subprocess.Popen[str], request_id: int, method: str, params: dict | None = None) -> dict:
    request = {"jsonrpc": "2.0", "id": request_id, "method": method}
    if params is not None:
        request["params"] = params
    assert proc.stdin is not None
    proc.stdin.write(json.dumps(request, ensure_ascii=False) + "\n")
    proc.stdin.flush()
    assert proc.stdout is not None
    line = proc.stdout.readline()
    if not line:
        raise RuntimeError("MCP server closed stdout")
    return json.loads(line)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    args = parser.parse_args()

    root = Path(tempfile.mkdtemp(prefix="g268-mcp-"))
    project = root / "project"
    stderr_path = root / "mcp.stderr.log"
    try:
        shutil.copytree(REPO / "tests" / "fixtures" / "g76-project", project,
                        ignore=shutil.ignore_patterns(".godot", "*.uid"))
        with V2Engine(exe=args.exe, project=project, token="g268mcp") as engine:
            print(f"EDITOR_LOG={engine.log_path}")
            stderr_file = stderr_path.open("w", encoding="utf-8")
            proc = subprocess.Popen(
                [sys.executable, str(REPO / "tools" / "mcp_server.py"),
                 "--port", str(engine.port), "--token", engine.token],
                stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=stderr_file,
                text=True, bufsize=1,
            )
            try:
                init = rpc(proc, 1, "initialize", {
                    "protocolVersion": "2025-06-18",
                    "capabilities": {},
                    "clientInfo": {"name": "g268", "version": "1"},
                })
                result = init.get("result", {})
                check("MCP initialize returns the requested protocol version",
                      result.get("protocolVersion") == "2025-06-18", init)
                check("MCP initialize advertises tools",
                      result.get("capabilities", {}).get("tools", {}).get("listChanged") is False, init)

                listed = rpc(proc, 2, "tools/list")
                tools = listed.get("result", {}).get("tools", [])
                names = {tool.get("name") for tool in tools}
                check("MCP tools/list returns the editor tool surface", len(tools) >= 100, len(tools))
                check("MCP tools/list includes workspace.read", "workspace.read" in names, sorted(names)[:20])
                check("MCP tools/list includes scene.query", "scene.query" in names, sorted(names)[:20])
                check("MCP tools/list keeps JSON Schema objects",
                      all(isinstance(tool.get("inputSchema"), dict) for tool in tools), tools[:1])

                called = rpc(proc, 3, "tools/call", {
                    "name": "workspace.read",
                    "arguments": {"path": "res://project.godot"},
                })
                call_result = called.get("result", {})
                structured = call_result.get("structuredContent", {})
                check("MCP tools/call forwards a successful read", call_result.get("isError") is False, called)
                check("MCP tools/call preserves structuredContent",
                      structured.get("ok") is True
                      and "G76 Tools" in str(structured.get("data", {}).get("text", "")), structured)

                unknown = rpc(proc, 4, "tools/call", {
                    "name": "does.not.exist",
                    "arguments": {},
                })
                unknown_result = unknown.get("result", {})
                check("MCP unknown tool is surfaced as a tool error",
                      unknown_result.get("isError") is True, unknown)

                dry_run_path = project / "mcp_dry_run.tscn"
                dry = rpc(proc, 6, "tools/call", {
                    "name": "scene.create",
                    "arguments": {"path": "res://mcp_dry_run.tscn", "root_type": "Node",
                                  "open": False},
                    "_meta": {"dry_run": True},
                })
                dry_result = dry.get("result", {})
                check("MCP _meta.dry_run reaches a write tool without creating files",
                      dry_result.get("isError") is False and not dry_run_path.exists(), dry)

                pong = rpc(proc, 7, "ping")
                check("MCP ping returns an empty result", pong.get("result") == {}, pong)
            finally:
                if proc.stdin is not None:
                    proc.stdin.close()
                try:
                    proc.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait(timeout=5)
                stderr_file.close()
            check("MCP server exits cleanly", proc.returncode == 0,
                  stderr_path.read_text(encoding="utf-8", errors="replace")[-2000:])

        print(f"RESULT passed={PASSED} failed={FAILED}")
        return 0 if FAILED == 0 else 1
    finally:
        shutil.rmtree(root, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
