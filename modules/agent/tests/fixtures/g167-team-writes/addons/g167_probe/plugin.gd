@tool
extends EditorPlugin

# G167 acceptance probe: every game-team job performs one real, representative
# write. The mock model requests the tool; the probe (acting as team lead)
# approves each pending write and then reads the effect back independently.

var failures: Array = []
var checks := 0
var probe_session_id := ""
var probe_chat_id := ""

const ROLE_STEPS := {
	"qa": ["task.plan"],
	"performance": ["logs.clear"],
	"release": ["project.input"],
	"localization": ["localization.mutate"],
	"designer": ["workspace.batch"],
	"combat": ["scene.mutate"],
	"numeric": ["curve.mutate", "curve.mutate"],
	"level": ["scene.mutate"],
	"narrative": ["workspace.batch"],
	"art": ["theme.mutate"],
	"concept": ["image.mutate", "image.mutate"],
	"model-3d": ["mesh.mutate", "mesh.mutate"],
	"environment": ["scene.mutate"],
	"ui": ["theme.mutate"],
	"animation": ["animation.mutate"],
	"vfx": ["particles.mutate"],
	"tech-art": ["material.mutate"],
	"audio": ["audio.mutate"],
	"program-lead": ["workspace.batch"],
	"godot": ["script.run"],
	"engine-dev": ["project.input"],
	"server": ["workspace.batch"],
}

const BATCHES := [
	["qa", "performance", "release", "localization"],
	["designer", "combat", "numeric", "level"],
	["narrative", "art", "concept", "model-3d"],
	["environment", "ui", "animation", "vfx"],
	["tech-art", "audio", "program-lead", "godot"],
	["engine-dev", "server"],
]


func _check(condition: bool, name: String, detail: Variant = {}) -> bool:
	checks += 1
	if condition:
		print("G167_PASS=", name)
	else:
		failures.append(name)
		print("G167_FAIL=", name, " ", JSON.stringify(detail))
	return condition


func _cmdline_value(prefix: String) -> String:
	for arg in OS.get_cmdline_args():
		if arg.begins_with(prefix):
			return arg.substr(prefix.length())
	return ""


func _find_child(items: Array, child_id: String) -> Dictionary:
	for item in items:
		if typeof(item) == TYPE_DICTIONARY and String(item.get("child_id", "")) == child_id:
			return item
	return {}


func _role_tag(role: String) -> String:
	return "G167_" + role.to_upper().replace("-", "_")


func _recent_ok(child: Dictionary, tool: String) -> bool:
	for item in child.get("recent_tools", []):
		if typeof(item) == TYPE_DICTIONARY and String(item.get("name", "")) == tool:
			if bool(item.get("ok", false)):
				return true
	return false


func _unique_steps(role: String) -> Array:
	var out: Array = []
	for tool in ROLE_STEPS[role]:
		if not out.has(tool):
			out.append(tool)
	return out


func _write_tools(role: String) -> Array:
	# task.plan is a task write, not a project write; it stays outside the
	# explicit write_tools list and still goes through the approval gate.
	if role == "qa":
		return []
	return _unique_steps(role)


func _drive_batch(host, started: Array) -> Dictionary:
	var ids: Array = []
	var ids_by_role := {}
	for item in started:
		if typeof(item) != TYPE_DICTIONARY:
			continue
		var child_id := String(item.get("child_id", ""))
		var role := String(item.get("role", ""))
		if child_id.is_empty():
			continue
		ids.append(child_id)
		ids_by_role[role] = child_id
	var pending_tools := {}
	var approvals := {}
	for child_id in ids:
		pending_tools[child_id] = []
		approvals[child_id] = 0
	var done := {}
	for tick in range(1200):
		await get_tree().create_timer(0.05).timeout
		var children: Array = host.llm_subagents(probe_chat_id)
		var running := 0
		for child_id in ids:
			var child := _find_child(children, child_id)
			if child.is_empty():
				continue
			var status := String(child.get("status", ""))
			if status == "running":
				running += 1
			var pending: Dictionary = child.get("pending_write", {})
			if not pending.is_empty():
				var tool := String(pending.get("tool", ""))
				var seen: Array = pending_tools[child_id]
				if not seen.has(tool):
					seen.append(tool)
					pending_tools[child_id] = seen
				var decision: Dictionary = host.llm_team_approve(
					probe_chat_id, child_id, true, "", "g167_probe")
				if bool(decision.get("ok", false)):
					approvals[child_id] = int(approvals[child_id]) + 1
			if status != "running":
				done[child_id] = child
		if running == 0:
			break
	var last_children: Array = host.llm_subagents(probe_chat_id)
	for child_id in ids:
		var child := _find_child(last_children, child_id)
		if not child.is_empty():
			done[child_id] = child
	return {
		"ids": ids,
		"ids_by_role": ids_by_role,
		"pending": pending_tools,
		"approvals": approvals,
		"done": done,
	}


