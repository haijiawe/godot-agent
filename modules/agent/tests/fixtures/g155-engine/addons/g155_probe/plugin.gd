@tool
extends EditorPlugin

# G155 acceptance probe: the engine R&D role pack plus the configured
# engine.build runner. Every assertion is independent of model narration.

var failures: Array = []
var probe_session_id := ""
var probe_chat_id := ""


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G155_PASS=", name)
	else:
		failures.append(name)
		print("G155_FAIL=", name, " ", JSON.stringify(detail))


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
		var present_name := String(name).replace(".", "_")
		_check(names.has(name), role + "_has_" + present_name, names)
	for name in absent:
		var absent_name := String(name).replace(".", "_")
		_check(not names.has(name), role + "_hides_" + absent_name, names)


func _call_data(host, tool: String, args: Dictionary, dry_run: bool = false) -> Dictionary:
	var options := {"dry_run": dry_run, "chat_id": probe_chat_id}
	var result: Dictionary = host.call_tool_ex(probe_session_id, tool, args, options)
	_check(bool(result.get("ok", false)), tool.replace(".", "_") + "_ok", result)
	return result.get("data", {})


func _wait_job(host, job_id: int, frames: int = 240) -> Dictionary:
	var last: Dictionary = {}
	for i in range(frames):
		await get_tree().process_frame
		await get_tree().create_timer(0.05).timeout
		last = _call_data(host, "engine.build", {"action": "status", "job_id": job_id}, true)
		var status := String(last.get("status", ""))
		if status == "ok" or status == "failed" or status == "cancelled":
			return last
	return last


func _write_engine_config(command: Array) -> void:
	var config := {
		"version": 1,
		"build": {"cwd": ".", "command": command},
		"test": {"cwd": ".", "command": command},
	}
	var file := FileAccess.open("res://.agent/engine.json", FileAccess.WRITE)
	file.store_string(JSON.stringify(config))
	file.close()


func _capture_if_requested() -> void:
	var target := ""
	for arg in OS.get_cmdline_args():
		if arg.begins_with("--g156-shot="):
			target = arg.substr("--g156-shot=".length())
	if target.is_empty():
		return
	await get_tree().process_frame
	await RenderingServer.frame_post_draw
	var image := get_viewport().get_texture().get_image()
	var error := image.save_png(target)
	print("G156_SCREENSHOT=", target, " ERROR=", error)


