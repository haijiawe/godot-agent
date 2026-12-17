@tool
extends EditorPlugin

# G164 acceptance probe: durable team task history and work-mode restore.
# Three editor launches share the same temp project and user:// directory:
#   1. switch to engine mode, run one team child to completion
#   2. prove mode + history survived, then leave one child running on quit
#   3. prove the running child is marked interrupted and is visible in UI

var failures: Array = []
var probe_session_id := ""
var probe_chat_id := ""
var phase := 1


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G164_PASS=", name)
	else:
		failures.append(name)
		print("G164_FAIL=", name, " ", JSON.stringify(detail))


func _cmdline_value(prefix: String) -> String:
	for arg in OS.get_cmdline_args():
		if arg.begins_with(prefix):
			return arg.substr(prefix.length())
	return ""


func _find_node(root: Node, name: String) -> Node:
	if root == null:
		return null
	if root.name == name:
		return root
	for child in root.get_children():
		var found := _find_node(child, name)
		if found != null:
			return found
	return null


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


func _wait_idle(host) -> void:
	for i in range(8):
		await get_tree().process_frame
	var team_entry := _find_control(EditorInterface.get_base_control(), "ChatTeamBadge") as Button
	if team_entry != null and not team_entry.button_pressed:
		team_entry.emit_signal("pressed")
	for i in range(8):
		await get_tree().process_frame


func _finish(code: int) -> void:
	print("G164_FAILURES=", failures.size())
	print("G164_RESULT=", "PASS" if failures.is_empty() else "FAIL")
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

	var phase_text := _cmdline_value("--g164-phase=")
	if not phase_text.is_empty():
		phase = int(phase_text)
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

	var endpoint := _cmdline_value("--g164-endpoint=")
	if not endpoint.is_empty():
		var config: Dictionary = host.llm_configure({
			"endpoint": endpoint,
			"api_key": "g164-test-key",
			"model": "g164-mock",
			"max_steps": 2,
			"max_tokens": 256,
			"timeout_sec": 20.0,
		})
		_check(bool(config.get("configured", false)), "mock_llm_configured", config)

	if phase == 1:
		await _phase_first(host)
	elif phase == 2:
		await _phase_second(host)
	else:
		await _phase_third(host)

	_finish(0)


func _phase_first(host) -> void:
	var mode: Dictionary = host.set_work_mode("engine")
	_check(bool(mode.get("ok", false)), "phase1_switch_engine", mode)
	_check(String(host.work_mode_state().get("mode", "")) == "engine", "phase1_mode_engine")

	var spawn: Dictionary = host.llm_team_spawn(probe_chat_id, probe_session_id, [
		{"role": "engine-core", "task": "G164_PERSIST_TASK 检查引擎构建脚本并给出证据"},
	], 2, 20000)
	_check(bool(spawn.get("ok", false)), "phase1_spawn_ok", spawn)
	var started: Array = spawn.get("started", [])
	_check(started.size() == 1, "phase1_spawn_count", spawn)
	if started.is_empty():
		return
	var child_id := String(started[0].get("child_id", ""))
	var status := ""
	for i in range(200):
		await get_tree().create_timer(0.05).timeout
		var wait: Dictionary = host.llm_subagent_wait(probe_chat_id, child_id)
		status = String(wait.get("status", ""))
		if bool(wait.get("done", false)):
			break
	_check(status == "done", "phase1_child_done", status)

	var roster: Dictionary = host.llm_team_roster(probe_chat_id)
	var history: Array = roster.get("history", [])
	_check(history.size() == 1, "phase1_history_count", history)
	if not history.is_empty():
		var task: Dictionary = history[0]
		_check(String(task.get("status", "")) == "done", "phase1_history_done", task)
		_check(String(task.get("role", "")) == "engine-core", "phase1_history_role", task)
		_check(String(task.get("text", "")).contains("g164_child_done"), "phase1_history_text", task)
	_check(int(roster.get("summary", {}).get("history_tasks", 0)) == 1, "phase1_summary_history", roster)


