@tool
extends EditorPlugin

# G269 acceptance probe: one task goes through the real team surface
# (agent.team catalog/spawn/approve/report), a real godot member writes a
# playable slice, a real qa member runs it, and the probe reads the result back
# from the filesystem, scene tree and a fresh game process.

const SCENE_PATH := "res://vertical/main.tscn"
const MAIN_GD := "res://vertical/main.gd"
const PLAYER_GD := "res://vertical/player.gd"
const COIN_GD := "res://vertical/coin.gd"

const PLAYTEST_STEPS := [
	{"type": "wait", "mode": "frames", "frames": 3},
	{"type": "command", "command": "g269_collect"},
	{
		"type": "command", "command": "g269_state",
		"expect": {"coins": 1, "hud": "Coins: 1", "coin_alive": false},
	},
]

var failures: Array = []
var checks := 0
var probe_session_id := ""
var probe_chat_id := ""


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	checks += 1
	if condition:
		print("G269_CHECK=", name, " PASS")
	else:
		failures.append(name)
		print("G269_FAIL=", name, " ", JSON.stringify(detail))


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


func _recent_ok(child: Dictionary, tool: String) -> bool:
	for item in child.get("recent_tools", []):
		if typeof(item) == TYPE_DICTIONARY and String(item.get("name", "")) == tool:
			if bool(item.get("ok", false)):
				return true
	return false


func _tool_call(host, name: String, args: Dictionary, confirm: bool = false) -> Dictionary:
	var options := {"dry_run": false, "chat_id": probe_chat_id}
	if confirm:
		options["confirm"] = true
	var reply: Dictionary = host.call_tool_ex(probe_session_id, name, args, options)
	if not bool(reply.get("ok", false)):
		print("G269_TOOL_FAIL=", name, " ", JSON.stringify(reply))
	return reply


func _team_data(host, args: Dictionary) -> Dictionary:
	var reply := _tool_call(host, "agent.team", args, false)
	return reply.get("data", {})


func _drive_child(host, child_id: String) -> Dictionary:
	var approved := 0
	var pending_tools: Array = []
	var last: Dictionary = {}
	for _tick in range(1200):
		await get_tree().create_timer(0.05).timeout
		var child := _find_child(host.llm_subagents(probe_chat_id), child_id)
		if child.is_empty():
			continue
		last = child
		var pending: Dictionary = child.get("pending_write", {})
		if not pending.is_empty():
			var tool := String(pending.get("tool", ""))
			if not pending_tools.has(tool):
				pending_tools.append(tool)
			var approval := _tool_call(host, "agent.team", {
				"action": "approve", "child_id": child_id,
				"approve": true, "reason": "G269 task acceptance",
			}, false)
			if bool(approval.get("ok", false)):
				approved += 1
		if String(child.get("status", "")) != "running":
			return {"child": child, "approved": approved, "pending_tools": pending_tools}
	return {"child": last, "approved": approved, "pending_tools": pending_tools}


func _wait_editor_scene() -> void:
	for _i in range(30):
		await get_tree().process_frame
		if EditorInterface.get_edited_scene_root() != null:
			return


func _check_artifacts() -> void:
	var paths := [SCENE_PATH, MAIN_GD, PLAYER_GD, COIN_GD]
	for path in paths:
		_check(FileAccess.file_exists(path), "artifact_exists_" + String(path).replace("/", "_"), path)
	_check(FileAccess.get_file_as_string(MAIN_GD).find("G269_READY") >= 0,
			"artifact_main_prints_ready", FileAccess.get_file_as_string(MAIN_GD))
	_check(FileAccess.get_file_as_string(PLAYER_GD).find("coin_collected") >= 0,
			"artifact_player_signal", FileAccess.get_file_as_string(PLAYER_GD))
	var packed = load(SCENE_PATH)
	_check(packed is PackedScene, "artifact_scene_loads", str(packed))
	if not (packed is PackedScene):
		return
	var instance: Node = packed.instantiate()
	_check(instance != null, "artifact_scene_instantiates")
	if instance == null:
		return
	_check(instance.get_node_or_null("Player") != null, "artifact_has_player")
	_check(instance.get_node_or_null("Coin") != null, "artifact_has_coin")
	_check(instance.get_node_or_null("HUD") is Label, "artifact_has_hud_label")
	instance.free()


