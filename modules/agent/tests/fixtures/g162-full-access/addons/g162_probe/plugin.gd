@tool
extends EditorPlugin

# G162 acceptance probe: full-access developer mode. The host must expose all
# tools, ignore role policy and skip confirmation prompts for parent and child.

var failures: Array = []
var probe_session_id := ""
var probe_chat_id := ""


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G162_PASS=", name)
	else:
		failures.append(name)
		print("G162_FAIL=", name, " ", JSON.stringify(detail))


func _cmdline_value(prefix: String) -> String:
	for arg in OS.get_cmdline_args():
		if arg.begins_with(prefix):
			return arg.substr(prefix.length())
	return ""


func _tool_names(host, session_id: String, roles: Array) -> Array:
	var names: Array = []
	for item in host.list_tools_for_roles(session_id, roles):
		if typeof(item) == TYPE_DICTIONARY:
			names.append(String(item.get("name", "")))
	return names


func _call(host, tool: String, args: Dictionary, dry_run: bool = false) -> Dictionary:
	var options := {"dry_run": dry_run, "chat_id": probe_chat_id}
	var result: Dictionary = host.call_tool_ex(probe_session_id, tool, args, options)
	_check(bool(result.get("ok", false)), "tool_ok_" + tool, result)
	return result.get("data", {})


func _find_control(root: Node, name: String) -> Control:
	if root == null:
		return null
	var control := root as Control
	if control != null and control.name == name:
		return control
	for child in root.get_children():
		var found := _find_control(child, name)
		if found != null:
			return found
	return null


func _find_child(items: Array, child_id: String) -> Dictionary:
	for item in items:
		if typeof(item) == TYPE_DICTIONARY and String(item.get("child_id", "")) == child_id:
			return item
	return {}


func _wait_child(host, child_id: String, max_ticks: int = 300) -> Dictionary:
	for i in range(max_ticks):
		await get_tree().create_timer(0.05).timeout
		var child := _find_child(host.llm_subagents(probe_chat_id), child_id)
		if child.is_empty():
			continue
		if String(child.get("status", "")) != "running":
			return child
	return {}


func _finish(code: int) -> void:
	print("G162_FAILURES=", failures.size())
	print("G162_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(code if failures.is_empty() else 2)


func _enter_tree() -> void:
	call_deferred("_run")


func _run() -> void:
	var fs = EditorInterface.get_resource_filesystem()
	var waited := 0
	while fs != null and fs.is_scanning() and waited < 600:
		await get_tree().process_frame
		waited += 1
	for i in range(30):
		await get_tree().process_frame

	var host = Engine.get_singleton("AgentHost")
	_check(host != null, "host_present")
	if host == null:
		_finish(2)
		return

	var snapshot: Dictionary = host.get_snapshot()
	probe_session_id = String(snapshot.get("session_id", ""))
	probe_chat_id = String(host.llm_chats().get("active_id", ""))
	_check(not probe_session_id.is_empty(), "session_present", snapshot)
	_check(not probe_chat_id.is_empty(), "chat_present")
	var tier_select := _find_control(EditorInterface.get_base_control(), "LLMTier") as OptionButton
	_check(tier_select != null, "workbench_tier_select")
	if tier_select != null:
		_check(tier_select.item_count == 4, "workbench_tier_count", tier_select.item_count)
		_check(tier_select.get_item_text(3).contains("全权"), "workbench_tier_full_label", tier_select.get_item_text(3))
	_check(String(snapshot.get("tier", "")) == "full", "host_tier_full", snapshot)
	_check(Array(snapshot.get("capability_names", [])).size() >= 12, "all_capabilities", snapshot)
	var all_tools: Array = snapshot.get("tools", [])
	_check(all_tools.size() >= 123, "all_tools", all_tools.size())

	# The project policy names a restricted game team. Full access must ignore it
	# for both the parent and every member role.
	var designer_tools := _tool_names(host, probe_session_id, ["designer"])
	_check(designer_tools.size() == all_tools.size(), "role_policy_bypassed", designer_tools.size())
	_check(designer_tools.has("engine.build"), "designer_has_engine_build", designer_tools)
	_check(designer_tools.has("script.run"), "designer_has_script_run", designer_tools)

	# No confirmation token, no approval: write directly.
	var payload := Marshalls.utf8_to_base64("g162-parent-ok")
	var write_data := _call(host, "workspace.batch", {
		"operations": [{
			"action": "write",
			"to": "res://g162_parent.txt",
			"data_base64": payload,
			"overwrite": true,
			"create_dirs": true,
		}],
	})
	_check(int(write_data.get("count", 0)) == 1, "parent_write_count", write_data)
	_check(FileAccess.get_file_as_string("res://g162_parent.txt") == "g162-parent-ok", "parent_write_content", FileAccess.get_file_as_string("res://g162_parent.txt"))

	# engine.object's normal blacklist blocks OS. Full access must attach it.
	var attached := _call(host, "engine.object", {
		"action": "attach",
		"kind": "singleton",
		"name": "OS",
	})
	var os_handle := int(attached.get("handle", 0))
	_check(os_handle != 0, "engine_singleton_attached", attached)
	if os_handle != 0:
		var os_name := _call(host, "engine.object", {
			"action": "call",
			"handle": os_handle,
			"method": "get_name",
		})
		var name_value := String(os_name.get("result", ""))
		_check(not name_value.is_empty(), "engine_singleton_call", os_name)
		_call(host, "engine.object", {"action": "release", "handle": os_handle})

	# Full access auto-grants every spawned member write access. A child with no
	# write flag must still be able to write without a parent approval.
	var endpoint := _cmdline_value("--g162-endpoint=")
	_check(not endpoint.is_empty(), "mock_endpoint", endpoint)
	var config: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"api_key": "g162-test-key",
		"model": "g162-mock",
		"max_steps": 3,
		"max_tokens": 256,
		"timeout_sec": 20.0,
	})
	_check(bool(config.get("configured", false)), "mock_llm_configured", config)
	var set_lead: Dictionary = host.llm_set_roles(probe_chat_id, ["orchestrator"])
	_check(bool(set_lead.get("ok", false)), "set_lead", set_lead)
	var spawn: Dictionary = host.llm_team_spawn(probe_chat_id, probe_session_id, [{
		"role": "designer",
		"task": "G162_CHILD_WRITE 直接写一个文件，不需要批准",
	}], 3, 20000)
	_check(bool(spawn.get("ok", false)), "child_spawn_ok", spawn)
	var started: Array = spawn.get("started", [])
	_check(started.size() == 1, "child_started", spawn)
	var child_id := ""
	var child_info: Dictionary = {}
	if not started.is_empty() and typeof(started[0]) == TYPE_DICTIONARY:
		child_info = started[0]
		child_id = String(child_info.get("child_id", ""))
	_check(not child_id.is_empty(), "child_id", child_info)
	_check(not bool(child_info.get("read_only", true)), "child_not_read_only", child_info)
	_check(bool(child_info.get("write_enabled", false)), "child_write_enabled", child_info)
	var child := await _wait_child(host, child_id)
	_check(not child.is_empty(), "child_finished", child)
	_check(String(child.get("status", "")) == "done", "child_status_done", child)
	_check(String(child.get("text", "")).contains("g162_child_done"), "child_report", child)
	_check(FileAccess.get_file_as_string("res://g162_child.txt") == "g162-ok", "child_write_content", FileAccess.get_file_as_string("res://g162_child.txt"))
	_check(int(child.get("writes_approved", -1)) == 0, "child_no_approval", child)

	_finish(0)