func _finish(code: int) -> void:
	print("G155_FAILURES=", failures.size())
	print("G155_RESULT=", "PASS" if failures.is_empty() else "FAIL")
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

	var expected_roles: Array = [
		"viewer", "orchestrator", "engine-core", "renderer", "physics",
		"build", "module", "patch-docs", "admin",
	]
	var policy: Dictionary = host.team_policy()
	_check(bool(policy.get("loaded", false)), "policy_loaded", policy)
	_check(bool(policy.get("valid", false)), "policy_valid", policy)
	_check(String(policy.get("preset", "")) == "godot-engine-team", "policy_preset", policy)
	_check(int(policy.get("role_count", 0)) == expected_roles.size(), "policy_role_count", policy)
	_check(String(policy.get("default_role", "")) == "viewer", "policy_default_viewer", policy)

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
	probe_session_id = session_id
	probe_chat_id = chat_id
	_check(not session_id.is_empty(), "session_present", snapshot)
	_check(not chat_id.is_empty(), "chat_present")
	if session_id.is_empty() or chat_id.is_empty():
		_finish(2)
		return

	# Role boundaries: the engine pack must keep source-writing roles and the
	# build-only role separate, otherwise "let the agent rebuild itself" would
	# silently become an unrestricted edit + shell loop.
	_expect_tools(host, session_id, "viewer",
		["workspace.read", "engine.classdb", "logs.query", "git.status"],
		["engine.build", "workspace.apply_patch", "scene.mutate"])
	_expect_tools(host, session_id, "orchestrator",
		["agent.spawn", "task.plan", "engine.build", "test.run"],
		["workspace.apply_patch", "scene.mutate"])
	_expect_tools(host, session_id, "engine-core",
		["workspace.apply_patch", "engine.build", "test.run", "editor.undo"],
		["scene.mutate", "runtime.command"])
	_expect_tools(host, session_id, "renderer",
		["engine.build", "engine.render", "runtime.capture", "workspace.apply_patch"],
		["scene.mutate"])
	_expect_tools(host, session_id, "physics",
		["engine.build", "physics.query", "physics.mutate", "runtime.capture"],
		["scene.mutate"])
	_expect_tools(host, session_id, "build",
		["engine.build", "engine.relaunch", "test.run", "workspace.read"],
		["workspace.apply_patch", "workspace.batch", "scene.mutate"])
	_expect_tools(host, session_id, "module",
		["engine.build", "engine.settings", "script.run", "project.input", "workspace.apply_patch"],
		["scene.mutate"])
	_expect_tools(host, session_id, "patch-docs",
		["workspace.apply_patch", "workspace.batch", "git.diff"],
		["engine.build", "scene.mutate"])
	_expect_tools(host, session_id, "admin",
		["engine.build", "workspace.apply_patch", "scene.mutate", "runtime.command"],
		[])

	var union_roles: Array = ["build", "patch-docs"]
	var set_union: Dictionary = host.llm_set_roles(chat_id, union_roles)
	_check(bool(set_union.get("ok", false)), "union_set_ok", set_union)
	var union_tools := _tool_names(host, session_id, union_roles)
	_check(union_tools.has("engine.build"), "union_has_engine_build", union_tools)
	_check(union_tools.has("workspace.apply_patch"), "union_has_apply_patch", union_tools)
	_check(not union_tools.has("scene.mutate"), "union_hides_scene_mutate", union_tools)

	var reset_viewer: Dictionary = host.llm_set_roles(chat_id, ["viewer"])
	_check(bool(reset_viewer.get("ok", false)), "reset_viewer", reset_viewer)
	var state: Dictionary = host.llm_state()
	_check(state.get("team_roles", []).size() == 1, "llm_state_team_roles", state)

	# Workbench projection: engine roles must be selectable and the new agent
	# window containers must exist (G156 keeps the same node contract).
	var role_select := _find_control(EditorInterface.get_base_control(), "ChatRoleSelect") as OptionButton
	_check(role_select != null, "workbench_role_select_present")
	if role_select != null:
		_check(role_select.get_item_count() == expected_roles.size(), "workbench_role_count", role_select.get_item_count())
		for name in expected_roles:
			_check(_find_role_index(role_select, String(name)) >= 0, "workbench_has_" + String(name))
		var viewer_index := _find_role_index(role_select, "viewer")
		_check(viewer_index >= 0 and role_select.get_selected() == viewer_index, "workbench_default_viewer")
	var phase_label := _find_control(EditorInterface.get_base_control(), "ChatPhase") as Label
	_check(phase_label != null and not phase_label.text.is_empty(), "workbench_phase_present")
	_check(_find_control(EditorInterface.get_base_control(), "ChatSidebar") != null, "workbench_sidebar_present")
	_check(_find_control(EditorInterface.get_base_control(), "ChatComposer") != null, "workbench_composer_present")

	var reset_build: Dictionary = host.llm_set_roles(chat_id, ["build"])
	_check(bool(reset_build.get("ok", false)), "reset_build", reset_build)

	# Configured runner: config -> dry_run -> start -> status -> log for both
	# pipelines. A real build is a detached child, not a blocking editor call.
	var config := _call_data(host, "engine.build", {"action": "config"}, true)
	var pipelines: Dictionary = config.get("pipelines", {})
	_check(bool(Dictionary(pipelines.get("build", {})).get("ok", false)), "config_build_ok", config)
	_check(bool(Dictionary(pipelines.get("test", {})).get("ok", false)), "config_test_ok", config)

	var preview := _call_data(host, "engine.build", {"action": "start", "pipeline": "build"}, true)
	_check(bool(preview.get("would_start", false)), "build_dry_run_would_start", preview)
	_check(not preview.has("job_id"), "build_dry_run_no_job", preview)

	var build_start := _call_data(host, "engine.build", {"action": "start", "pipeline": "build"})
	var build_job := int(build_start.get("job_id", 0))
	_check(build_job > 0, "build_start_job_id", build_start)
	_check(not String(build_start.get("log_path", "")).is_empty(), "build_start_log_path", build_start)
	var build_status: Dictionary = {}
	if build_job > 0:
		build_status = await _wait_job(host, build_job)
	_check(String(build_status.get("status", "")) == "ok", "build_status_ok", build_status)
	_check(int(build_status.get("exit_code", -1)) == 0, "build_exit_zero", build_status)
	var build_log := _call_data(host, "engine.build", {"action": "log", "job_id": build_job, "max_lines": 20}, true)
	_check(String(build_log.get("log", "")).contains("G155_BUILD_OK"), "build_log_marker", build_log)
	_check(bool(build_log.get("truncated", true)) == false, "build_log_not_truncated", build_log)

	var test_start := _call_data(host, "engine.build", {"action": "start", "pipeline": "test"})
	var test_job := int(test_start.get("job_id", 0))
	_check(test_job > 0, "test_start_job_id", test_start)
	var test_status: Dictionary = {}
	if test_job > 0:
		test_status = await _wait_job(host, test_job)
	_check(String(test_status.get("status", "")) == "ok", "test_status_ok", test_status)
	_check(int(test_status.get("exit_code", -1)) == 0, "test_exit_zero", test_status)
	var test_log := _call_data(host, "engine.build", {"action": "log", "job_id": test_job, "max_lines": 20}, true)
	_check(String(test_log.get("log", "")).contains("G155_TEST_OK"), "test_log_marker", test_log)

	# Cancellation: a long sleep must be killed by taskkill /T /F (Windows) or
	# OS.kill, and the job must report cancelled rather than a stale running.
	_write_engine_config(["D:/Dev/Python315/python.exe", "-c", "import time; time.sleep(30)"])
	var long_start := _call_data(host, "engine.build", {"action": "start", "pipeline": "build"})
	var long_job := int(long_start.get("job_id", 0))
	_check(long_job > 0, "cancel_start_job_id", long_start)
	var running_seen := false
	if long_job > 0:
		for i in range(100):
			await get_tree().process_frame
			await get_tree().create_timer(0.05).timeout
			var st := _call_data(host, "engine.build", {"action": "status", "job_id": long_job}, true)
			if String(st.get("status", "")) == "running":
				running_seen = true
				break
	_check(running_seen, "cancel_job_running_before_cancel")
	var cancelled := _call_data(host, "engine.build", {"action": "cancel", "job_id": long_job})
	_check(bool(cancelled.get("cancelled", false)), "cancel_reports_cancelled", cancelled)
	_check(String(cancelled.get("status", "")) == "cancelled", "cancel_status_cancelled", cancelled)

	await _capture_if_requested()
	_finish(0)
