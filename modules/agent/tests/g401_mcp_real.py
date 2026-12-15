#!/usr/bin/env python3
"""G401: run the real official @modelcontextprotocol/server-filesystem
through the in-editor MCP client, not a hand-written mock server."""

from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
FIXTURE = Path(__file__).resolve().parent / "fixtures" / "g73-project"
DEFAULT_EXE = ROOT / "bin" / "godot.windows.editor.x86_64.console.exe"

PLUGIN = r'''@tool
extends EditorPlugin

var failures: Array = []

func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G401_PASS=", name)
	else:
		failures.append(name)
		print("G401_FAIL=", name, " ", JSON.stringify(detail))

func _enter_tree() -> void:
	call_deferred("_run")

func _run() -> void:
	for i in range(20):
		await get_tree().process_frame
	var host = Engine.get_singleton("AgentHost")
	_check(host != null, "host_present")
	if host == null:
		_finish()
		return
	var status: Dictionary = host.mcp_status()
	var wait := 0
	while not bool(status.get("loaded", false)) and wait < 3000:
		await get_tree().create_timer(0.05).timeout
		status = host.mcp_status()
		wait += 50
	_check(bool(status.get("loaded", false)), "mcp_loaded", status)
	var servers: Array = status.get("servers", [])
	_check(servers.size() == 1, "mcp_one_server", status)
	if servers.size() == 1:
		_check(bool(Dictionary(servers[0]).get("running", false)), "mcp_running", servers[0])
		_check(int(Dictionary(servers[0]).get("tools", 0)) >= 10, "mcp_tool_count", servers[0])
	var caps: Dictionary = host.tool_capabilities()
	_check(caps.has("mcp.filesystem.read_text_file"), "mcp_read_registered", caps.keys())
	_check(caps.has("mcp.filesystem.write_file"), "mcp_write_registered", caps.keys())
	if caps.has("mcp.filesystem.read_text_file"):
		_check(String(caps.get("mcp.filesystem.read_text_file", "")) == "mcp.read", "mcp_read_capability")
	if caps.has("mcp.filesystem.write_file"):
		_check(String(caps.get("mcp.filesystem.write_file", "")) == "mcp.write", "mcp_write_capability")
	var read: Dictionary = host.call_tool("mcp.filesystem.read_text_file", {"path": "project.godot", "head": 20}, false, false)
	_check(bool(read.get("ok", false)), "mcp_real_read", read)
	_check(String(read.get("message", "")).find("Engine configuration file") >= 0, "mcp_real_read_content", String(read.get("message", "")).substr(0, 200))
	var dirs: Dictionary = host.call_tool("mcp.filesystem.list_directory", {"path": "."}, false, false)
	_check(bool(dirs.get("ok", false)), "mcp_real_list", dirs)
	_check(String(dirs.get("message", "")).find("project.godot") >= 0, "mcp_real_list_content", String(dirs.get("message", "")).substr(0, 300))
	# The official server's outputSchema is preserved, not flattened.
	var tools: Array = host.list_tools()
	for item in tools:
		if typeof(item) == TYPE_DICTIONARY and String(item.get("name", "")) == "mcp.filesystem.read_text_file":
			var schema: Dictionary = item.get("schema", {})
			_check(schema.get("type", "") == "object", "mcp_schema_preserved", schema)
			break
	_finish()

func _finish() -> void:
	print("G401_FAILURES=", failures.size())
	print("G401_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(0 if failures.is_empty() else 2)
'''


def find_server_entry() -> Path:
    override = os.environ.get("G401_MCP_SERVER", "")
    if override:
        return Path(override)
    roots = []
    npm_cache = os.environ.get("npm_config_cache", "")
    if npm_cache:
        roots.append(Path(npm_cache) / "_npx")
    local = os.environ.get("LOCALAPPDATA", "")
    if local:
        roots.append(Path(local) / "Doubao" / "User Data" / "sandbox_runtime" / ".cache" / "node" / "npm-cache" / "_npx")
    matches = []
    for root in roots:
        matches.extend(root.glob("*/node_modules/@modelcontextprotocol/server-filesystem/dist/index.js"))
    if not matches:
        raise RuntimeError("official server-filesystem is not in the npx cache; run npx -y @modelcontextprotocol/server-filesystem once")
    return max(matches, key=lambda item: item.stat().st_mtime)


def find_node() -> Path:
    override = os.environ.get("G401_NODE", "")
    if override:
        return Path(override)
    for candidate in ("node.exe", "node"):
        found = shutil.which(candidate)
        if found:
            return Path(found)
    raise RuntimeError("node is not on PATH")


def run_editor(exe: Path, project: Path, log: Path) -> str:
    cmd = [str(exe), "--editor", "--headless", "--path", str(project)]
    with log.open("w", encoding="utf-8") as out:
        proc = subprocess.Popen(cmd, cwd=project, stdout=out, stderr=subprocess.STDOUT, text=True)
        try:
            proc.wait(timeout=180)
        except subprocess.TimeoutExpired:
            if os.name == "nt":
                subprocess.run(["taskkill", "/PID", str(proc.pid), "/T", "/F"], capture_output=True)
            else:
                proc.kill()
            proc.wait(timeout=10)
    text = log.read_text(encoding="utf-8", errors="replace")
    if proc.returncode != 0 or "G401_RESULT=PASS" not in text:
        raise RuntimeError(f"G401 editor run failed\n{text[-9000:]}")
    return text


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    args = parser.parse_args()

    # Missing prerequisites are an environment fact, not a red probe: report the
    # exact command that installs what this run needs and skip.
    try:
        node = find_node()
    except RuntimeError as exc:
        print(f"PROBE_SKIP={exc}")
        return 0
    try:
        entry = find_server_entry()
    except RuntimeError as exc:
        print(f"PROBE_SKIP={exc}")
        return 0
    print(f"G401_NODE={node}")
    print(f"G401_SERVER={entry}")
    tmp = Path(tempfile.mkdtemp(prefix="g401-mcp-real-"))
    project = tmp / "project"
    try:
        shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid"))
        (project / "addons" / "g73_probe" / "plugin.gd").write_text(PLUGIN, encoding="utf-8")
        (project / ".agent").mkdir(exist_ok=True)
        (project / ".agent" / "mcp.json").write_text(json.dumps({"servers": [{
            "name": "filesystem",
            "transport": "stdio",
            "command": str(node),
            "args": [str(entry), str(project)],
            "timeout_sec": 30,
        }]}, ensure_ascii=False, indent=1), encoding="utf-8")
        log = tmp / "g401.log"
        output = run_editor(args.exe, project, log)
        print(f"G401_LOG={log}")
        print(output[-3000:])
        return 0
    finally:
        print(f"G401_TMP={tmp}")


if __name__ == "__main__":
    raise SystemExit(main())
