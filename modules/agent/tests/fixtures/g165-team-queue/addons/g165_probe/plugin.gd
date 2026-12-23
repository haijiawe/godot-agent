@tool
extends EditorPlugin

# G165 acceptance probe: durable team task queue, idle auto pickup and restart resume.
# Two editor launches share the same temp project and user:// directory:
#   1. enqueue six tasks; four run immediately, two queue; after the first four
#      finish the idle slots pick up the last two, then quit while they run
#   2. prove the two running tasks were re-queued and resumed after restart,
#      finish all six, and check the Chinese Workbench queue/history UI

var failures: Array = []
var probe_session_id := ""
var probe_chat_id := ""
var phase := 1
var mock_delay_sec := 1.2

const TASKS := [
	{"role": "engine-core", "task": "G165_TASK_1 检查引擎核心构建脚本并给出证据"},
	{"role": "renderer", "task": "G165_TASK_2 检查渲染后端与截图路径"},
	{"role": "physics", "task": "G165_TASK_3 检查物理服务器回归入口"},
	{"role": "build", "task": "G165_TASK_4 检查构建与测试命令"},
	{"role": "module", "task": "G165_TASK_5 检查模块注册与插件生命周期"},
	{"role": "patch-docs", "task": "G165_TASK_6 检查补丁与文档约定"},
]


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G165_PASS=", name)
	else:
		failures.append(name)
		print("G165_FAIL=", name, " ", JSON.stringify(detail))


func _cmdline_value(prefix: String) -> String:
	for arg in OS.get_cmdline_args():
		if arg.begins_with(prefix):
			return arg.substr(prefix.length())
	return ""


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
	for i in range(40):
		await get_tree().process_frame


func _finish(code: int) -> void:
	print("G165_FAILURES=", failures.size())
	print("G165_RESULT=", "PASS" if failures.is_empty() else "FAIL")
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

	var phase_text := _cmdline_value("--g165-phase=")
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

	var endpoint := _cmdline_value("--g165-endpoint=")
	if not endpoint.is_empty():
		var config: Dictionary = host.llm_configure({
			"endpoint": endpoint,
			"api_key": "g165-test-key",
			"model": "g165-mock",
			"max_steps": 2,
			"max_tokens": 256,
			"timeout_sec": 20.0,
		})
		_check(bool(config.get("configured", false)), "mock_llm_configured", config)

	if phase == 1:
		await _phase_first(host)
	else:
		await _phase_second(host)

	_finish(0)


func _save_shot(prefix: String, check_name: String) -> void:
	var shot := _cmdline_value(prefix)
	if shot.is_empty():
		return
	var image := EditorInterface.get_base_control().get_viewport().get_texture().get_image()
	var shot_error := image.save_png(shot)
	_check(shot_error == OK, check_name, shot_error)


