@tool
extends EditorPlugin

# Real-model acceptance probe.
#
# The endpoint/key/model arrive through environment variables so a caller can
# run this fixture without putting a key on the command line:
#   REAL_MODEL_ENDPOINT, REAL_MODEL_API_KEY, REAL_MODEL_NAME
#
# Every assertion is made through AgentHost/scene state, not from the model's
# own claim. The fixture is copied to a temp directory by real_model_e2e.py.

const SCENE_PATH := "res://main_scene.tscn"
const PROJECT_MARKER := "Real Model Fixture"
const GAME_SCENE := "res://mini_game/main.tscn"
const GAME_SCRIPT := "res://mini_game/main.gd"
const GAME_READY := "MINI_READY"
const GAME_SHOT := "user://agent/shots/g276-game.png"

var failures: Array = []
var host: Object = null
var needle := "ORANGE_" + "LANTERN_42"
var vision_enabled := OS.get_environment("REAL_MODEL_VISION") == "1"
var overlay_enabled := OS.get_environment("REAL_MODEL_OVERLAY") == "1"
var generate_enabled := OS.get_environment("REAL_MODEL_GENERATE") == "1"
var game_enabled := OS.get_environment("REAL_MODEL_GAME") == "1"
var bigscene_enabled := OS.get_environment("REAL_MODEL_BIGSCENE") == "1"
var team_enabled := OS.get_environment("REAL_MODEL_TEAM") == "1"
var big_nodes := int(OS.get_environment("REAL_MODEL_BIG_NODES"))
var trace_enabled := OS.get_environment("REAL_MODEL_TRACE") == "1"
var diag_enabled := OS.get_environment("REAL_MODEL_DIAG") == "1"
var diag_file: FileAccess = null


func _diag(message: String) -> void:
	if not diag_enabled:
		return
	if diag_file == null:
		# One file per editor process: a killed run must not leave a stale log
		# from the previous run in the shared slot, and a long stress loop must
		# still be able to attribute the tail to the exact process.
		diag_file = FileAccess.open("user://probe_diag_%d.log" % OS.get_process_id(), FileAccess.WRITE)
		if diag_file == null:
			print("REAL_DIAG_FAIL=", FileAccess.get_open_error())
			return
	if diag_file != null:
		diag_file.store_line("%d %s" % [Time.get_ticks_msec(), message])
		diag_file.flush()


func _enter_tree() -> void:
	_diag("enter_tree")
	call_deferred("_run")


func _notification(what: int) -> void:
	if what == NOTIFICATION_WM_CLOSE_REQUEST or what == NOTIFICATION_EXIT_TREE:
		_diag("notify %d" % what)
		print("REAL_NOTIFY=", what)


func _check(name: String, condition: bool, detail: Variant = {}) -> void:
	if condition:
		print("REAL_CHECK=", name, " PASS")
		return
	failures.append(name)
	print("REAL_CHECK=", name, " FAIL ", JSON.stringify(detail))


func _has_chinese(text: String) -> bool:
	for i in range(text.length()):
		var code := text.unicode_at(i)
		if code >= 0x4E00 and code <= 0x9FFF:
			return true
	return false


func _wait_done(name: String, limit_ms: int = 120000, auto_approve: bool = false) -> Dictionary:
	var deadline := Time.get_ticks_msec() + limit_ms
	var started := Time.get_ticks_msec()
	var last_trace := 0
	var frames := 0
	var state: Dictionary = {}
	var approved_calls := {}
	_diag("wait_begin %s" % name)
	while Time.get_ticks_msec() < deadline:
		await get_tree().process_frame
		frames += 1
		var sampled := frames % 6 == 0
		if sampled:
			_diag("state_begin %s t=%d" % [name, Time.get_ticks_msec() - started])
		state = host.llm_state()
		if sampled:
			_diag("state_done %s phase=%s status=%s" % [name, state.get("phase", ""), state.get("status", "")])
		var phase := String(state.get("phase", ""))
		var pending: Dictionary = state.get("pending_approval", {})
		var pending_id := String(pending.get("call_id", ""))
		if auto_approve and phase == "waiting_approval" and not pending_id.is_empty() and not approved_calls.has(pending_id) and approved_calls.size() < 4:
			# Generation uses scene_save, which is intentionally confirmation-gated.
			# Approve the pending call, then let the model continue.
			var approval: Dictionary = host.llm_approve(true, "real model generation test")
			_diag("auto_approve %s %s" % [name, JSON.stringify(approval)])
			print("REAL_APPROVE=", name, " ", JSON.stringify(approval))
			approved_calls[pending_id] = true
			continue
		if trace_enabled and Time.get_ticks_msec() - last_trace >= 1000:
			last_trace = Time.get_ticks_msec()
			print("REAL_WAIT=", name, " t=", last_trace - started, "ms phase=", phase,
					" status=", String(state.get("status", "")))
		if phase == "done" or phase == "failed":
			_diag("wait_end %s phase=%s state=%s" % [name, phase, JSON.stringify(state)])
			return state
	_diag("wait_timeout %s state=%s" % [name, JSON.stringify(state)])
	return state


