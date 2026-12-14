@tool
extends EditorPlugin

# G271 acceptance probe:
# - nested timeout: an orchestrator child spawns a grandchild that exceeds its
#   own timeout; the parent must see the timeout instead of hanging;
# - crash recovery: a team task is left running when the editor process is
#   killed; after restart it must be projected as interrupted.

var failures: Array = []
var checks := 0
var probe_session_id := ""
var probe_chat_id := ""


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	checks += 1
	if condition:
		print("G271_CHECK=", name, " PASS")
	else:
		failures.append(name)
		print("G271_FAIL=", name, " ", JSON.stringify(detail))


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


func _wait_child(host, chat_id: String, child_id: String, ticks: int = 900) -> Dictionary:
	var state: Dictionary = {}
	for _i in range(ticks):
		await get_tree().create_timer(0.05).timeout
		state = host.llm_subagent_wait(chat_id, child_id)
		if bool(state.get("done", false)):
			return state
	return state


func _finish() -> void:
	print("G271_CHECKS=", checks)
	print("G271_FAILURES=", failures.size())
	print("G271_RESULT=", "PASS" if failures.is_empty() else "FAIL")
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
	var snapshot: Dictionary = host.get_snapshot()
	probe_session_id = String(snapshot.get("session_id", ""))
	probe_chat_id = String(host.llm_chats().get("active_id", ""))
	_check(not probe_session_id.is_empty(), "session_present", snapshot)
	_check(not probe_chat_id.is_empty(), "chat_present")
	if probe_session_id.is_empty() or probe_chat_id.is_empty():
		_finish()
		return

	var mode := _cmdline_value("--g271-mode=")
	if mode == "hold":
		_phase_hold(host)
		return
	if mode == "report":
		_phase_report(host)
		return
	await _phase_nested(host)


func _configure(host) -> void:
	var endpoint := _cmdline_value("--g271-endpoint=")
	_check(not endpoint.is_empty(), "mock_endpoint", endpoint)
	var config: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"api_key": "g271-test-key",
		"model": "g271-mock",
		"max_steps": 4,
		"max_tokens": 256,
		"timeout_sec": 30.0,
	})
	_check(bool(config.get("configured", false)), "mock_llm_configured", config)


func _phase_nested(host) -> void:
	var roles: Dictionary = host.llm_set_roles(probe_chat_id, ["orchestrator"])
	_check(bool(roles.get("ok", false)), "nested_roles", roles)
	_configure(host)
	host.llm_reset()

	var spawn: Dictionary = host.llm_subagent_spawn(
		probe_chat_id, probe_session_id, "G271_NESTED_PARENT", [], 4, 30000
	)
	_check(bool(spawn.get("ok", false)), "nested_parent_spawn", spawn)
	var parent_id := String(spawn.get("child_id", ""))
	_check(not parent_id.is_empty(), "nested_parent_id", spawn)
	if parent_id.is_empty():
		_finish()
		return

	var parent_done: Dictionary = await _wait_child(host, probe_chat_id, parent_id)
	_check(String(parent_done.get("status", "")) == "done", "nested_parent_done", parent_done)
	_check(String(parent_done.get("text", "")).find("G271_PARENT_TIMEOUT_OK") >= 0,
			"nested_parent_reports_timeout", parent_done)

	var grandchildren: Array = host.llm_subagents(parent_id)
	var grand: Dictionary = {}
	if not grandchildren.is_empty() and typeof(grandchildren[0]) == TYPE_DICTIONARY:
		grand = grandchildren[0]
	_check(grandchildren.size() == 1, "nested_grandchild_count", grandchildren)
	_check(String(grand.get("status", "")) == "timeout", "nested_grandchild_timeout", grand)
	_check(String(grand.get("error", "")).find("exceeded") >= 0, "nested_grandchild_error", grand)
	var grand_id := String(grand.get("child_id", ""))
	if not grand_id.is_empty():
		var root_wait: Dictionary = host.llm_subagent_wait(probe_chat_id, grand_id)
		_check(bool(root_wait.get("ok", false)) and String(root_wait.get("status", "")) == "timeout",
				"nested_root_sees_timeout", root_wait)

	_finish()


func _phase_hold(host) -> void:
	var roles: Dictionary = host.llm_set_roles(probe_chat_id, ["orchestrator"])
	_check(bool(roles.get("ok", false)), "hold_roles", roles)
	# Do not let G165 auto-resume this task on the next start; this phase is
	# testing the interrupted projection, not the queue's retry path.
	var auto_resume: Dictionary = host.llm_team_auto_resume(probe_chat_id, false)
	_check(bool(auto_resume.get("ok", false)), "hold_auto_resume_off", auto_resume)
	_configure(host)

	var spawn: Dictionary = host.llm_team_spawn(probe_chat_id, probe_session_id, [
		{"role": "godot", "task": "G271_HOLD 等待编辑器被强制终止"},
	], 1, 30000)
	_check(bool(spawn.get("ok", false)), "hold_spawn_ok", spawn)
	var started: Array = spawn.get("started", [])
	_check(started.size() == 1, "hold_started_one", spawn)
	var child_id := ""
	if not started.is_empty() and typeof(started[0]) == TYPE_DICTIONARY:
		child_id = String(started[0].get("child_id", ""))
	_check(not child_id.is_empty(), "hold_child_id", spawn)
	var marker := FileAccess.open("res://g271_hold_ready.txt", FileAccess.WRITE)
	if marker != null:
		marker.store_string(child_id)
		marker.close()
	_check(marker != null, "hold_marker_written")
	if child_id.is_empty():
		_finish()
		return

	# Keep the process alive until the driver kills it.
	for _i in range(1200):
		await get_tree().create_timer(0.1).timeout


func _phase_report(host) -> void:
	var roster: Dictionary = host.llm_team_roster(probe_chat_id)
	var history: Array = roster.get("history", [])
	print("G271_CRASH_HISTORY=", JSON.stringify(history))
	var target: Dictionary = {}
	for item in history:
		if typeof(item) == TYPE_DICTIONARY and String(item.get("task", "")).find("G271_HOLD") >= 0:
			target = item
			break
	_check(not target.is_empty(), "crash_history_found", history)
	_check(String(target.get("status", "")) == "interrupted", "crash_status_interrupted", target)
	var crash_error := String(target.get("error", ""))
	# Localized message: accept the meaning, not one language's wording.
	_check(crash_error.find("重启") >= 0 or crash_error.to_lower().find("restart") >= 0, "crash_error_mentions_restart", target)
	print("G271_CRASH_STATUS=", String(target.get("status", "")))
	_finish()
