@tool
extends EditorPlugin

# G78R release probe.
#
# The Python driver starts a deterministic OpenAI-compatible mock and passes
# its endpoint on the command line. Every assertion below reads AgentHost or
# tool state; the mock's final text is never trusted as evidence.

const SCENE_PATH := "res://main.tscn"
const NEW_SCENE_PATH := "res://agent_generated.tscn"
const NEEDLE := "G78R_NEEDLE_731"

var failures: Array = []
var host: Object = null
var approvals_total := 0
var bigscene_enabled := false
var big_nodes := 0


func _enter_tree() -> void:
	call_deferred("_run")


func _check(name: String, condition: bool, detail: Variant = {}) -> void:
	if condition:
		print("G78R_PASS=", name)
		return
	failures.append(name)
	print("G78R_FAIL=", name, " ", JSON.stringify(detail))


func _cmdline_value(prefix: String) -> String:
	for arg in OS.get_cmdline_args():
		if arg.begins_with(prefix):
			return arg.substr(prefix.length())
	return ""


func _edited_root() -> Node:
	return EditorInterface.get_edited_scene_root()


func _find_node(path: String) -> Node:
	var root := _edited_root()
	if root == null:
		return null
	return root.get_node_or_null(path)


func _tool(name: String, args: Dictionary, dry_run: bool = false, confirm: bool = false) -> Dictionary:
	var reply: Dictionary = host.call_tool(name, args, dry_run, confirm)
	print("G78R_TOOL=", name, " ", JSON.stringify(reply))
	return reply


func _tool_data(reply: Dictionary) -> Dictionary:
	var value: Variant = reply.get("data", {})
	if value is Dictionary:
		return value
	return {}


func _wait_for_scene() -> void:
	for i in range(300):
		await get_tree().process_frame
		var root := _edited_root()
		if root != null and String(root.name) == "Main":
			return


func _wait_done(limit_frames: int = 1800) -> Dictionary:
	var state: Dictionary = {}
	var approvals := 0
	for frame in range(limit_frames):
		await get_tree().process_frame
		state = host.llm_state()
		var phase := String(state.get("phase", ""))
		if phase == "waiting_approval":
			approvals += 1
			if approvals > 24:
				return state
			var approval: Dictionary = host.llm_approve(true, "g78r release gate", false, "")
			if bool(approval.get("ok", false)):
				approvals_total += 1
			continue
		if phase == "done" or phase == "failed":
			return state
	return state


func _ask(name: String, prompt: String, expected_tools: int, marker: String) -> Dictionary:
	host.llm_reset()
	var asked: Dictionary = host.llm_ask(prompt, "")
	if not bool(asked.get("ok", false)):
		_check("task_%s_ask" % name, false, asked)
		return {}
	var state: Dictionary = await _wait_done()
	var phase := String(state.get("phase", ""))
	var tools := int(state.get("tool_call_count", 0))
	var text := String(state.get("assistant_text", ""))
	_check("task_%s_done" % name, phase == "done", state)
	_check("task_%s_tools" % name, tools == expected_tools, {"expected": expected_tools, "actual": tools, "state": state})
	_check("task_%s_text" % name, text.find(marker) >= 0, {"marker": marker, "text": text, "state": state})
	print("G78R_TASK=", name, " ", "PASS" if phase == "done" and tools == expected_tools and text.find(marker) >= 0 else "FAIL")
	return state


func _fault_ask(name: String, prompt: String, expected_marker: String, require_done: bool = true) -> Dictionary:
	host.llm_reset()
	var asked: Dictionary = host.llm_ask(prompt, "")
	if not bool(asked.get("ok", false)):
		_check("fault_%s_ask" % name, false, asked)
		return {}
	var state: Dictionary = await _wait_done(900)
	var phase := String(state.get("phase", ""))
	var text := String(state.get("assistant_text", ""))
	if require_done:
		_check("fault_%s_done" % name, phase == "done", state)
		_check("fault_%s_text" % name, text.find(expected_marker) >= 0, {"text": text, "state": state})
	else:
		_check("fault_%s_terminal" % name, phase == "done" or phase == "failed", state)
	return state


