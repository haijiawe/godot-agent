extends Node

var failures: Array = []

func _ready() -> void:
	call_deferred("_run")

func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("C6_PASS=", name)
	else:
		failures.append(name)
		print("C6_FAIL=", name, " ", JSON.stringify(detail))

func _has_tool(tools: Array, name: String) -> bool:
	for item in tools:
		if String(Dictionary(item).get("name", "")) == name:
			return true
	return false

func _tool_names(tools: Array) -> Array:
	var out: Array = []
	for item in tools:
		out.append(String(Dictionary(item).get("name", "")))
	return out

func _run() -> void:
	await get_tree().process_frame
	var host = Engine.get_singleton("AgentHost")
	_check(host != null, "singleton_present")
	if host == null:
		print("C6_FAILURES=1")
		print("C6_RESULT=FAIL")
		get_tree().quit(2)
		return

	var snapshot: Dictionary = host.get_snapshot()
	var sid := String(snapshot.get("session_id", ""))
	var mode := String(snapshot.get("mode", ""))
	var tier := String(snapshot.get("tier", ""))
	var args := OS.get_cmdline_args()
	var expected_tier := "read-only"
	if args.has("--agent-allow-danger"):
		expected_tier = "danger"
	elif args.has("--agent-write"):
		expected_tier = "write"

	_check(mode == "game", "mode_game", snapshot)
	_check(tier == expected_tier, "tier_expected", {"expected": expected_tier, "actual": tier})
	_check(sid != "", "default_session_exists", snapshot)

	var tools: Array = snapshot.get("tools", [])
	var tool_names := _tool_names(tools)
	print("C6_TIER=", tier)
	print("C6_TOOL_COUNT=", tools.size())
	print("C6_TOOLS=", JSON.stringify(tool_names))
	# The tool surface grows with every milestone, so a fixed count only ever
	# records how big it was on the day the probe was written. What must hold at
	# any size: the list is non-empty, every entry has a name, and no name repeats.
	# The tier-to-tier inclusion is checked by the driver across the three cases.
	var unique := {}
	var blank := 0
	for tool_name in tool_names:
		if String(tool_name).is_empty():
			blank += 1
		unique[tool_name] = true
	_check(tools.size() > 0 and blank == 0 and unique.size() == tool_names.size(), "tool_count",
			{"count": tools.size(), "unique": unique.size(), "blank": blank})
	_check(_has_tool(tools, "workspace.read"), "has_workspace_read", _tool_names(tools))
	_check(_has_tool(tools, "workspace.symbols"), "has_workspace_symbols", _tool_names(tools))
	_check(_has_tool(tools, "workspace.search"), "has_workspace_search", _tool_names(tools))
	_check(_has_tool(tools, "workspace.diagnostics"), "has_workspace_diagnostics", _tool_names(tools))
	_check(_has_tool(tools, "scene.query"), "has_scene_query", _tool_names(tools))

	var write_visible := _has_tool(tools, "workspace.apply_patch")
	var runtime_visible := _has_tool(tools, "runtime.run")
	var git_visible := _has_tool(tools, "git.checkpoint")
	_check(write_visible == (expected_tier != "read-only"), "write_visibility", {"visible": write_visible, "tier": expected_tier})
	_check(runtime_visible == (expected_tier == "danger"), "runtime_visibility", {"visible": runtime_visible, "tier": expected_tier})
	_check(git_visible == (expected_tier == "danger"), "git_visibility", {"visible": git_visible, "tier": expected_tier})

	var editor_tools: Array = []
	for item in tools:
		var name := String(Dictionary(item).get("name", ""))
		if name.begins_with("editor."):
			editor_tools.append(name)
	_check(editor_tools.is_empty(), "no_editor_tools", editor_tools)

	var read_result: Dictionary = host.call_tool_ex(sid, "workspace.read", {"path": "res://project.godot", "limit": 2000}, {"dry_run": true})
	_check(read_result.get("code", "") == "ok", "workspace_read_ok", read_result)

	var scene_result: Dictionary = host.call_tool_ex(sid, "scene.query", {"scene_path": "res://c6_game.tscn", "depth": 1}, {"dry_run": true})
	var scene_nodes: Array = scene_result.get("data", {}).get("nodes", [])
	_check(scene_result.get("code", "") == "ok" and scene_nodes.size() >= 1, "scene_query_ok", scene_result)

	var current_result: Dictionary = host.call_tool_ex(sid, "scene.query", {}, {"dry_run": true})
	_check(current_result.get("code", "") == "unsupported", "scene_query_current_unsupported", current_result)

	var symbols_result: Dictionary = host.call_tool_ex(sid, "workspace.symbols", {"paths": ["c6_game.gd"], "max_results": 100}, {"dry_run": true})
	_check(symbols_result.get("code", "") == "ok" and int(symbols_result.get("data", {}).get("count", 0)) > 0, "workspace_symbols_ok", symbols_result)

	var after: Dictionary = host.get_snapshot()
	_check(String(after.get("mode", "")) == "game", "mode_still_game", after)
	_check(int(after.get("call_count", 0)) >= 3, "calls_recorded", after)

	print("C6_FAILURES=", failures.size())
	print("C6_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(0 if failures.is_empty() else 2)