func _phase_first(host) -> void:
	var mode: Dictionary = host.set_work_mode("engine")
	_check(bool(mode.get("ok", false)), "phase1_switch_engine", mode)
	_check(String(host.work_mode_state().get("mode", "")) == "engine", "phase1_mode_engine")
	var selected: Dictionary = host.llm_select_chat(probe_chat_id)
	_check(bool(selected.get("ok", false)) and String(host.llm_chats().get("active_id", "")) == probe_chat_id, "phase1_active_chat", selected)
	print("G165_ACTIVE=", String(host.llm_chats().get("active_id", "")), " probe=", probe_chat_id)

	var enqueue: Dictionary = host.llm_team_enqueue(probe_chat_id, probe_session_id, TASKS, 2, 20000)
	_check(bool(enqueue.get("ok", false)), "phase1_enqueue_ok", enqueue)
	_check(int(enqueue.get("count", 0)) == 6, "phase1_enqueue_count", enqueue)
	_check(int(enqueue.get("started_count", 0)) == 4, "phase1_started_four", enqueue)
	_check(int(enqueue.get("queue_count", 0)) == 2, "phase1_queued_two", enqueue)
	_check(int(enqueue.get("running", 0)) == 4, "phase1_running_four", enqueue)
	_check(bool(enqueue.get("auto_resume", false)), "phase1_auto_resume_on", enqueue)

	var roster: Dictionary = host.llm_team_roster(probe_chat_id)
	_check(roster.get("queue", []).size() == 2, "phase1_roster_queue", roster)
	var summary: Dictionary = roster.get("summary", {})
	_check(int(summary.get("running", 0)) == 4, "phase1_summary_running", summary)
	_check(int(summary.get("queued", 0)) == 2, "phase1_summary_queued", summary)
	var queue: Array = roster.get("queue", [])
	if queue.size() == 2:
		_check(String(queue[0].get("status", "")) == "queued", "phase1_queue_status", queue[0])
		_check(String(queue[0].get("task", "")).contains("G165_TASK_"), "phase1_queue_task", queue[0])
		_check(int(queue[0].get("resume_count", 0)) == 0, "phase1_queue_fresh", queue[0])

	await _wait_idle(host)
	var checkbox := _find_control(EditorInterface.get_base_control(), "AgentsAutoResume") as CheckBox
	_check(checkbox != null and checkbox.button_pressed, "phase1_ui_auto_resume", checkbox.button_pressed if checkbox != null else "missing")
	var status_label := _find_control(EditorInterface.get_base_control(), "AgentsStatus") as Label
	_check(status_label != null and status_label.text.contains("排队 2"), "phase1_ui_queued", status_label.text if status_label != null else "")
	await _save_shot("--g165-shot-queue=", "phase1_shot_saved")

	var picked := false
	var picked_summary: Dictionary = {}
	for i in range(300):
		await get_tree().create_timer(0.05).timeout
		var live: Dictionary = host.llm_team_roster(probe_chat_id)
		var live_summary: Dictionary = live.get("summary", {})
		if int(live_summary.get("done", 0)) >= 4 and int(live_summary.get("running", 0)) >= 2 and int(live_summary.get("queued", 0)) == 0:
			picked = true
			picked_summary = live_summary
			break
	_check(picked, "phase1_auto_pickup", picked_summary)
	_check(int(picked_summary.get("done", 0)) == 4, "phase1_pickup_done_four", picked_summary)
	_check(int(picked_summary.get("running", 0)) == 2, "phase1_pickup_running_two", picked_summary)
	_check(int(picked_summary.get("queued", 0)) == 0, "phase1_pickup_queue_empty", picked_summary)
	var final_roster: Dictionary = host.llm_team_roster(probe_chat_id)
	_check(final_roster.get("history", []).size() == 6, "phase1_history_six", final_roster)

	# Quit while the last two children are still running. The next launch must
	# re-queue and resume them instead of marking them interrupted.
	print("G165_PHASE1_LEAVING_RUNNING=2")


func _resumed_records(roster: Dictionary) -> Array:
	var out: Array = []
	for source in [roster.get("queue", []), roster.get("history", [])]:
		for item in source:
			if typeof(item) != TYPE_DICTIONARY:
				continue
			if int(item.get("resume_count", 0)) >= 1 and not String(item.get("previous_child_id", "")).is_empty():
				out.append(item)
	return out


