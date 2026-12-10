@tool
extends EditorPlugin

var failures: Array = []


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G154_PASS=", name)
	else:
		failures.append(name)
		print("G154_FAIL=", name, " ", JSON.stringify(detail))


func _find_control(node: Node, wanted: String) -> Node:
	if node == null:
		return null
	if node.name == wanted:
		return node
	for child in node.get_children():
		var found := _find_control(child, wanted)
		if found != null:
			return found
	return null


func _find_role_index(select: OptionButton, role: String) -> int:
	for i in range(select.get_item_count()):
		if String(select.get_item_metadata(i)) == role:
			return i
	return -1


func _tool_names(host, session_id: String, roles: Array) -> Array:
	var names: Array = []
	for item in host.list_tools_for_roles(session_id, roles):
		if typeof(item) == TYPE_DICTIONARY:
			names.append(String(item.get("name", "")))
	return names


func _expect_tools(host, session_id: String, role: String, present: Array, absent: Array) -> void:
	var names := _tool_names(host, session_id, [role])
	_check(names.size() > 0, role + "_nonempty", names.size())
	for name in present:
		_check(names.has(name), role + "_has_" + String(name), names)
	for name in absent:
		_check(not names.has(name), role + "_hides_" + String(name), names)


func _g154_mode() -> String:
	for arg in OS.get_cmdline_args():
		if arg.begins_with("--g154-mode="):
			return arg.substr("--g154-mode=".length())
	return "pack"


func _finish(code: int) -> void:
	print("G154_FAILURES=", failures.size())
	print("G154_RESULT=", "PASS" if failures.is_empty() else "FAIL")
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

	var mode := _g154_mode()
	var expected_roles: Array = ["viewer", "orchestrator", "scene", "script", "resource", "ui", "qa", "admin"]
	if mode == "merge":
		expected_roles.append("docs")

	var policy: Dictionary = host.team_policy()
	_check(bool(policy.get("loaded", false)), "policy_loaded", policy)
	_check(bool(policy.get("valid", false)), "policy_valid", policy)
	_check(String(policy.get("preset", "")) == "godot-team", "policy_preset", policy)
	_check(int(policy.get("role_count", 0)) == expected_roles.size(), "policy_role_count", policy)
	_check(String(policy.get("default_role", "")) == "viewer", "policy_default_viewer", policy)
	_check(String(policy.get("path", "")).ends_with(".agent/team_policy.json"), "policy_path", policy)

	var role_names: Array = []
	var descriptions_ok := true
	for role in policy.get("roles", []):
		if typeof(role) != TYPE_DICTIONARY:
			descriptions_ok = false
			continue
		role_names.append(String(role.get("name", "")))
		if String(role.get("description", "")).strip_edges().is_empty():
			descriptions_ok = false
		if int(role.get("allow_count", 0)) <= 0:
			descriptions_ok = false
	_check(descriptions_ok, "policy_role_descriptions", policy.get("roles", []))
	for name in expected_roles:
		_check(role_names.has(name), "policy_has_" + String(name), role_names)

	var snapshot: Dictionary = host.get_snapshot()
	var session_id := String(snapshot.get("session_id", ""))
	var chat_id := String(host.llm_chats().get("active_id", ""))
	_check(not session_id.is_empty(), "session_present", snapshot)
	_check(not chat_id.is_empty(), "chat_present")
	if session_id.is_empty() or chat_id.is_empty():
		_finish(2)
		return

	_expect_tools(host, session_id, "viewer",
		["scene.query", "workspace.read", "resource.query"],
		["scene.mutate", "workspace.apply_patch"])
	_expect_tools(host, session_id, "orchestrator",
		["agent.spawn", "task.plan"],
		["workspace.apply_patch", "scene.mutate"])
	if mode == "merge":
		# A same-name local role replaces the preset role; a new local role is
		# appended without disturbing the other preset roles.
		_expect_tools(host, session_id, "scene",
			["scene.query"],
			["scene.mutate", "animation.mutate", "workspace.apply_patch"])
		_expect_tools(host, session_id, "docs",
			["workspace.read", "workspace.symbols"],
			["workspace.apply_patch", "scene.mutate"])
	else:
		_expect_tools(host, session_id, "scene",
			["scene.mutate", "animation.mutate", "navigation.bake"],
			["workspace.apply_patch", "script.run"])
	_expect_tools(host, session_id, "script",
		["workspace.apply_patch", "script.run", "project.input"],
		["scene.mutate", "runtime.command"])
	_expect_tools(host, session_id, "resource",
		["resource.mutate", "image.mutate", "material.mutate"],
		["scene.mutate", "workspace.apply_patch"])
	_expect_tools(host, session_id, "ui",
		["editor.ui_edit", "theme.mutate", "scene.create"],
		["workspace.apply_patch", "runtime.command"])
	_expect_tools(host, session_id, "qa",
		["test.run", "logs.query", "runtime.run"],
		["workspace.apply_patch", "scene.mutate"])
	_expect_tools(host, session_id, "admin",
		["workspace.apply_patch", "agent.spawn", "scene.mutate", "runtime.command"],
		[])

	# Multi-role union still applies to the built-in pack. In merge mode the
	# overridden scene role no longer holds scene.mutate, so script + qa is the
	# pair that proves union without a write leak.
	var union_roles: Array = ["script", "qa"] if mode == "merge" else ["scene", "qa"]
	var set_union: Dictionary = host.llm_set_roles(chat_id, union_roles)
	_check(bool(set_union.get("ok", false)), "union_set_ok", set_union)
	_check(host.chat_team_roles(chat_id).size() == 2, "union_roles_size", host.chat_team_roles(chat_id))
	var union_tools := _tool_names(host, session_id, union_roles)
	if mode == "merge":
		_check(union_tools.has("workspace.apply_patch"), "union_has_script_patch", union_tools)
		_check(not union_tools.has("scene.mutate"), "union_hides_scene_mutate", union_tools)
	else:
		_check(union_tools.has("scene.mutate"), "union_has_scene_mutate", union_tools)
	_check(union_tools.has("test.run"), "union_has_test_run", union_tools)
	if mode != "merge":
		_check(not union_tools.has("workspace.apply_patch"), "union_hides_patch", union_tools)
	var state: Dictionary = host.llm_state()
	_check(state.get("team_roles", []).size() == 2, "llm_state_team_roles", state)

	# Reset to the policy default before checking the selector's initial state.
	var reset_viewer: Dictionary = host.llm_set_roles(chat_id, ["viewer"])
	_check(bool(reset_viewer.get("ok", false)), "workbench_reset_viewer", reset_viewer)

	# The Workbench selector must expose the same roles, with viewer selected
	# because it is the policy default.
	var role_select := _find_control(EditorInterface.get_base_control(), "ChatRoleSelect") as OptionButton
	_check(role_select != null, "workbench_role_select_present")
	if role_select != null:
		_check(role_select.get_item_count() == expected_roles.size(), "workbench_role_count", role_select.get_item_count())
		for name in expected_roles:
			_check(_find_role_index(role_select, String(name)) >= 0, "workbench_has_" + String(name))
		var viewer_index := _find_role_index(role_select, "viewer")
		_check(viewer_index >= 0 and role_select.get_selected() == viewer_index, "workbench_default_viewer")
	var role_status := _find_control(EditorInterface.get_base_control(), "ChatRoleStatus") as Label
	_check(role_status != null, "workbench_role_status_present")

	_finish(0)