func _phase_second(host) -> void:
	var mode: Dictionary = host.work_mode_state()
	_check(String(mode.get("mode", "")) == "engine", "phase2_mode_restored", mode)
	_check(String(mode.get("preset", "")) == "godot-engine-team", "phase2_preset_restored", mode)
	_check(String(mode.get("label", "")) == "引擎开发", "phase2_label_restored", mode)

	var roster: Dictionary = host.llm_team_roster(probe_chat_id)
	var history: Array = roster.get("history", [])
	_check(history.size() == 1, "phase2_history_restored", history)
	if not history.is_empty():
		var task: Dictionary = history[0]
		_check(String(task.get("status", "")) == "done", "phase2_history_done", task)
		_check(String(task.get("text", "")).contains("g164_child_done"), "phase2_history_text", task)
		_check(String(task.get("task", "")).contains("G164_PERSIST_TASK"), "phase2_history_task", task)
	_check(int(roster.get("summary", {}).get("history_tasks", 0)) == 1, "phase2_summary_history", roster)
	var ambient: Dictionary = host.llm_context().get("ambient", {})
	var ambient_history: Array = ambient.get("team_history", [])
	_check(ambient_history.size() >= 1, "phase2_ambient_history", ambient)
	if not ambient_history.is_empty():
		_check(String(ambient_history[0].get("task", "")).contains("G164_PERSIST_TASK"), "phase2_ambient_task", ambient_history[0])

	await _wait_idle(host)
	var status_label := _find_control(EditorInterface.get_base_control(), "AgentsStatus") as Label
	_check(status_label != null and status_label.text.contains("历史 1 项"), "phase2_ui_status", status_label.text if status_label != null else "")
	var roster_label := _find_control(EditorInterface.get_base_control(), "AgentsRoster") as Label
	_check(roster_label != null and roster_label.text.contains("上次"), "phase2_ui_last_line", roster_label.text if roster_label != null else "")
	_check(roster_label != null and roster_label.text.contains("g164_child_done"), "phase2_ui_last_result", roster_label.text if roster_label != null else "")
	var view := _find_control(EditorInterface.get_base_control(), "AgentsLog") as RichTextLabel
	var view_text := ""
	if view != null:
		view_text = view.text + "\n" + view.get_parsed_text()
		print("G164_UI_VIEW text=", view.text.length(), " parsed=", view.get_parsed_text().length(), " visible=", view.is_visible_in_tree())
	_check(view != null and view_text.contains("G164_PERSIST_TASK"), "phase2_ui_history_task", view_text)
	var card := _find_control(EditorInterface.get_base_control(), "RosterCard_engine-core") as Control
	var subtitle: Label = null
	if card != null:
		subtitle = card.get_node_or_null("CardBody/RoleStatus") as Label
	_check(subtitle != null and subtitle.text.contains("完成"), "phase2_ui_card_done", subtitle.text if subtitle != null else "")

	var shot := _cmdline_value("--g164-shot-team=")
	if not shot.is_empty():
		var image := EditorInterface.get_base_control().get_viewport().get_texture().get_image()
		var shot_error := image.save_png(shot)
		_check(shot_error == OK, "phase2_shot_saved", shot_error)

	# Leave this child running: the next editor launch must turn the persisted
	# running record into "interrupted", not keep it as a ghost task. G165 turns
	# auto resume on by default, so this G164 probe explicitly turns it off to
	# keep covering the manual-interrupt path.
	var auto_resume: Dictionary = host.llm_team_auto_resume(probe_chat_id, false)
	_check(bool(auto_resume.get("ok", false)) and not bool(auto_resume.get("auto_resume", true)), "phase2_auto_resume_off", auto_resume)
	var spawn: Dictionary = host.llm_team_spawn(probe_chat_id, probe_session_id, [
		{"role": "renderer", "task": "G164_INTERRUPT_TASK 检查渲染管线"},
	], 2, 20000)
	_check(bool(spawn.get("ok", false)), "phase2_spawn_interrupt", spawn)


func _phase_third(host) -> void:
	var mode: Dictionary = host.work_mode_state()
	_check(String(mode.get("mode", "")) == "engine", "phase3_mode_restored", mode)
	var roster: Dictionary = host.llm_team_roster(probe_chat_id)
	var history: Array = roster.get("history", [])
	_check(history.size() == 2, "phase3_history_count", history)
	var interrupted := 0
	var newest_status := ""
	for i in range(history.size()):
		if typeof(history[i]) != TYPE_DICTIONARY:
			continue
		var task: Dictionary = history[i]
		if i == 0:
			newest_status = String(task.get("status", ""))
		if String(task.get("status", "")) == "interrupted":
			interrupted += 1
	_check(newest_status == "interrupted", "phase3_newest_interrupted", newest_status)
	_check(interrupted == 1, "phase3_interrupted_count", interrupted)
	_check(int(roster.get("summary", {}).get("history_interrupted", 0)) == 1, "phase3_summary_interrupted", roster)
	var ambient: Dictionary = host.llm_context().get("ambient", {})
	var ambient_history: Array = ambient.get("team_history", [])
	_check(ambient_history.size() >= 2, "phase3_ambient_history", ambient)
	if not history.is_empty() and typeof(history[0]) == TYPE_DICTIONARY:
		var task: Dictionary = history[0]
		var error_text := String(task.get("error", ""))
		# The interruption message is localized, so assert its meaning instead of
		# the locale's wording: an isolated run has no translated tool locale.
		_check(error_text.contains("重启") or error_text.to_lower().contains("restart"), "phase3_error_reason", task)
		_check(String(task.get("task", "")).contains("G164_INTERRUPT_TASK"), "phase3_interrupted_task", task)

	await _wait_idle(host)
	var status_label := _find_control(EditorInterface.get_base_control(), "AgentsStatus") as Label
	_check(status_label != null and status_label.text.contains("历史 2 项"), "phase3_ui_status", status_label.text if status_label != null else "")
	var roster_label := _find_control(EditorInterface.get_base_control(), "AgentsRoster") as Label
	_check(roster_label != null and roster_label.text.contains("上次"), "phase3_ui_last_line", roster_label.text if roster_label != null else "")
	_check(roster_label != null and roster_label.text.contains("已中断"), "phase3_ui_last_result", roster_label.text if roster_label != null else "")
	var view := _find_control(EditorInterface.get_base_control(), "AgentsLog") as RichTextLabel
	var view_text := ""
	if view != null:
		view_text = view.text + "\n" + view.get_parsed_text()
	_check(view != null and view_text.contains("已中断"), "phase3_ui_interrupted", view_text)
	var card := _find_control(EditorInterface.get_base_control(), "RosterCard_renderer") as Control
	var subtitle: Label = null
	if card != null:
		subtitle = card.get_node_or_null("CardBody/RoleStatus") as Label
	_check(subtitle != null and subtitle.text.contains("已中断"), "phase3_ui_card_interrupted", subtitle.text if subtitle != null else "")

	var shot := _cmdline_value("--g164-shot-team=")
	if not shot.is_empty():
		var image := EditorInterface.get_base_control().get_viewport().get_texture().get_image()
		var shot_error := image.save_png(shot)
		_check(shot_error == OK, "phase3_shot_saved", shot_error)