func _ask(name: String, prompt: String, auto_approve: bool = false) -> Dictionary:
	_diag("ask_begin %s" % name)
	if trace_enabled:
		print("REAL_STEP=reset_begin ", name)
	host.llm_reset()
	_diag("reset_done %s" % name)
	if trace_enabled:
		print("REAL_STEP=reset_done ", name)
	var asked: Dictionary = host.llm_ask(prompt, "")
	_diag("ask_return %s %s" % [name, JSON.stringify(asked)])
	print("REAL_ASK=", name, " ", JSON.stringify(asked))
	if not bool(asked.get("ok", false)):
		return {}
	var state: Dictionary = await _wait_done(name, 120000, auto_approve)
	var compact := {
		"phase": state.get("phase", ""),
		"status": state.get("status", ""),
		"tool_calls": state.get("tool_call_count", 0),
		"retry_count": state.get("retry_count", 0),
		"text": state.get("assistant_text", ""),
		"error": state.get("last_error", ""),
	}
	_diag("case_done %s %s" % [name, JSON.stringify(compact)])
	print("REAL_CASE=", name, " STATE=", JSON.stringify(compact))
	return state


func _tool(name: String, args: Dictionary, dry_run: bool = true) -> Dictionary:
	var reply: Dictionary = host.call_tool(name, args, dry_run, false)
	print("REAL_TOOL=", name, " ", JSON.stringify(reply))
	return reply


func _tool_confirm(name: String, args: Dictionary) -> Dictionary:
	var reply: Dictionary = host.call_tool(name, args, false, true)
	print("REAL_TOOL_CONFIRM=", name, " ", JSON.stringify(reply))
	return reply


func _capture_scene(path: String, space: String) -> bool:
	if DisplayServer.get_name() == "headless":
		return false
	DirAccess.make_dir_recursive_absolute(ProjectSettings.globalize_path("user://agent/shots"))
	_tool("editor.view", {"action": "main_screen", "name": "3D" if space == "3d" else "2D"}, false)
	_tool("editor.view", {"action": "focus"}, false)
	for i in range(3):
		await get_tree().process_frame
	var shot := _tool("editor.view", {
		"action": "screenshot",
		"space": space,
		"view": "current",
		"save_to": path,
		"max_width": 800,
	}, false)
	print("REAL_SHOT=", path, " ", JSON.stringify(shot))
	return FileAccess.file_exists(path)


func _edited_root() -> Node:
	return EditorInterface.get_edited_scene_root()


func _find_node(path: String) -> Node:
	var root := _edited_root()
	if root == null:
		return null
	return root.get_node_or_null(path)


func _big_child_count() -> int:
	var big := _find_node("Big")
	return -1 if big == null else big.get_child_count()


func _wait_for_scene() -> void:
	for i in range(240):
		await get_tree().process_frame
		var root := _edited_root()
		if root != null and String(root.name) == "Main":
			return