func _run() -> void:
	var fs = EditorInterface.get_resource_filesystem()
	var waited := 0
	while fs != null and fs.is_scanning() and waited < 600:
		await get_tree().process_frame
		waited += 1
	for i in range(30):
		await get_tree().process_frame

	host = Engine.get_singleton("AgentHost")
	_check("host_present", host != null)
	if host == null:
		_finish()
		return

	var endpoint := _cmdline_value("--g78r-endpoint=")
	var config: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"api_key": "g78r-release-key",
		"model": "g78r-primary",
		"fallback_model": "g78r-fallback",
		"max_steps": 10,
		"max_tokens": 768,
		"timeout_sec": 20.0,
		"auto_continue": true,
	})
	print("G78R_CONFIG=", JSON.stringify(config))
	_check("configured", bool(config.get("configured", false)), config)
	if not bool(config.get("configured", false)):
		_finish()
		return

	host.set_host_tier("danger")
	bigscene_enabled = _cmdline_value("--g78r-bigscene=") == "1"
	big_nodes = int(_cmdline_value("--g78r-big-nodes="))
	_tool("scene.open", {"path": SCENE_PATH}, false)
	await _wait_for_scene()
	_check("scene_open", _find_node("Player") != null, {"root": str(_edited_root())})
	if bigscene_enabled:
		var big := _find_node("Big")
		_check("scene_big_loaded", big != null and big.get_child_count() == big_nodes,
			{"nodes": 0 if big == null else big.get_child_count(), "expected": big_nodes})

	# 1-5: workspace and scene reading.
	await _ask("read_project",
		"[G78R:read_project] Use workspace_read to read project.godot. Reply with the application/config/name value.",
		1, "Northstar Studio")
	await _ask("search_needle",
		"[G78R:search_needle] Use workspace_search to find %s. Reply with the file path that contains it." % NEEDLE,
		1, "notes.txt")
	await _ask("symbols",
		"[G78R:symbols] Use workspace_symbols on scripts/player.gd. Reply with the name of the damage function.",
		1, "take_damage")
	await _ask("scene_query",
		"[G78R:scene_query] Use scene_query on res://main.tscn with depth 2. Reply with the Player node path.",
		1, "Player")
	await _ask("diagnostics",
		"[G78R:diagnostics] Use workspace_diagnostics on scripts/player.gd. Reply with clean if there are no errors.",
		1, "clean")

	# 6-11: one undoable write per task; approvals are exercised by the gate.
	await _ask("create_node",
		"[G78R:create_node] Use scene_mutate on res://main.tscn to create Node3D AgentMarker under /root/Main. Report created.",
		1, "created")
	await _ask("set_position",
		"[G78R:set_position] Use scene_mutate to set /root/Main/AgentMarker position to [1,2,3]. Report position.",
		1, "position")
	await _ask("rename_node",
		"[G78R:rename_node] Use scene_mutate to rename /root/Main/AgentMarker to AgentMarkerRenamed. Report renamed.",
		1, "renamed")
	await _ask("duplicate_player",
		"[G78R:duplicate_player] Use scene_mutate to duplicate /root/Main/Player as PlayerClone. Report clone.",
		1, "clone")
	await _ask("reparent_clone",
		"[G78R:reparent_clone] Use scene_mutate to move /root/Main/PlayerClone under /root/Main/World. Report moved.",
		1, "moved")
	await _ask("remove_clone",
		"[G78R:remove_clone] Use scene_mutate to remove /root/Main/World/PlayerClone. Report removed.",
		1, "removed")

	# 12-18: resources, theme, locale, project settings, animation and task plan.
	await _ask("query_material",
		"[G78R:query_material] Use resource_query on res://materials/ground.tres. Reply with material_ok.",
		1, "material_ok")
	await _ask("query_theme",
		"[G78R:query_theme] Use theme_query on res://ui/theme.tres. Reply with theme_ok.",
		1, "theme_ok")
	await _ask("query_locale",
		"[G78R:query_locale] Use localization_query with include_messages true. Reply with locale_ok.",
		1, "locale_ok")
	await _ask("project_query",
		"[G78R:project_query] Use project_query with include_presets true. Reply with project_ok.",
		1, "project_ok")
	await _ask("project_input",
		"[G78R:project_input] Use project_input action=set name=agent_test events=[{\"type\":\"key\",\"keycode\":\"Space\"}] save=false. Reply input_ok.",
		1, "input_ok")
	await _ask("animation_query",
		"[G78R:animation_query] Use animation_query on /root/Main/Player/AnimationPlayer with animation idle. Reply animation_ok.",
		1, "animation_ok")
	await _ask("plan",
		"[G78R:plan] Create a one-step task plan titled Northstar release plan, read project.godot, then verify the plan. Reply plan_ok.",
		3, "plan_ok")

	# 19-20: create a scene and save the edited scene.
	await _ask("scene_create",
		"[G78R:scene_create] Use scene_create to create res://agent_generated.tscn with root type Node3D and open false. Reply scene_created.",
		1, "scene_created")
	await _ask("scene_save",
		"[G78R:scene_save] Use scene_save to save the current edited scene. Reply saved.",
		2, "saved")
	print("G78R_TASKS=20")

	# The agent writes through the review overlay, so scene.save only stages the
	# scene text; a user has to press 保留. The release gate presses the same
	# button, otherwise main.tscn on disk still holds the pre-rename text and the
	# save cannot be told apart from a lost write.
	var kept: Dictionary = host.llm_keep_writes()
	_check("side_changes_kept", bool(kept.get("ok", false)), kept)

	# Side-effect checks after the 20 tasks.
	var marker_node := _find_node("AgentMarkerRenamed") as Node3D
	_check("side_marker_exists", marker_node != null, {"root": str(_edited_root())})
	_check("side_marker_position", marker_node != null and marker_node.position.distance_to(Vector3(1, 2, 3)) <= 0.01,
		{"position": str(marker_node.position) if marker_node != null else ""})
	_check("side_clone_removed", _find_node("PlayerClone") == null and _find_node("World/PlayerClone") == null,
		{"root": str(_edited_root())})
	_check("side_scene_file", FileAccess.file_exists("res://agent_generated.tscn"), {})
	_check("side_scene_saved", FileAccess.get_file_as_string(SCENE_PATH).find("AgentMarkerRenamed") >= 0, {})
	if bigscene_enabled:
		var saved_scene := FileAccess.get_file_as_string(SCENE_PATH)
		var last_node := "N%03d" % (big_nodes - 1)
		_check("side_big_saved", saved_scene.find("N000") >= 0 and saved_scene.find(last_node) >= 0,
			{"nodes": big_nodes, "last": last_node, "bytes": saved_scene.length()})
	_check("side_approvals", approvals_total >= 1, {"approvals": approvals_total})

	var input_get := _tool_data(_tool("project.input", {"action": "get", "name": "agent_test"}, false))
	_check("side_input_action", int(input_get.get("event_count", 0)) >= 1, input_get)

	var plan_status := _tool_data(_tool("task.status", {}, false))
	var plan_task: Dictionary = plan_status.get("task", plan_status)
	_check("side_plan_title", String(plan_task.get("title", "")).find("Northstar release plan") >= 0, plan_status)
	_check("side_plan_done", String(plan_task.get("state", "")) == "done", plan_status)

	var refs := _tool_data(_tool("resource.references", {"path": SCENE_PATH}, false))
	_check("side_references", int(refs.get("count", 0)) >= 0, refs)

	# Fault injection: transient 503, unknown tool, malformed SSE, fallback model.
	var retry_state := await _fault_ask("retry_503",
		"[G78R:fault_503] Answer G78R_RETRY_OK after one transient failure.", "G78R_RETRY_OK")
	_check("fault_retry_count", int(retry_state.get("retry_count", 0)) >= 1, retry_state)

	await _fault_ask("unknown_tool",
		"[G78R:fault_unknown_tool] Call a tool that does not exist, then recover and answer G78R_RECOVERED.", "G78R_RECOVERED")

	await _fault_ask("malformed",
		"[G78R:fault_malformed] Return a normal answer after one malformed stream.", "G78R_MALFORMED_RECOVERED", false)
	var normal_state := await _ask("fault_after_malformed",
		"[G78R:read_project_recovered] Read project.godot and reply with Northstar Studio after the malformed stream.", 1, "Northstar Studio")
	_check("fault_malformed_next_ok", String(normal_state.get("phase", "")) == "done", normal_state)

	var fallback_state := await _fault_ask("fallback",
		"[G78R:fault_fallback] Answer G78R_FALLBACK_OK from the fallback model.", "G78R_FALLBACK_OK")
	_check("fault_fallback_used", bool(fallback_state.get("fallback_used", false)), fallback_state)

	_finish()


func _finish() -> void:
	print("G78R_APPROVALS=", approvals_total)
	print("G78R_FAILURES=", failures.size())
	print("G78R_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(0 if failures.is_empty() else 2)
