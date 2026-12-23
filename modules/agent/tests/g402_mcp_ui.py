#!/usr/bin/env python3
"""G402: the MCP settings page must show real server state, reload it, and edit it.

This reuses the official @modelcontextprotocol/server-filesystem config from
G401, then drives the editor dock headlessly: open Settings, switch to the MCP
tab, read the status and per-server rows, press Reload, open the config editor,
reject invalid JSON, save a renamed server, verify the live reload, and restore.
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
var base: Control

func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G402_PASS=", name)
	else:
		failures.append(name)
		print("G402_FAIL=", name, " ", JSON.stringify(detail))

func _find_control(root: Node, target: String) -> Control:
	if root == null:
		return null
	var control := root as Control
	if control != null and String(control.name) == target:
		return control
	for child in root.get_children():
		var found := _find_control(child, target)
		if found != null:
			return found
	return null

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
	base = EditorInterface.get_base_control()
	var settings_button := _find_control(base, "AgentHeaderSettings") as Button
	_check(settings_button != null, "settings_button", settings_button)
	if settings_button == null:
		_finish()
		return
	settings_button.emit_signal("pressed")
	for i in range(20):
		await get_tree().process_frame
	var tabs := _find_control(base, "LLMSettingsTabs") as TabContainer
	_check(tabs != null, "settings_tabs", tabs)
	if tabs == null:
		_finish()
		return
	var mcp_tab := -1
	for i in range(tabs.get_tab_count()):
		if String(tabs.get_tab_title(i)) == "MCP":
			mcp_tab = i
	_check(mcp_tab >= 0, "mcp_tab_present", [tabs.get_tab_count()])
	if mcp_tab < 0:
		_finish()
		return
	tabs.set_current_tab(mcp_tab)
	await get_tree().process_frame
	await get_tree().process_frame
	var status_label := _find_control(base, "McpSettingsStatus") as Label
	_check(status_label != null, "mcp_status_label", status_label)
	if status_label != null:
		_check(status_label.text.find("1 server(s)") >= 0, "mcp_status_servers", status_label.text)
		_check(status_label.text.find("14 remote tool(s)") >= 0, "mcp_status_tools", status_label.text)
	var rows := _find_control(base, "McpServerList") as VBoxContainer
	_check(rows != null and rows.get_child_count() >= 1, "mcp_server_rows", rows.get_child_count() if rows != null else "missing")
	var row_text := ""
	if rows != null and rows.get_child_count() >= 1:
		var first := rows.get_child(0) as Label
		if first != null:
			row_text = first.text
	_check(row_text.find("filesystem") >= 0, "mcp_row_name", row_text)
	_check(row_text.find("stdio") >= 0, "mcp_row_transport", row_text)
	_check(row_text.find("14 tool(s)") >= 0, "mcp_row_tools", row_text)
	_check(row_text.find("running") >= 0, "mcp_row_running", row_text)
	var reload_button := _find_control(base, "McpReloadButton") as Button
	_check(reload_button != null, "mcp_reload_button", reload_button)
	if reload_button != null:
		reload_button.emit_signal("pressed")
		for i in range(40):
			await get_tree().process_frame
		if status_label != null:
			_check(status_label.text.find("1 server(s)") >= 0, "mcp_reload_status", status_label.text)
		if rows != null:
			_check(rows.get_child_count() >= 1, "mcp_reload_rows", rows.get_child_count())
			var first := rows.get_child(0) as Label
			if first != null:
				_check(first.text.find("filesystem") >= 0, "mcp_reload_row_name", first.text)

	var edit_button := _find_control(base, "McpConfigEditButton") as Button
	_check(edit_button != null, "mcp_edit_button", edit_button)
	var config_text := _find_control(base, "McpConfigText") as TextEdit
	_check(config_text != null, "mcp_config_text", config_text)
	var config_error := _find_control(base, "McpConfigError") as Label
	_check(config_error != null, "mcp_config_error_node", config_error)
	if edit_button != null:
		edit_button.emit_signal("pressed")
		await get_tree().process_frame
		await get_tree().process_frame
	if config_text != null:
		var dialog := config_text.get_window() as AcceptDialog
		_check(dialog != null and dialog.visible, "mcp_config_dialog_open", dialog)
		var save_button: Button = dialog.get_ok_button() if dialog != null else null
		_check(save_button != null, "mcp_config_save", save_button)
		var original: String = host.mcp_config_text().get("text", "")
		_check(config_text.text.find("filesystem") >= 0, "mcp_config_loaded_text", config_text.text.substr(0, 120))
		config_text.set_text("{")
		if save_button != null:
			save_button.emit_signal("pressed")
			await get_tree().process_frame
		_check(config_error != null and config_error.visible and config_error.text.find("JSON") >= 0, "mcp_config_invalid_rejected", config_error.text if config_error != null else "missing")
		_check(String(host.mcp_config_text().get("text", "")) == original, "mcp_config_invalid_kept_file", host.mcp_config_text().get("text", ""))
		var parsed = JSON.parse_string(original)
		_check(parsed != null, "mcp_config_original_parses", original.substr(0, 80))
		if parsed != null:
			parsed["servers"][0]["name"] = "filesystem_ui"
			config_text.set_text(JSON.stringify(parsed, " ", false))
			if save_button != null:
				save_button.emit_signal("pressed")
				for i in range(40):
					await get_tree().process_frame
			_check(not config_error.visible, "mcp_config_saved_no_error", config_error.text)
			_check(not dialog.visible, "mcp_config_dialog_closed", dialog.visible)
			if status_label != null:
				_check(status_label.text.find("1 server(s)") >= 0 and status_label.text.find("14 remote tool(s)") >= 0, "mcp_config_saved_status", status_label.text)
			if rows != null and rows.get_child_count() >= 1:
				var saved_row := rows.get_child(0) as Label
				if saved_row != null:
					_check(saved_row.text.find("filesystem_ui") >= 0, "mcp_config_saved_row", saved_row.text)
			var abs_path := String(host.mcp_config_text().get("absolute_path", ""))
			_check(FileAccess.file_exists(abs_path + ".bak"), "mcp_config_backup", abs_path + ".bak")
			config_text.set_text(original)
			if save_button != null:
				save_button.emit_signal("pressed")
				for i in range(40):
					await get_tree().process_frame
			if rows != null and rows.get_child_count() >= 1:
				var restored_row := rows.get_child(0) as Label
				if restored_row != null:
					_check(restored_row.text.find("filesystem") >= 0 and restored_row.text.find("filesystem_ui") < 0, "mcp_config_restored_row", restored_row.text)
	_finish()

func _finish() -> void:
	print("G402_FAILURES=", failures.size())
	print("G402_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(0 if failures.is_empty() else 2)
"""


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
        roots.append(
            Path(local) / "Doubao" / "User Data" / "sandbox_runtime" / ".cache" / "node" / "npm-cache" / "_npx"
        )
    matches = []
    for root in roots:
        matches.extend(root.glob("*/node_modules/@modelcontextprotocol/server-filesystem/dist/index.js"))
    if not matches:
        raise RuntimeError("official server-filesystem is not in the npx cache")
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
    cmd = [str(exe), "--editor", "--headless", "--language", "en", "--path", str(project)]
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
    if proc.returncode != 0 or "G402_RESULT=PASS" not in text:
        raise RuntimeError(f"G402 editor run failed\n{text[-9000:]}")
    return text


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    args = parser.parse_args()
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
    print(f"G402_NODE={node}")
    print(f"G402_SERVER={entry}")
    tmp = Path(tempfile.mkdtemp(prefix="g402-mcp-ui-"))
    project = tmp / "project"
    try:
        shutil.copytree(FIXTURE, project, ignore=shutil.ignore_patterns(".godot", "*.uid"))
        (project / "addons" / "g73_probe" / "plugin.gd").write_text(PLUGIN, encoding="utf-8")
        (project / ".agent").mkdir(exist_ok=True)
        (project / ".agent" / "mcp.json").write_text(
            json.dumps(
                {
                    "servers": [
                        {
                            "name": "filesystem",
                            "transport": "stdio",
                            "command": str(node),
                            "args": [str(entry), str(project)],
                            "timeout_sec": 30,
                        }
                    ]
                },
                ensure_ascii=False,
                indent=1,
            ),
            encoding="utf-8",
        )
        log = tmp / "g402.log"
        output = run_editor(args.exe, project, log)
        print(f"G402_LOG={log}")
        print(output[-3500:])
        return 0
    finally:
        print(f"G402_TMP={tmp}")


if __name__ == "__main__":
    raise SystemExit(main())