func _run() -> void:
	_diag("run_begin")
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

	var endpoint := OS.get_environment("REAL_MODEL_ENDPOINT").strip_edges()
	var api_key := OS.get_environment("REAL_MODEL_API_KEY").strip_edges()
	var model := OS.get_environment("REAL_MODEL_NAME").strip_edges()
	var routes: Dictionary = {}
	for key in ["plan", "execute", "vision"]:
		var routed := OS.get_environment("REAL_MODEL_ROUTE_" + key.to_upper()).strip_edges()
		if routed != "":
			routes[key] = routed
	var options: Dictionary = {
		"endpoint": endpoint,
		"api_key": api_key,
		"model": model,
		"max_steps": 14,
		"max_tokens": 2400,
		"timeout_sec": 90.0,
		"auto_continue": true,
		"vision_mode": "always",
		"max_images_per_step": 2,
	}
	if not routes.is_empty():
		options["model_routes"] = routes
	var config: Dictionary = host.llm_configure(options)
	print("REAL_CONFIG=", JSON.stringify(config))
	_check("configured", bool(config.get("configured", false)), config)
	if not bool(config.get("configured", false)):
		_finish()
		return

	# Put the fixture in a known open scene and 3D screen. The tasks still have
	# to open/inspect it themselves, but this removes editor-startup races.
	_tool("scene.open", {"path": SCENE_PATH}, false)
	await _wait_for_scene()
	_tool("editor.view", {"action": "main_screen", "name": "3D"}, false)

	# 1. Read a file and report an exact value.
	var read_state := await _ask(
		"read_project",
		"Use the workspace.read tool to read project.godot. Reply with the exact application/config/name value. Do not guess."
	)
	var read_text := String(read_state.get("assistant_text", ""))
	_check("read_done", String(read_state.get("phase", "")) == "done", read_state)
	_check("read_tools", int(read_state.get("tool_call_count", 0)) >= 1, read_state)
	_check("read_answer", read_text.find(PROJECT_MARKER) >= 0, read_state)

	# 2. Search for a uniquely named needle; the probe source splits the
	# literal so only notes.txt is a contiguous match on disk.
	var search_state := await _ask(
		"search_needle",
		"Use the workspace.search tool to find %s. Reply with the file path that contains it." % needle
	)
	var search_text := String(search_state.get("assistant_text", ""))
	_check("search_done", String(search_state.get("phase", "")) == "done", search_state)
	_check("search_tools", int(search_state.get("tool_call_count", 0)) >= 1, search_state)
	_check("search_answer", search_text.find("notes.txt") >= 0, search_state)

	# 3. Read a PackedScene tree.
	var query_state := await _ask(
		"query_scene",
		"Use the scene.query tool on %s with depth 1. Reply with the root and child node names." % SCENE_PATH
	)
	var query_text := String(query_state.get("assistant_text", ""))
	_check("query_done", String(query_state.get("phase", "")) == "done", query_state)
	_check("query_tools", int(query_state.get("tool_call_count", 0)) >= 1, query_state)
	_check("query_answer", query_text.find("Main") >= 0 and query_text.find("Box") >= 0, query_state)

	# 4. Write a node, verify it through the live tree, then undo.
	var create_state := await _ask(
		"create_node",
		"Open %s with scene.open. Then call scene.mutate with scene_path %s and operations [{\"op\":\"create\",\"parent\":\"/root/Main\",\"name\":\"AgentProbe\",\"type\":\"Node3D\"}]. Then call scene.query on the edited scene (do not pass scene_path) with depth 2 and report whether AgentProbe exists. Do not call scene.save."
		% [SCENE_PATH, SCENE_PATH],
		true
	)
	var create_text := String(create_state.get("assistant_text", ""))
	var created := _find_node("AgentProbe")
	_check("create_done", String(create_state.get("phase", "")) == "done", create_state)
	_check("create_tools", int(create_state.get("tool_call_count", 0)) >= 3, create_state)
	_check("create_live_node", created is Node3D, {"node": str(created)})
	_check("create_answer", create_text.find("AgentProbe") >= 0, create_state)
	_tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": false}, false)
	await get_tree().process_frame
	_check("create_undo_removed", _find_node("AgentProbe") == null, {"root": str(_edited_root())})

	# 5. The probe selects the Box so the model only has to make the one
	# deterministic gizmo call. Selection itself is covered by G97. A tight
	# step budget keeps a model that wants to "verify" from stacking rotations.
	_tool("editor.selection", {"paths": ["/root/Main/Box"]}, false)
	host.llm_configure({"max_steps": 4})
	var rotate_state := await _ask(
		"rotate_box",
		"If editor.view is not loaded yet, call tool_search for editor.view first. Then call editor.view once with action=rotate axis=x rotation_degrees=30. Do not call any other tool, save or undo. After the call, reply with exactly 30 and nothing else.",
		true
	)
	host.llm_configure({"max_steps": 14})
	var rotate_text := String(rotate_state.get("assistant_text", ""))
	var box := _find_node("Box") as Node3D
	var box_rotation := 999.0 if box == null else box.rotation_degrees.x
	_check("rotate_done", String(rotate_state.get("phase", "")) == "done", rotate_state)
	_check("rotate_tools", int(rotate_state.get("tool_call_count", 0)) >= 1, rotate_state)
	_check("rotate_applied", box != null and abs(abs(box_rotation) - 30.0) <= 2.0, {"x": box_rotation, "state": rotate_state})
	_check("rotate_answer", rotate_text.is_empty() or rotate_text.find("30") >= 0, rotate_state)
	_tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": false}, false)
	await get_tree().process_frame
	box = _find_node("Box") as Node3D
	_check("rotate_undo_restored", box != null and abs(box.rotation_degrees.x) <= 0.5, {"box": str(box), "x": box.rotation_degrees.x if box != null else 999.0})

	# 6. Long-horizon: one multi-operation mutation, live verification, undo.
	var long_state := await _ask(
		"long_horizon",
		"Open %s. Call scene.mutate once with scene_path %s and operations [{\"op\":\"create\",\"parent\":\"/root/Main\",\"name\":\"AgentRoot\",\"type\":\"Node3D\",\"properties\":{\"position\":[1,2,3]}},{\"op\":\"create\",\"parent\":\"/root/Main\",\"name\":\"AgentChild\",\"type\":\"Node3D\",\"properties\":{\"position\":[-1,0,2]}}]. Then query the edited scene at depth 2 and report both node paths. Do not call scene.save."
		% [SCENE_PATH, SCENE_PATH],
		true
	)
	var long_text := String(long_state.get("assistant_text", ""))
	var agent_root := _find_node("AgentRoot") as Node3D
	var agent_child := _find_node("AgentChild") as Node3D
	_check("long_done", String(long_state.get("phase", "")) == "done", long_state)
	_check("long_tools", int(long_state.get("tool_call_count", 0)) >= 3, long_state)
	_check("long_root", agent_root != null and agent_root.position.distance_to(Vector3(1, 2, 3)) <= 0.01, {"node": str(agent_root), "position": str(agent_root.position) if agent_root != null else ""})
	_check("long_child", agent_child != null and agent_child.position.distance_to(Vector3(-1, 0, 2)) <= 0.01, {"node": str(agent_child), "position": str(agent_child.position) if agent_child != null else ""})
	_check("long_answer", long_text.find("AgentRoot") >= 0 and long_text.find("AgentChild") >= 0, long_state)
	_tool("editor.undo", {"mode": "undo", "steps": 1, "agent_only": false}, false)
	await get_tree().process_frame
	_check("long_undo_removed", _find_node("AgentRoot") == null and _find_node("AgentChild") == null, {"root": str(_edited_root())})

	# 7. Chinese conversation without tools. The system prompt promises a
	# Simplified-Chinese answer; verify the model actually follows it instead of
	# only checking tool tasks.
	host.llm_configure({"max_steps": 4})
	var chat_state := await _ask(
		"chat_chinese",
		"请用简体中文回答一句话：你能用中文和我对话吗？不要调用任何工具。"
	)
	var chat_text := String(chat_state.get("assistant_text", ""))
	_check("chat_done", String(chat_state.get("phase", "")) == "done", chat_state)
	_check("chat_no_tools", int(chat_state.get("tool_call_count", 0)) == 0, chat_state)
	_check("chat_chinese", _has_chinese(chat_text), chat_state)

	# 8. Big scene: 400 N-prefixed siblings plus Target_237. The model must
	# tolerate the large scene.query payload; the probe counts children directly.
	if bigscene_enabled:
		host.llm_configure({"max_steps": 6})
		var big_state := await _ask(
			"big_count",
			"Call scene.query once with root=/root/Main/Big and depth=1. Reply with the children_count value of /root/Main/Big. Do not list the nodes."
		)
		var big_text := String(big_state.get("assistant_text", ""))
		var actual_big := _big_child_count()
		_check("big_done", String(big_state.get("phase", "")) == "done", big_state)
		_check("big_tools", int(big_state.get("tool_call_count", 0)) >= 1, big_state)
		_check("big_children_count", actual_big == big_nodes + 1,
				{"actual": actual_big, "expected": big_nodes + 1})
		_check("big_answer", big_text.find(str(actual_big)) >= 0, big_state)
		host.llm_configure({"max_steps": 14})

	# 9. Opt-in vision task: the model must request a real screenshot, then
	# answer from the attached image. It deliberately does not pass
	# include_image: the LLM loop must opt the screenshot into image mode on its
	# own when vision is enabled. The material on Box is deliberately red so the
	# answer is checkable without trusting self-report.
	if vision_enabled:
		_tool("editor.selection", {"paths": ["/root/Main/Box"]}, false)
		_tool("editor.view", {"action": "focus"}, false)
		host.llm_configure({"max_steps": 4})
		var vision_state := await _ask(
			"vision_box",
			"Call editor.view once with action=screenshot, space=3d, view=current, save_to=user://agent/shots/real-vision.png, max_width=640. Then look at the attached image and reply with the color of the Box as one word. Do not call any other tool."
		)
		var vision_text := String(vision_state.get("assistant_text", "")).to_lower()
		_check("vision_done", String(vision_state.get("phase", "")) == "done", vision_state)
		_check("vision_tools", int(vision_state.get("tool_call_count", 0)) >= 1, vision_state)
		_check("vision_image_sent", int(vision_state.get("images_sent", 0)) >= 1, vision_state)
		_check("vision_no_drop", int(vision_state.get("images_dropped", 0)) == 0, vision_state)
		_check("vision_screenshot", FileAccess.file_exists("user://agent/shots/real-vision.png"), vision_state)
		_check("vision_answer", vision_text.find("red") >= 0 or vision_text.find("红") >= 0, vision_state)

	# 9b. Opt-in overlay task: a real model writes one of two boxes, then
	# screenshots. The loop must automatically project the last written node on
	# the model copy; the model must answer which side carries the blue box.
	if overlay_enabled:
		var setup: Dictionary = host.call_tool("scene.mutate", {
			"operations": [
				{
					"op": "create",
					"parent": "/root/Main",
					"type": "CSGBox3D",
					"name": "AgentOverlayLeft",
					"properties": {"position": [-2.0, 0.5, 0.0], "size": [1.0, 1.0, 1.0]},
				},
				{
					"op": "create",
					"parent": "/root/Main",
					"type": "CSGBox3D",
					"name": "AgentOverlayRight",
					"properties": {"position": [2.0, 0.5, 0.0], "size": [1.0, 1.0, 1.0]},
				},
			],
		}, false, true)
		print("REAL_TOOL=scene.mutate ", JSON.stringify(setup))
		_check("overlay_setup", bool(setup.get("ok", false)), setup)
		_tool("editor.selection", {
			"paths": ["/root/Main/AgentOverlayLeft", "/root/Main/AgentOverlayRight"],
		}, false)
		_tool("editor.view", {"action": "focus"}, false)
		for i in range(12):
			await get_tree().process_frame
		host.llm_configure({"max_steps": 5})
		var overlay_state := await _ask(
			"overlay_box",
			"Use scene.mutate exactly once with operations [{\"op\":\"set\",\"node\":\"/root/Main/AgentOverlayRight\",\"properties\":{\"position\":[2.0,0.6,0.0]}}]. Then call editor.view exactly once with action=screenshot, space=3d, view=current, save_to=user://agent/shots/real-overlay.png, max_width=640. Do not call any other tool. Then look at the attached image and answer: 被蓝色半透明框标出的方块在左侧还是右侧？只回答：左、右或没有。"
		)
		var overlay_text := String(overlay_state.get("assistant_text", "")).to_lower()
		_check("overlay_done", String(overlay_state.get("phase", "")) == "done", overlay_state)
		_check("overlay_tools", int(overlay_state.get("tool_call_count", 0)) >= 2, overlay_state)
		_check("overlay_image_sent", int(overlay_state.get("images_sent", 0)) >= 1, overlay_state)
		_check("overlay_screenshot", FileAccess.file_exists("user://agent/shots/real-overlay.png"), overlay_state)
		var overlay_boxes_seen := false
		for message_value in host.llm_history():
			if typeof(message_value) != TYPE_DICTIONARY:
				continue
			var message: Dictionary = message_value
			if String(message.get("role", "")) != "tool":
				continue
			var content := String(message.get("content", ""))
			if content.find("\"agent_boxes\":1") >= 0 and \
					content.find("/root/Main/AgentOverlayRight") >= 0:
				overlay_boxes_seen = true
				break
		_check("overlay_agent_boxes", overlay_boxes_seen, host.llm_history())
		_check("overlay_answer", overlay_text.find("右") >= 0, overlay_state)

	# 10. Team dispatch: the parent must use the compact catalog, spawn a real
	# designer child, wait for it, and quote the child's independently-read
	# project name. The probe checks the persisted team history and the child's
	# own recent tools, not the parent's self-report.
	if team_enabled:
		# Enable the team policy only for this case so the seven base cases keep
		# exercising the parent's direct tools under no policy.
		DirAccess.make_dir_recursive_absolute(ProjectSettings.globalize_path("res://.agent"))
		var policy_file := FileAccess.open("res://.agent/team_policy.json", FileAccess.WRITE)
		if policy_file != null:
			policy_file.store_string("{\n  \"version\": 1,\n  \"preset\": \"godot-game-team\",\n  \"default_role\": \"orchestrator\"\n}\n")
			policy_file.close()
		var policy_state: Dictionary = host.team_policy_reload()
		_check("team_policy_loaded", bool(policy_state.get("loaded", policy_state.get("policy_loaded", false))), policy_state)
		host.llm_configure({"max_steps": 18})
		var team_state := await _ask(
			"team_dispatch",
			"Use agent_team action=catalog first. Then call agent_team action=spawn exactly once with tasks=[{\"role\":\"designer\",\"task\":\"Read project.godot with workspace_read, then report the exact application/config/name value in your final answer. Do not edit anything.\"}] and max_steps=4. Use the spawned child_id with agent.wait until done=true; do not call workspace_read yourself and do not spawn any other role. As soon as done=true, stop calling every tool and reply immediately with the exact project name from the member report and the child_id."
		)
		var team_text := String(team_state.get("assistant_text", ""))
		var parent_tools: Array = team_state.get("recent_tool_calls", [])
		var saw_team_tool := false
		for call in parent_tools:
			if typeof(call) == TYPE_DICTIONARY and String(call.get("name", "")) == "agent.team":
				saw_team_tool = true
				break
		_check("team_done", String(team_state.get("phase", "")) == "done", team_state)
		_check("team_parent_tool", saw_team_tool, parent_tools)
		_check("team_answer", team_text.find(PROJECT_MARKER) >= 0, team_state)
		var roster: Dictionary = host.llm_team_roster("")
		var history: Array = roster.get("history", [])
		var designer_task: Dictionary = {}
		for i in range(history.size()):
			if typeof(history[i]) != TYPE_DICTIONARY:
				continue
			if String(history[i].get("role", "")) == "designer":
				designer_task = history[i]
				break
		_check("team_history", not designer_task.is_empty(), roster)
		_check("team_status", String(designer_task.get("status", "")) == "done", designer_task)
		_check("team_child_answer", String(designer_task.get("text", "")).find(PROJECT_MARKER) >= 0, designer_task)
		_check("team_child_tools", int(designer_task.get("tool_calls", 0)) >= 1, designer_task)
		var child_tools: Array = designer_task.get("recent_tools", [])
		var child_read := false
		for call in child_tools:
			if typeof(call) == TYPE_DICTIONARY and String(call.get("name", "")) == "workspace.read":
				child_read = bool(call.get("ok", false))
				break
		_check("team_child_read", child_read, child_tools)

	# 9c. Generation: the real model must create and save a minimal 3D scene
	# and a minimal 2D scene from natural-language specifications. Validation
	# reloads the saved PackedScene and inspects the deserialized tree; it does
	# not trust the model's final text.
	if generate_enabled:
		host.llm_configure({"max_steps": 18})
		host.llm_new_chat("generate_3d")
		var gen3_state := await _ask(
			"generate_3d",
			"在当前 Godot 工程里生成一个最小 3D 场景并保存到 res://agent_min_3d.tscn，不要修改 res://main_scene.tscn。严格按下面步骤执行：\n" +
			"1) 调用 scene_create，参数 path=res://agent_min_3d.tscn、root_type=Node3D、root_name=AgentMin3D、open=true。\n" +
			"2) 调用 resource_mutate，参数 action=create、type=BoxMesh，记下返回的资源 handle。\n" +
			"3) 调用 scene.mutate，operations=[{\"op\":\"create\",\"parent\":\"/root/AgentMin3D\",\"name\":\"Box\",\"type\":\"MeshInstance3D\",\"properties\":{\"position\":[0,1,0],\"mesh\":{\"handle\":<第2步的handle>}}}]。\n" +
			"4) 再调用 scene.mutate，operations=[{\"op\":\"create\",\"parent\":\"/root/AgentMin3D\",\"name\":\"Camera3D\",\"type\":\"Camera3D\",\"properties\":{\"position\":[0,2,4],\"rotation_degrees\":[-20,0,0]}},{\"op\":\"create\",\"parent\":\"/root/AgentMin3D\",\"name\":\"Sun\",\"type\":\"DirectionalLight3D\",\"properties\":{\"rotation_degrees\":[-45,-30,0]}}]。\n" +
			"5) 调用 scene_save 保存当前场景。\n" +
			"不要询问确认，直接执行；完成后用一句话报告保存路径和三个节点名。",
			true
		)
		var gen3_text := String(gen3_state.get("assistant_text", ""))
		if String(gen3_state.get("phase", "")) != "done":
			var shape: Array = []
			for message_value in host.llm_history():
				if typeof(message_value) != TYPE_DICTIONARY:
					continue
				var message: Dictionary = message_value
				shape.append({
					"role": String(message.get("role", "")),
					"tool_call_id": String(message.get("tool_call_id", "")),
					"tool_calls": (message.get("tool_calls", []) as Array).size() if message.get("tool_calls", null) is Array else 0,
					"content_len": String(message.get("content", "")).length(),
				})
			print("REAL_HISTORY3D=", JSON.stringify(shape))
		var keep3: Dictionary = host.llm_keep_writes()
		print("REAL_KEEP3=", JSON.stringify(keep3))
		_check("generate_3d_done", String(gen3_state.get("phase", "")) == "done", gen3_state)
		_check("generate_3d_tools", int(gen3_state.get("tool_call_count", 0)) >= 4, gen3_state)
		_check("generate_3d_saved", FileAccess.file_exists("res://agent_min_3d.tscn"), gen3_state)
		var packed3d := ResourceLoader.load("res://agent_min_3d.tscn", "PackedScene", ResourceLoader.CACHE_MODE_IGNORE) as PackedScene
		var root3d: Node = packed3d.instantiate() if packed3d != null else null
		_check("generate_3d_root", root3d != null and root3d.name == StringName("AgentMin3D"), {"root": str(root3d)})
		var mesh_node: MeshInstance3D = null
		var camera_node: Camera3D = null
		var light_node: DirectionalLight3D = null
		if root3d != null:
			for child in root3d.get_children():
				if child is MeshInstance3D and mesh_node == null:
					mesh_node = child
				elif child is Camera3D and camera_node == null:
					camera_node = child
				elif child is DirectionalLight3D and light_node == null:
					light_node = child
		_check("generate_3d_mesh", mesh_node != null and mesh_node.mesh is BoxMesh,
				{"node": str(mesh_node), "mesh": str(mesh_node.mesh) if mesh_node != null else ""})
		_check("generate_3d_camera", camera_node != null, {"node": str(camera_node)})
		_check("generate_3d_light", light_node != null, {"node": str(light_node)})
		_check("generate_3d_answer", gen3_text.find("agent_min_3d") >= 0, gen3_state)
		var shot3: bool = await _capture_scene("user://agent/shots/g275-generated-3d.png", "3d")
		_check("generate_3d_shot", shot3 or DisplayServer.get_name() == "headless", {})
		if root3d != null:
			root3d.free()

		host.llm_configure({"max_steps": 12})
		host.llm_new_chat("generate_2d")
		var gen2_state := await _ask(
			"generate_2d",
			"在当前 Godot 工程里生成一个最小 2D 场景并保存到 res://agent_min_2d.tscn，不要修改 res://main_scene.tscn。严格按下面步骤执行：\n" +
			"1) 调用 scene_create，参数 path=res://agent_min_2d.tscn、root_type=Node2D、root_name=AgentMin2D、open=true。\n" +
			"2) 调用 scene.mutate，operations=[{\"op\":\"create\",\"parent\":\"/root/AgentMin2D\",\"name\":\"Panel\",\"type\":\"ColorRect\",\"properties\":{\"position\":[80,80],\"size\":[160,120],\"color\":[0.2,0.7,0.9,1.0]}}]。\n" +
			"3) 调用 scene_save 保存当前场景。scene_save 返回 staged=true 是审核层的正常结果，不要重复保存，不要再查询验证，直接结束任务。\n" +
			"不要询问确认，直接执行；完成后用一句话报告保存路径和 Panel 的矩形。",
			true
		)
		var gen2_text := String(gen2_state.get("assistant_text", ""))
		if String(gen2_state.get("phase", "")) == "waiting_approval":
			var cancelled2: Dictionary = host.llm_cancel()
			print("REAL_CANCEL2=", JSON.stringify(cancelled2))
		var keep2: Dictionary = host.llm_keep_writes()
		print("REAL_KEEP2=", JSON.stringify(keep2))
		_check("generate_2d_done", String(gen2_state.get("phase", "")) == "done", gen2_state)
		_check("generate_2d_tools", int(gen2_state.get("tool_call_count", 0)) >= 3, gen2_state)
		_check("generate_2d_saved", FileAccess.file_exists("res://agent_min_2d.tscn"), gen2_state)
		var packed2d := ResourceLoader.load("res://agent_min_2d.tscn", "PackedScene", ResourceLoader.CACHE_MODE_IGNORE) as PackedScene
		var root2d: Node = packed2d.instantiate() if packed2d != null else null
		_check("generate_2d_root", root2d != null and root2d.name == StringName("AgentMin2D"), {"root": str(root2d)})
		var panel: ColorRect = null
		if root2d != null:
			for child in root2d.get_children():
				if child is ColorRect:
					panel = child
					break
		_check("generate_2d_panel", panel != null and panel.size.x >= 100.0 and panel.size.y >= 60.0,
				{"node": str(panel), "size": str(panel.size) if panel != null else ""})
		_check("generate_2d_color", panel != null and panel.color.a > 0.5, {"color": str(panel.color) if panel != null else ""})
		_check("generate_2d_answer", gen2_text.find("agent_min_2d") >= 0, gen2_state)
		var shot2: bool = await _capture_scene("user://agent/shots/g275-generated-2d.png", "2d")
		_check("generate_2d_shot", shot2 or DisplayServer.get_name() == "headless", {})
		if root2d != null:
			root2d.free()
		host.llm_configure({"max_steps": 14})

	# 9d. Game: from a natural-language brief, the real model writes a small
	# playable 2D collect game. The probe applies the staged patch, reloads the
	# scene from disk, and runs the real game process with playtest.run; the
	# model's prose is never used as the acceptance signal.
	if game_enabled:
		# A two-file unified diff is a single long completion; the base 2400
		# token budget is enough for scene tools but not for code generation.
		host.llm_configure({"max_steps": 16, "max_tokens": 8000})
		host.llm_new_chat("mini_game")
		var game_prompt := (
			"在当前 Godot 工程里做一个最小可玩 2D 收集游戏，只创建下面两个新文件，不要修改其他文件：\n" +
			"- res://mini_game/main.tscn\n" +
			"- res://mini_game/main.gd\n" +
			"画面与节点规格：根节点 Main（Node2D，挂 main.gd）。子节点：Background（ColorRect，覆盖 0,0 到 640,360，深蓝色）；Title（Label，位置 20,20，文本 MINI COIN RUN，字号 24）；Player（ColorRect，位置 80,280，尺寸 32x32，青色）；Coin（ColorRect，位置 260,284，尺寸 24x24，金色）；HUD（Label，位置 20,52，初始文本 Coins: 0，字号 20）。\n" +
			"玩法：main.gd 用 Input.get_vector(\"ui_left\",\"ui_right\",\"ui_up\",\"ui_down\") 在 _process 中移动 Player，并限制在背景范围内；当 Player 与 Coin 的中心距离小于 30 时收集金币：金币隐藏、coins 加一、HUD 变成 Coins: 1、Title 变成 YOU WIN!。\n" +
			"测试接口（必须实现）：_ready 中如果 Engine.has_singleton(\"AgentHost\")，用 host.register_command(\"mini_collect\", {\"args\": {}}, Callable(self, \"_cmd_collect\")) 和 host.register_command(\"mini_state\", {\"args\": {}}, Callable(self, \"_cmd_state\")) 注册两个命令，并 print(\"MINI_READY\")。_cmd_collect(_args) 直接执行收集并返回状态；_cmd_state(_args) 返回 {\"coins\": int, \"hud\": String(hud.text), \"coin_alive\": bool(coin.visible)}。\n" +
			"写入方式：只调用 workspace.apply_patch 一次，用 unified diff 同时创建两个文件；路径用 a/mini_game/... 与 b/mini_game/...。不要使用 workspace.batch。scene.save 返回 staged=true 是审核层正常结果，不要重复保存，也不要再读文件验证。若 apply_patch 返回 invalid_patch，只修正 diff 并重试一次；成功后立即停止调用所有工具并回复 MINI_GAME_DONE。" +
			"\n补丁格式示例（仅示意，不要创建 example.txt）：\n" +
			"diff --git a/mini_game/example.txt b/mini_game/example.txt\nnew file mode 100644\n--- /dev/null\n+++ b/mini_game/example.txt\n@@ -0,0 +1,1 @@\n+ok\n"
		)
		var game_state := await _ask("mini_game", game_prompt, true)
		var game_text := String(game_state.get("assistant_text", ""))
		var keep_game: Dictionary = host.llm_keep_writes()
		print("REAL_KEEP_GAME=", JSON.stringify(keep_game))
		_check("game_done", String(game_state.get("phase", "")) == "done" and String(game_state.get("status", "")) == "done:stop", game_state)
		_check("game_tools", int(game_state.get("tool_call_count", 0)) >= 1, game_state)
		_check("game_scene_file", FileAccess.file_exists(GAME_SCENE), game_state)
		_check("game_script_file", FileAccess.file_exists(GAME_SCRIPT), game_state)
		var game_script := ResourceLoader.load(GAME_SCRIPT, "GDScript", ResourceLoader.CACHE_MODE_IGNORE) as GDScript
		_check("game_script_parse", game_script != null, {"script": str(game_script)})
		var game_text_source := FileAccess.get_file_as_string(GAME_SCRIPT)
		_check("game_script_commands", game_text_source.find("mini_collect") >= 0 and game_text_source.find("mini_state") >= 0, game_text_source)
		_check("game_script_move", game_text_source.find("get_vector") >= 0, game_text_source)
		var packed_game := ResourceLoader.load(GAME_SCENE, "PackedScene", ResourceLoader.CACHE_MODE_IGNORE) as PackedScene
		var game_root: Node = packed_game.instantiate() if packed_game != null else null
		var game_player: ColorRect = null
		var game_coin: ColorRect = null
		var game_hud: Label = null
		if game_root != null:
			game_player = game_root.get_node_or_null("Player") as ColorRect
			game_coin = game_root.get_node_or_null("Coin") as ColorRect
			game_hud = game_root.get_node_or_null("HUD") as Label
		_check("game_scene_root", game_root != null and String(game_root.name) == "Main" and game_root.get_script() != null, {"root": str(game_root)})
		_check("game_scene_nodes", game_player != null and game_coin != null and game_hud != null,
				{"player": str(game_player), "coin": str(game_coin), "hud": str(game_hud)})
		if game_root != null:
			game_root.free()
		EditorInterface.open_scene_from_path(GAME_SCENE)
		for i in range(20):
			await get_tree().process_frame
		var playtest_steps := [
			{"type": "wait", "mode": "frames", "frames": 4},
			{"type": "command", "command": "mini_collect"},
			{"type": "capture", "save_to": GAME_SHOT, "max_width": 800},
			{"type": "command", "command": "mini_state",
				"expect": {"coins": 1, "hud": "Coins: 1", "coin_alive": false}},
		]
		var game_play := _tool_confirm("playtest.run", {
			"scene": GAME_SCENE,
			"ready_marker": GAME_READY,
			"timeout_ms": 30000,
			"steps": playtest_steps,
			"stop": true,
		})
		var play_data: Dictionary = game_play.get("data", {})
		_check("game_playtest_ok", bool(game_play.get("ok", false)), game_play)
		_check("game_playtest_steps", int(play_data.get("completed_steps", 0)) == playtest_steps.size(), play_data)
		_check("game_playtest_no_failed_step", int(play_data.get("failed_step", -1)) == -1, play_data)
		var report_steps: Array = play_data.get("steps", [])
		var game_value: Dictionary = {}
		if not report_steps.is_empty() and typeof(report_steps[-1]) == TYPE_DICTIONARY:
			var last_step: Dictionary = report_steps[-1]
			var last_data: Dictionary = last_step.get("data", {})
			if typeof(last_data.get("value", {})) == TYPE_DICTIONARY:
				game_value = last_data.get("value", {})
		_check("game_coins", int(game_value.get("coins", -1)) == 1, game_value)
		_check("game_hud", String(game_value.get("hud", "")) == "Coins: 1", game_value)
		_check("game_coin_removed", game_value.get("coin_alive") == false, game_value)
		_check("game_shot", FileAccess.file_exists(GAME_SHOT), {"path": GAME_SHOT})
		_check("game_answer", game_text.find("MINI_GAME_DONE") >= 0, game_state)

	_finish()


func _finish() -> void:
	_diag("finish failures=%d" % failures.size())
	print("REAL_FAILURES=", failures.size())
	print("REAL_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	_diag("quit %d" % (0 if failures.is_empty() else 2))
	get_tree().quit(0 if failures.is_empty() else 2)