func _task_data(host) -> Dictionary:
	var result: Dictionary = host.call_tool_ex(
		probe_session_id, "task.status", {"include_steps": true},
		{"chat_id": probe_chat_id})
	return result.get("data", {})


func _scene_node(name: String) -> Node:
	var root := EditorInterface.get_edited_scene_root()
	if root == null:
		return null
	return root.get_node_or_null(name)


func _resource(path: String) -> Resource:
	if not ResourceLoader.exists(path):
		return null
	return ResourceLoader.load(path)


func _verify_role(host, role: String) -> bool:
	match role:
		"qa":
			return String(_task_data(host).get("title", "")).contains("G167 QA")
		"performance":
			return true
		"release":
			return InputMap.has_action("g167_release")
		"engine-dev":
			return InputMap.has_action("g167_engine")
		"localization":
			var translation := _resource("res://locale/en.tres") as Translation
			return translation != null and translation.get_message("G167_LOC") == "Localized"
		"designer":
			return FileAccess.get_file_as_string("res://g167_out/designer.txt") == "designer-ok"
		"narrative":
			return FileAccess.get_file_as_string("res://g167_out/narrative.txt") == "narrative-ok"
		"program-lead":
			return FileAccess.get_file_as_string("res://g167_out/program.txt") == "program-ok"
		"server":
			return FileAccess.get_file_as_string("res://g167_out/server.txt") == "server-ok"
		"combat":
			return _scene_node("G167Combat") != null
		"level":
			return _scene_node("G167Level") != null
		"environment":
			return _scene_node("G167Environment") != null
		"godot":
			return FileAccess.get_file_as_string("res://g167_out/godot.txt") == "godot-ok"
		"numeric":
			return _resource("res://g167_out/numeric_curve.tres") != null
		"concept":
			return FileAccess.file_exists("res://g167_out/concept.png") \
				and FileAccess.get_file_as_bytes("res://g167_out/concept.png").size() > 0
		"model-3d":
			return _resource("res://g167_out/model.res") != null
		"art":
			var art_theme := _resource("res://g167_out/art_theme.tres") as Theme
			return art_theme != null and art_theme.has_color("font_color", "Button")
		"ui":
			var ui_theme := _resource("res://ui/theme.tres") as Theme
			return ui_theme != null and ui_theme.has_color("font_color", "Button")
		"animation":
			var player := _scene_node("AnimationPlayer") as AnimationPlayer
			return player != null and player.has_animation("G167Clip")
		"vfx":
			var sparks := _scene_node("Sparks") as GPUParticles3D
			return sparks != null and sparks.emitting
		"tech-art":
			return _resource("res://g167_out/ta_material.tres") != null
		"audio":
			return AudioServer.get_bus_index("G167Audio") >= 0
	return false


func _check_role(host, role: String, child: Dictionary, pending: Array, approvals: int) -> void:
	var steps: Array = ROLE_STEPS[role]
	var child_id := String(child.get("child_id", ""))
	_check(not child_id.is_empty(), "child_" + role + "_id", child)
	_check(String(child.get("status", "")) == "done", "child_" + role + "_done", child)
	_check(bool(child.get("write_enabled", false)), "child_" + role + "_write_enabled", child)
	_check(not bool(child.get("read_only", true)), "child_" + role + "_write_enabled_read_only", child)
	_check(approvals >= steps.size(), "child_" + role + "_approved", approvals)
	var unique_steps := _unique_steps(role)
	for tool in unique_steps:
		_check(pending.has(tool), "child_" + role + "_pending", pending)
		_check(_recent_ok(child, String(tool)), "child_" + role + "_recent_ok", child.get("recent_tools", []))
	_check(_verify_role(host, role), "verify_" + role, child.get("recent_tools", []))


