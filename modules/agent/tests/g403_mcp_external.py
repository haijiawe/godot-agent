#!/usr/bin/env python3
"""G403: three real external MCP servers through the in-editor client.

Unlike G400's hand-written protocol fixtures, this probe launches published
Node packages: filesystem (file tools), memory (knowledge-graph tool + resource),
and everything (echo/math tools, resources, prompts). It covers three servers
in one process, capability registration, real tools/call results,
resources/list + resources/read, and prompts/list + prompts/get.

Install the packages once:
    npm install --prefix %TEMP%/mcp-servers \
        @modelcontextprotocol/server-filesystem \
        @modelcontextprotocol/server-memory \
        @modelcontextprotocol/server-everything
Then run with G403_MCP_DIR=%TEMP%/mcp-servers (defaults to that path).
"""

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

PLUGIN = r"""@tool
extends EditorPlugin

var failures: Array = []

func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G403_PASS=", name)
	else:
		failures.append(name)
		print("G403_FAIL=", name, " ", JSON.stringify(detail))

func _server_by_name(servers: Array, target: String) -> Dictionary:
	for item in servers:
		if typeof(item) == TYPE_DICTIONARY and String(Dictionary(item).get("name", "")) == target:
			return item
	return {}

func _result_payload(result: Dictionary) -> Dictionary:
	var data: Dictionary = result.get("data", {})
	# tools/call wraps the MCP result under data/content, while the resources
	# and prompts meta-tools already serialize the raw MCP result as data.
	if data.has("resources") or data.has("messages"):
		return data
	return data.get("result", {})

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
	while not bool(status.get("loaded", false)) and wait < 6000:
		await get_tree().create_timer(0.05).timeout
		status = host.mcp_status()
		wait += 50
	_check(bool(status.get("loaded", false)), "mcp_loaded", status)
	var servers: Array = status.get("servers", [])
	_check(servers.size() == 3, "three_servers", status)
	for name in ["filesystem_ext", "memory_ext", "everything_ext"]:
		var server := _server_by_name(servers, name)
		_check(not server.is_empty(), "server_" + name, servers)
		if not server.is_empty():
			_check(bool(server.get("running", false)), "running_" + name, server)
			_check(int(server.get("tools", 0)) >= 1, "tools_" + name, server)
	var caps: Dictionary = host.tool_capabilities()
	_check(caps.has("mcp.filesystem_ext.read_text_file"), "filesystem_tool_registered", caps.keys())
	_check(String(caps.get("mcp.filesystem_ext.read_text_file", "")) == "mcp.read", "filesystem_read_capability")
	_check(caps.has("mcp.memory_ext.read_graph"), "memory_tool_registered", caps.keys())
	_check(caps.has("mcp.everything_ext.echo"), "everything_tool_registered", caps.keys())
	_check(caps.has("mcp.everything_ext.get_sum"), "everything_sum_registered", caps.keys())

	var read: Dictionary = host.call_tool("mcp.filesystem_ext.read_text_file", {"path": "project.godot", "head": 20}, false, false)
	_check(bool(read.get("ok", false)), "filesystem_call", read)
	_check(String(read.get("message", "")).find("Engine configuration file") >= 0, "filesystem_content", String(read.get("message", "")).substr(0, 200))

	var graph: Dictionary = host.call_tool("mcp.memory_ext.read_graph", {}, false, false)
	_check(bool(graph.get("ok", false)), "memory_call", graph)
	var memory_resources: Dictionary = host.call_tool("mcp.memory_ext.list_resources", {}, false, false)
	_check(bool(memory_resources.get("ok", false)), "memory_resources_list", memory_resources)
	_check(JSON.stringify(memory_resources.get("data", {})).find("memory://knowledge-graph") >= 0, "memory_resource_uri", memory_resources)
	var memory_read: Dictionary = host.call_tool("mcp.memory_ext.read_resource", {"uri": "memory://knowledge-graph"}, false, false)
	_check(bool(memory_read.get("ok", false)), "memory_resource_read", memory_read)

	var echo: Dictionary = host.call_tool("mcp.everything_ext.echo", {"message": "g403-external"}, false, false)
	_check(bool(echo.get("ok", false)), "everything_echo", echo)
	_check(String(echo.get("message", "")).find("g403-external") >= 0, "everything_echo_content", String(echo.get("message", "")).substr(0, 200))
	var sum_result: Dictionary = host.call_tool("mcp.everything_ext.get_sum", {"a": 2, "b": 40}, false, false)
	_check(bool(sum_result.get("ok", false)), "everything_sum", sum_result)
	_check(String(sum_result.get("message", "")).find("42") >= 0, "everything_sum_content", String(sum_result.get("message", "")).substr(0, 200))

	var prompts: Dictionary = host.call_tool("mcp.everything_ext.list_prompts", {}, false, false)
	_check(bool(prompts.get("ok", false)), "everything_prompts_list", prompts)
	_check(JSON.stringify(prompts.get("data", {})).find("simple-prompt") >= 0, "everything_prompt_name", prompts)
	var prompt: Dictionary = host.call_tool("mcp.everything_ext.get_prompt", {"name": "simple-prompt", "arguments": {}}, false, false)
	_check(bool(prompt.get("ok", false)), "everything_prompt_get", prompt)
	_check(JSON.stringify(prompt.get("data", {})).find("simple prompt without arguments") >= 0, "everything_prompt_body", prompt)

	var resources: Dictionary = host.call_tool("mcp.everything_ext.list_resources", {}, false, false)
	_check(bool(resources.get("ok", false)), "everything_resources_list", resources)
	var listed: Array = _result_payload(resources).get("resources", [])
	_check(listed.size() >= 1, "everything_resource_count", resources)
	if listed.size() >= 1:
		var uri := String(Dictionary(listed[0]).get("uri", ""))
		_check(not uri.is_empty(), "everything_resource_uri", listed[0])
		if not uri.is_empty():
			var resource: Dictionary = host.call_tool("mcp.everything_ext.read_resource", {"uri": uri}, false, false)
			_check(bool(resource.get("ok", false)), "everything_resource_read", [uri, resource])
	_finish()

func _finish() -> void:
	print("G403_FAILURES=", failures.size())
	print("G403_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(0 if failures.is_empty() else 2)
"""