func _finish() -> void:
	print("G269_CHECKS=", checks)
	print("G269_FAILURES=", failures.size())
	print("G269_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(0 if failures.is_empty() else 2)


func _enter_tree() -> void:
	call_deferred("_run")


func _run() -> void:
	var fs = EditorInterface.get_resource_filesystem()
	var waited := 0
	while fs != null and fs.is_scanning() and waited < 600:
		await get_tree().process_frame
		waited += 1
	for _i in range(20):
		await get_tree().process_frame

	var host = Engine.get_singleton("AgentHost")
	_check(host != null, "host_present")
	if host == null:
		_finish()
		return

	var policy: Dictionary = host.team_policy()
	_check(String(policy.get("preset", "")) == "godot-game-team", "policy_game_team", policy)
	_check(int(policy.get("role_count", 0)) == Array(policy.get("roles", [])).size() and int(policy.get("role_count", 0)) > 0, "policy_role_count", policy)

	var snapshot: Dictionary = host.get_snapshot()
	probe_session_id = String(snapshot.get("session_id", ""))
	probe_chat_id = String(host.llm_chats().get("active_id", ""))
	_check(not probe_session_id.is_empty(), "session_present", snapshot)
	_check(not probe_chat_id.is_empty(), "chat_present")
	if probe_session_id.is_empty() or probe_chat_id.is_empty():
		_finish()
		return

	var set_lead: Dictionary = host.llm_set_roles(probe_chat_id, ["orchestrator"])
	_check(bool(set_lead.get("ok", false)), "set_orchestrator", set_lead)

	var catalog := _team_data(host, {"action": "catalog"})
	var members: Array = catalog.get("members", [])
	var names: Array = []
	for member in members:
		if typeof(member) == TYPE_DICTIONARY:
			names.append(String(member.get("name", "")))
	_check(int(catalog.get("member_count", 0)) == members.size() and not names.is_empty() and int(catalog.get("member_count", 0)) < int(policy.get("role_count", 0)), "catalog_member_count", catalog)
	_check(names.has("godot") and names.has("qa"), "catalog_has_godot_qa", names)

	var endpoint := _cmdline_value("--g269-endpoint=")
	_check(not endpoint.is_empty(), "mock_endpoint", endpoint)
	var config: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"api_key": "g269-test-key",
		"model": "g269-mock",
		"max_steps": 4,
		"max_tokens": 512,
		"timeout_sec": 30.0,
	})
	_check(bool(config.get("configured", false)), "mock_llm_configured", config)

	EditorInterface.open_scene_from_path("res://main.tscn")
	await _wait_editor_scene()
	_check(EditorInterface.get_edited_scene_root() != null, "editor_scene_open")

	# 1. The lead asks the godot job for a real playable slice and grants a
	# bounded write scope. The member's workspace.batch call must wait for the
	# lead's approval before the files hit disk.
	var spawn_godot := _team_data(host, {
		"action": "spawn",
		"tasks": [{
			"role": "godot",
			"task": "G269_GODOT 交付一个最小可玩切片：在 res://vertical/ 写入 main.tscn、main.gd、player.gd、coin.gd。写完后回复 G269_GODOT_DONE。",
			"write": true,
			"write_tools": ["workspace.batch"],
			"write_paths": ["res://vertical/"],
		}],
		"max_steps": 4,
		"timeout_ms": 60000,
	})
	var started: Array = spawn_godot.get("started", [])
	_check(started.size() == 1, "spawn_godot_started", spawn_godot)
	var godot_id := ""
	if not started.is_empty() and typeof(started[0]) == TYPE_DICTIONARY:
		godot_id = String(Dictionary(started[0]).get("child_id", ""))
	_check(not godot_id.is_empty(), "spawn_godot_child_id", started)
	if not godot_id.is_empty():
		var godot_drive: Dictionary = await _drive_child(host, godot_id)
		var godot_child: Dictionary = godot_drive.get("child", {})
		var godot_pending: Array = godot_drive.get("pending_tools", [])
		_check(String(godot_child.get("status", "")) == "done", "godot_done", godot_child)
		_check(bool(godot_child.get("write_enabled", false)), "godot_write_enabled", godot_child)
		_check(int(godot_child.get("writes_approved", 0)) >= 1, "godot_write_approved", godot_child)
		_check(godot_pending.has("workspace.batch"), "godot_pending_workspace_batch", godot_pending)
		_check(_recent_ok(godot_child, "workspace.batch"), "godot_recent_workspace_batch", godot_child)
		_check(String(godot_child.get("text", "")).find("G269_GODOT_DONE") >= 0,
				"godot_report", godot_child.get("text", ""))

	_check_artifacts()

	# 2. qa gets a separate bounded scope: it may run playtest, not edit files.
	var spawn_qa := _team_data(host, {
		"action": "spawn",
		"tasks": [{
			"role": "qa",
			"task": "G269_QA 用 playtest.run 验收 res://vertical/main.tscn：收集金币后断言 coins=1、HUD 更新、金币节点消失。通过后回复 G269_QA_PASS。",
			"write": true,
			"write_tools": ["playtest.run"],
			"write_paths": ["res://vertical/"],
		}],
		"max_steps": 4,
		"timeout_ms": 60000,
	})
	var qa_started: Array = spawn_qa.get("started", [])
	_check(qa_started.size() == 1, "spawn_qa_started", spawn_qa)
	var qa_id := ""
	if not qa_started.is_empty() and typeof(qa_started[0]) == TYPE_DICTIONARY:
		qa_id = String(Dictionary(qa_started[0]).get("child_id", ""))
	_check(not qa_id.is_empty(), "spawn_qa_child_id", qa_started)
	if not qa_id.is_empty():
		var qa_drive: Dictionary = await _drive_child(host, qa_id)
		var qa_child: Dictionary = qa_drive.get("child", {})
		var qa_pending: Array = qa_drive.get("pending_tools", [])
		_check(String(qa_child.get("status", "")) == "done", "qa_done", qa_child)
		_check(int(qa_child.get("writes_approved", 0)) >= 1, "qa_write_approved", qa_child)
		_check(qa_pending.has("playtest.run"), "qa_pending_playtest", qa_pending)
		_check(_recent_ok(qa_child, "playtest.run"), "qa_recent_playtest", qa_child)
		_check(String(qa_child.get("text", "")).find("G269_QA_PASS") >= 0,
				"qa_report", qa_child.get("text", ""))

	# 3. Independent readback: the lead itself starts the game and checks the
	# same state, so the qa member's report is not the only evidence.
	var playtest_reply := _tool_call(host, "playtest.run", {
		"scene": SCENE_PATH,
		"ready_marker": "G269_READY",
		"timeout_ms": 30000,
		"steps": PLAYTEST_STEPS,
		"stop": true,
	}, true)
	var playtest_data: Dictionary = playtest_reply.get("data", {})
	_check(bool(playtest_reply.get("ok", false)), "independent_playtest_ok", playtest_reply)
	_check(int(playtest_data.get("completed_steps", 0)) == PLAYTEST_STEPS.size(),
			"independent_playtest_steps", playtest_data)
	_check(int(playtest_data.get("failed_step", -1)) == -1,
			"independent_playtest_no_failed_step", playtest_data)
	var report_steps: Array = playtest_data.get("steps", [])
	var value: Dictionary = {}
	if not report_steps.is_empty() and typeof(report_steps[-1]) == TYPE_DICTIONARY:
		var last_step: Dictionary = report_steps[-1]
		var last_data: Dictionary = last_step.get("data", {})
		if typeof(last_data.get("value", {})) == TYPE_DICTIONARY:
			value = last_data.get("value", {})
	_check(int(value.get("coins", -1)) == 1, "independent_playtest_coins", value)
	_check(String(value.get("hud", "")) == "Coins: 1", "independent_playtest_hud", value)
	_check(value.get("coin_alive") == false, "independent_playtest_coin_removed", value)

	# 4. The lead's final report must aggregate both members.
	var team_report := _team_data(host, {"action": "report"})
	var report_text := String(team_report.get("report", ""))
	_check(int(team_report.get("member_count", 0)) == 2, "team_report_member_count", team_report)
	_check(report_text.find("G269_GODOT_DONE") >= 0 and report_text.find("G269_QA_PASS") >= 0,
			"team_report_contains_both", report_text)

	_finish()