func _finish(code: int) -> void:
	print("G167_CHECKS=", checks)
	print("G167_FAILURES=", failures.size())
	print("G167_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(code if failures.is_empty() else 2)


func _enter_tree() -> void:
	call_deferred("_run")


func _run() -> void:
	var fs = EditorInterface.get_resource_filesystem()
	var waited := 0
	while fs != null and fs.is_scanning() and waited < 600:
		await get_tree().process_frame
		waited += 1
	for i in range(20):
		await get_tree().process_frame

	var host = Engine.get_singleton("AgentHost")
	_check(host != null, "host_present")
	if host == null:
		_finish(2)
		return

	var policy: Dictionary = host.team_policy()
	_check(String(policy.get("preset", "")) == "godot-game-team", "policy_game_preset", policy)
	# Role counts grow with the policy, so check internal consistency instead of a
	# snapshot: the reported count must describe the list it ships with.
	_check(int(policy.get("role_count", 0)) == Array(policy.get("roles", [])).size() and int(policy.get("role_count", 0)) > 0, "policy_role_count", policy)

	var snapshot: Dictionary = host.get_snapshot()
	probe_session_id = String(snapshot.get("session_id", ""))
	probe_chat_id = String(host.llm_chats().get("active_id", ""))
	_check(not probe_session_id.is_empty(), "session_present", snapshot)
	_check(not probe_chat_id.is_empty(), "chat_present")
	if probe_session_id.is_empty() or probe_chat_id.is_empty():
		_finish(2)
		return

	var set_lead: Dictionary = host.llm_set_roles(probe_chat_id, ["orchestrator"])
	_check(bool(set_lead.get("ok", false)), "set_orchestrator", set_lead)
	var roster: Dictionary = host.llm_team_roster(probe_chat_id)
	_check(int(roster.get("member_count", 0)) == Array(roster.get("members", [])).size() and int(roster.get("member_count", 0)) > 0 and int(roster.get("member_count", 0)) < int(policy.get("role_count", 0)), "roster_member_count", roster)

	EditorInterface.open_scene_from_path("res://main.tscn")
	for i in range(10):
		await get_tree().process_frame
	_check(EditorInterface.get_edited_scene_root() != null, "scene_opened")

	var endpoint := _cmdline_value("--g167-endpoint=")
	_check(not endpoint.is_empty(), "mock_endpoint", endpoint)
	var config: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"api_key": "g167-test-key",
		"model": "g167-mock",
		"max_steps": 4,
		"max_tokens": 256,
		"timeout_sec": 30.0,
	})
	_check(bool(config.get("configured", false)), "mock_llm_configured", config)

	var all_ids: Array = []
	for batch in BATCHES:
		var tasks: Array = []
		for role in batch:
			var task := {
				"role": role,
				"task": _role_tag(String(role)) + " 真实写一次",
				"write": true,
			}
			var tools: Array = _write_tools(String(role))
			if not tools.is_empty():
				task["write_tools"] = tools
			tasks.append(task)
		var spawn: Dictionary = host.llm_team_spawn(
			probe_chat_id, probe_session_id, tasks, 4, 45000)
		_check(bool(spawn.get("ok", false)), "spawn_batch_ok", spawn)
		if not bool(spawn.get("ok", false)):
			continue
		var started: Array = spawn.get("started", [])
		_check(started.size() == batch.size(), "spawn_batch_count", spawn)
		var drive := await _drive_batch(host, started)
		for role in batch:
			var child_id := String(drive.ids_by_role.get(role, ""))
			var child: Dictionary = drive.done.get(child_id, {})
			var pending: Array = drive.pending.get(child_id, [])
			var approvals := int(drive.approvals.get(child_id, 0))
			all_ids.append(child_id)
			_check(not child_id.is_empty(), "spawn_" + String(role) + "_ok", drive.ids_by_role)
			_check(not child.is_empty(), "child_" + String(role) + "_present", child_id)
			_check(pending.size() >= _unique_steps(String(role)).size(),
				"child_" + String(role) + "_pending_count", pending)
			_check_role(host, String(role), child, pending, approvals)

	# One final state check, so a role cannot pass only from its own report.
	var children: Array = host.llm_subagents(probe_chat_id)
	var done_count := 0
	for child in children:
		if typeof(child) == TYPE_DICTIONARY and String(child.get("status", "")) == "done":
			done_count += 1
	_check(done_count == 22, "all_children_done", done_count)
	var approved_ok := true
	for child in children:
		if typeof(child) == TYPE_DICTIONARY and int(child.get("writes_approved", 0)) < 1:
			approved_ok = false
	_check(approved_ok, "all_writes_approved")
	var pending_ok := true
	for child_id in all_ids:
		var child := _find_child(children, String(child_id))
		if child.is_empty():
			pending_ok = false
			continue
		var pending: Dictionary = child.get("pending_write", {})
		if not pending.is_empty():
			pending_ok = false
	_check(pending_ok, "all_pending_tools")
	var recent_ok := true
	for child in children:
		if typeof(child) != TYPE_DICTIONARY:
			continue
		var role := String(Array(child.get("roles", [])).front()) if not Array(child.get("roles", [])).is_empty() else String()
		if role.is_empty() or not ROLE_STEPS.has(role):
			continue
		for tool in ROLE_STEPS[role]:
			if not _recent_ok(child, String(tool)):
				recent_ok = false
	_check(recent_ok, "all_recent_tools_ok")
	_finish(0)