def find_node() -> Path:
    override = os.environ.get("G403_NODE", "")
    if override:
        return Path(override)
    for candidate in ("node.exe", "node"):
        found = shutil.which(candidate)
        if found:
            return Path(found)
    bundled = Path(os.environ.get("LOCALAPPDATA", "")) / "Doubao" / "User Data" / "sandbox_runtime"
    matches = list(bundled.glob("bases/*/node/node.exe"))
    if matches:
        return max(matches, key=lambda item: item.stat().st_mtime)
    raise RuntimeError("node is not on PATH")


def find_packages() -> Path:
    override = os.environ.get("G403_MCP_DIR", "")
    candidates = []
    if override:
        candidates.append(Path(override))
    candidates.append(Path(tempfile.gettempdir()) / "mcp-servers")
    cache = (
        Path(os.environ.get("LOCALAPPDATA", ""))
        / "Doubao"
        / "User Data"
        / "sandbox_runtime"
        / ".cache"
        / "node"
        / "npm-cache"
        / "_npx"
    )
    candidates.extend(cache.glob("*/"))
    for base in candidates:
        modules = base / "node_modules" / "@modelcontextprotocol"
        if all((modules / package).is_dir() for package in ("server-filesystem", "server-memory", "server-everything")):
            return modules
    raise RuntimeError(
        "external MCP packages are not installed; run npm install --prefix %TEMP%/mcp-servers "
        "@modelcontextprotocol/server-filesystem @modelcontextprotocol/server-memory "
        "@modelcontextprotocol/server-everything"
    )


def run_editor(exe: Path, project: Path, log: Path) -> str:
    cmd = [str(exe), "--editor", "--headless", "--path", str(project)]
    with log.open("w", encoding="utf-8") as out:
        proc = subprocess.Popen(cmd, cwd=project, stdout=out, stderr=subprocess.STDOUT, text=True)
        try:
            proc.wait(timeout=240)
        except subprocess.TimeoutExpired:
            if os.name == "nt":
                subprocess.run(["taskkill", "/PID", str(proc.pid), "/T", "/F"], capture_output=True)
            else:
                proc.kill()
            proc.wait(timeout=10)
    text = log.read_text(encoding="utf-8", errors="replace")
    if proc.returncode != 0 or "G403_RESULT=PASS" not in text:
        raise RuntimeError(f"G403 editor run failed\n{text[-9000:]}")
    return text


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    args = parser.parse_args()

    node = find_node()
    try:
        modules = find_packages()
    except RuntimeError as exc:
        print(f"PROBE_SKIP={exc}")
        return 0
    entries = {
        "filesystem_ext": modules / "server-filesystem" / "dist" / "index.js",
        "memory_ext": modules / "server-memory" / "dist" / "index.js",
        "everything_ext": modules / "server-everything" / "dist" / "index.js",
    }
    print(f"G403_NODE={node}")
    for name, entry in entries.items():
        print(f"G403_{name.upper()}={entry}")
    tmp = Path(tempfile.mkdtemp(prefix="g403-mcp-external-"))
    project = tmp / "project"
    try:
        shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid"))
        (project / "addons" / "g73_probe" / "plugin.gd").write_text(PLUGIN, encoding="utf-8")
        (project / ".agent").mkdir(exist_ok=True)
        servers = [
            {
                "name": "filesystem_ext",
                "transport": "stdio",
                "command": str(node),
                "args": [str(entries["filesystem_ext"]), str(project)],
                "timeout_sec": 60,
            },
            {
                "name": "memory_ext",
                "transport": "stdio",
                "command": str(node),
                "args": [str(entries["memory_ext"])],
                "timeout_sec": 60,
            },
            {
                "name": "everything_ext",
                "transport": "stdio",
                "command": str(node),
                "args": [str(entries["everything_ext"])],
                "timeout_sec": 60,
            },
        ]
        (project / ".agent" / "mcp.json").write_text(
            json.dumps({"servers": servers}, ensure_ascii=False, indent=1), encoding="utf-8"
        )
        log = tmp / "g403.log"
        output = run_editor(args.exe, project, log)
        print(f"G403_LOG={log}")
        print(output[-4000:])
        return 0
    finally:
        print(f"G403_TMP={tmp}")


if __name__ == "__main__":
    raise SystemExit(main())