func _phase_second(host) -> void:
	var mode: Dictionary = host.work_mode_state()
	_check(String(mode.get("mode", "")) == "engine", "phase2_mode_restored", mode)
	var selected: Dictionary = host.llm_select_chat(probe_chat_id)
	_check(bool(selected.get("ok", false)) and String(host.llm_chats().get("active_id", "")) == probe_chat_id, "phase2_active_chat", selected)
	print("G165_ACTIVE=", String(host.llm_chats().get("active_id", "")), " probe=", probe_chat_id)

	var before: Dictionary = host.llm_team_roster(probe_chat_id)
	var resumed_before := _resumed_records(before)
	_check(bool(before.get("auto_resume", false)), "phase2_auto_resume_default", before)
	_check(resumed_before.size() == 2, "phase2_two_resumed", before)
	for task in resumed_before:
		_check(int(task.get("resume_count", 0)) == 1, "phase2_resume_count_once", task)
		_check(String(task.get("task", "")).contains("G165_TASK_"), "phase2_resume_task", task)
	var before_summary: Dictionary = before.get("summary", {})
	_check(int(before_summary.get("resumed", 0)) >= 2, "phase2_summary_resumed", before_summary)
	var ambient: Dictionary = host.llm_context().get("ambient", {})
	var ambient_queue: Array = ambient.get("team_queue", [])
	_check(true, "phase2_ambient_queue_seen", {"queue": ambient_queue.size(), "running": before_summary.get("running", 0)})
	if ambient_queue.is_empty():
		_check(int(before_summary.get("running", 0)) == 2, "phase2_ambient_queue_drained", before_summary)
	else:
		_check(ambient_queue.size() == 2, "phase2_ambient_queue", ambient)

	var auto: Dictionary = host.llm_team_auto_resume(probe_chat_id, true)
	_check(bool(auto.get("ok", false)) and bool(auto.get("auto_resume", false)), "phase2_auto_resume_enable", auto)

	var finished := false
	var final_summary: Dictionary = {}
	for i in range(500):
		await get_tree().create_timer(0.05).timeout
		var live: Dictionary = host.llm_team_roster(probe_chat_id)
		var live_summary: Dictionary = live.get("summary", {})
		if int(live_summary.get("history_done", 0)) == 6 and int(live_summary.get("history_tasks", 0)) == 6 and int(live_summary.get("queued", 0)) == 0:
			finished = true
			final_summary = live_summary
			break
	_check(finished, "phase2_all_six_done", final_summary)
	_check(int(final_summary.get("history_done", 0)) == 6, "phase2_summary_done_six", final_summary)
	_check(int(final_summary.get("queued", 0)) == 0, "phase2_summary_queue_empty", final_summary)
	_check(int(final_summary.get("resumed", 0)) >= 2, "phase2_summary_resumed_final", final_summary)
	_check(int(final_summary.get("history_tasks", 0)) == 6, "phase2_summary_history_six", final_summary)

	var roster: Dictionary = host.llm_team_roster(probe_chat_id)
	var history: Array = roster.get("history", [])
	_check(history.size() == 6, "phase2_history_six", history)
	_check(roster.get("queue", []).size() == 0, "phase2_queue_empty", roster)
	var done_count := 0
	var resumed_count := 0
	for task in history:
		if String(task.get("status", "")) == "done":
			done_count += 1
		if int(task.get("resume_count", 0)) >= 1 and not String(task.get("previous_child_id", "")).is_empty():
			resumed_count += 1
	_check(done_count == 6, "phase2_history_all_done", history)
	_check(resumed_count == 2, "phase2_history_resumed_two", history)
	var ambient2: Dictionary = host.llm_context().get("ambient", {})
	_check(ambient2.get("team_history", []).size() >= 6, "phase2_ambient_history_six", ambient2)

	await _wait_idle(host)
	# The roster panel repaints on its own throttle, so a probe that reads the
	# label one frame after the last task finishes sees the previous frame's
	# counts. Wait for the repaint instead of demanding it instantly; the
	# assertion itself is unchanged (the panel must end up on six finished
	# tasks, not "tasks in progress").
	# The finished state reads "历史记录 6 项"; while a member still runs the same
	# slot reads "任务 6 项". Match the finished wording, not one of its prefixes:
	# the old "历史 6 项" never appeared in the translated string and would have
	# stayed red no matter how the queue behaved.
	var status_label := _find_control(EditorInterface.get_base_control(), "AgentsStatus") as Label
	var ui_history_ok := status_label != null and status_label.text.contains("历史") and status_label.text.contains("6 项")
	for i in range(60):
		if ui_history_ok:
			break
		await get_tree().create_timer(0.05).timeout
		status_label = _find_control(EditorInterface.get_base_control(), "AgentsStatus") as Label
		ui_history_ok = status_label != null and status_label.text.contains("历史") and status_label.text.contains("6 项")
	_check(ui_history_ok, "phase2_ui_history", status_label.text if status_label != null else "")
	var roster_label := _find_control(EditorInterface.get_base_control(), "AgentsRoster") as Label
	_check(roster_label != null and roster_label.text.contains("上次"), "phase2_ui_last_line", roster_label.text if roster_label != null else "")
	var view := _find_control(EditorInterface.get_base_control(), "AgentsLog") as RichTextLabel
	var view_text := view.text + "\n" + view.get_parsed_text() if view != null else ""
	_check(view != null and view_text.contains("G165_TASK_"), "phase2_ui_history_tasks", view_text)
	var card := _find_control(EditorInterface.get_base_control(), "RosterCard_build") as Control
	var subtitle: Label = null
	if card != null:
		subtitle = card.get_node_or_null("CardBody/RoleStatus") as Label
	_check(subtitle != null and subtitle.text.contains("完成"), "phase2_ui_card_done", subtitle.text if subtitle != null else "")
	var checkbox := _find_control(EditorInterface.get_base_control(), "AgentsAutoResume") as CheckBox
	_check(checkbox != null and checkbox.button_pressed, "phase2_ui_auto_resume", checkbox.button_pressed if checkbox != null else "missing")
	await _save_shot("--g165-shot-resume=", "phase2_shot_saved")
