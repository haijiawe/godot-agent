@tool
extends EditorPlugin

# G211 probe: the workbench must be driven by real task and team state, not by
# an empty mock. It creates a real four-step plan, completes two steps through
# real workspace.read calls, enqueues real team tasks, then opens the surface.

var failures: Array = []
var base: Control

const PLAN_TITLE := "G211 工作台真实数据"
const STEP_INTENTS := ["读取工程配置", "读取入口脚本", "搭建场景结构", "跑通验收脚本"]


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G211_PASS=", name)
	else:
		failures.append(name)
		print("G211_FAIL=", name, " ", JSON.stringify(detail))


func _cmdline_value(prefix: String) -> String:
	for arg in OS.get_cmdline_args():
		if arg.begins_with(prefix):
			return arg.substr(prefix.length())
	return ""


func _find_control(root: Node, name: String) -> Control:
	if root == null:
		return null
	var control := root as Control
	if control != null and String(control.name) == name:
		return control
	for child in root.get_children():
		var found := _find_control(child, name)
		if found != null:
			return found
	return null


func _save_shot(prefix: String, check_name: String) -> void:
	var shot := _cmdline_value(prefix)
	if shot.is_empty():
		return
	var image := base.get_viewport().get_texture().get_image()
	var error := image.save_png(shot)
	_check(error == OK, check_name, error)


func _finish(code: int) -> void:
	print("G211_FAILURES=", failures.size())
	print("G211_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(code if failures.is_empty() else 2)


func _enter_tree() -> void:
	call_deferred("_run")


func _run() -> void:
	var fs = EditorInterface.get_resource_filesystem()
	var waited := 0
	while fs != null and fs.is_scanning() and waited < 600:
		await get_tree().process_frame
		waited += 1
	for i in range(36):
		await get_tree().process_frame

	base = EditorInterface.get_base_control()
	var host = Engine.get_singleton("AgentHost")
	_check(host != null, "host_present")
	if host == null:
		_finish(2)
		return
	var mode: Dictionary = host.set_work_mode("engine")
	_check(bool(mode.get("ok", false)), "engine_mode_set", mode)
	for i in range(40):
		await get_tree().process_frame

	var chats: Dictionary = host.llm_chats()
	var chat_id: String = String(chats.get("active_id", ""))
	_check(not chat_id.is_empty(), "chat_id_present", chat_id)
	var paused: Dictionary = host.llm_team_auto_resume(chat_id, false)
	_check(bool(paused.get("ok", false)), "auto_resume_off", paused)

	var planned: Dictionary = host.call_tool("task.plan", {
		"title": PLAN_TITLE,
		"steps": [
			{"id": "s1", "intent": STEP_INTENTS[0], "tool": "workspace.read", "match": {"path": "project.godot"}},
			{"id": "s2", "intent": STEP_INTENTS[1], "tool": "workspace.read", "match": {"path": "project.godot"}},
			{"id": "s3", "intent": STEP_INTENTS[2], "tool": "workspace.read", "match": {"path": "project.godot"}},
			{"id": "s4", "intent": STEP_INTENTS[3], "tool": "workspace.read", "match": {"path": "project.godot"}},
		],
		"acceptance": ["四步全部完成"],
	}, false, false)
	var plan: Dictionary = planned.get("data", {}) if planned.get("data") is Dictionary else {}
	_check(bool(planned.get("ok", false)) and bool(plan.get("applied", false)), "plan_applied", planned)
	_check(String(plan.get("task_id", "")).begins_with("task-"), "plan_id", plan)

	for i in range(2):
		var read: Dictionary = host.call_tool("workspace.read", {"path": "project.godot"}, false, false)
		_check(bool(read.get("ok", false)), "step_read_%d" % i, read)
	for i in range(8):
		await get_tree().process_frame

	var snapshot: Dictionary = host.get_snapshot()
	var task: Dictionary = snapshot.get("task", {}) if snapshot.get("task") is Dictionary else {}
	var steps: Array = task.get("steps", []) if task.get("steps") is Array else []
	var done := 0
	for step in steps:
		if step is Dictionary and String(step.get("state", "")) == "done":
			done += 1
	_check(done == 2 and steps.size() == 4, "plan_two_of_four", {"done": done, "steps": steps.size(), "task": task})

	var queue_tasks: Array = []
	for i in range(12):
		queue_tasks.append({
			"role": "engine-core",
			"task": "队列任务 %d：检查第 %d 个场景节点的引用与命名" % [i + 1, i + 1],
		})
	var enqueued: Dictionary = host.llm_team_enqueue(chat_id, "", queue_tasks, 2, 60000)
	_check(bool(enqueued.get("ok", false)), "team_enqueued", enqueued)
	var roster_before: Dictionary = host.llm_team_roster(chat_id)
	var queue_before: Array = roster_before.get("queue", []) if roster_before.get("queue") is Array else []
	print("G211_QUEUE_BEFORE=", queue_before.size())
	_check(queue_before.size() > 8, "team_queue_over_eight", queue_before.size())

	var workbench := _find_control(base, "WorkbenchSurface") as Control
	var header_more := _find_control(base, "AgentHeaderMore") as MenuButton
	_check(workbench != null and header_more != null, "workbench_controls_present")
	if workbench == null or header_more == null:
		_finish(2)
		return
	header_more.get_popup().id_pressed.emit(9)
	for i in range(3):
		await get_tree().process_frame
	_check(workbench.visible, "workbench_visible")

	var subtitle := _find_control(workbench, "WorkbenchSubtitle") as Label
	var subtitle_text := subtitle.text if subtitle != null else String()
	_check(subtitle_text.find(PLAN_TITLE) >= 0 and subtitle_text.find("2/4 步") >= 0,
			"workbench_subtitle_real", subtitle_text)
	var head_badge := _find_control(workbench, "WorkbenchHeadBadge") as Label
	var badge_text := head_badge.text if head_badge != null else String()
	_check(head_badge != null and badge_text.find("排队 12") >= 0, "workbench_head_badge", badge_text)
	var hub_tasks_meta := _find_control(workbench, "WorkbenchHubTasksMeta") as Label
	_check(hub_tasks_meta != null and hub_tasks_meta.text.find("2/4 步") >= 0, "workbench_hub_tasks_meta",
			hub_tasks_meta.text if hub_tasks_meta != null else "missing")
	var hub_team_meta := _find_control(workbench, "WorkbenchHubTeamMeta") as Label
	_check(hub_team_meta != null and hub_team_meta.text.find("排队 12") >= 0, "workbench_hub_team_meta",
			hub_team_meta.text if hub_team_meta != null else "missing")
	var hub_tasks_entry := _find_control(workbench, "WorkbenchHubTasks") as Button
	if hub_tasks_entry != null:
		hub_tasks_entry.pressed.emit()
	for i in range(6):
		await get_tree().process_frame
	var tasks_page := _find_control(workbench, "WorkbenchPageTasks") as Control
	_check(tasks_page != null and tasks_page.is_visible_in_tree(), "tasks_page_visible")

	var progress := _find_control(workbench, "WorkbenchTaskProgress") as ProgressBar
	_check(progress != null and progress.visible, "task_progress_visible")
	if progress != null:
		_check(int(progress.max_value) == 4 and int(progress.value) == 2, "task_progress_two_of_four",
				{"max": progress.max_value, "value": progress.value})
	var task_log := _find_control(workbench, "WorkbenchTaskCardLog") as RichTextLabel
	var task_text := task_log.get_parsed_text() if task_log != null else String()
	print("G211_TASK_LOG class=", task_log.get_class() if task_log != null else "missing",
			" chars=", task_log.get_total_character_count() if task_log != null else -1,
			" paras=", task_log.get_paragraph_count() if task_log != null else -1,
			" text=", task_text.replace("\n", " | "))
	var task_title := _find_control(workbench, "WorkbenchTaskCardTitle") as Label
	_check(task_title != null and task_title.text.find(PLAN_TITLE) >= 0,
			"task_title_in_card", task_title.text if task_title != null else "missing")
	_check(task_text.find("下一步：s3") >= 0 and task_text.find("✓ s1") < 0, "task_next_step_in_card", task_text)
	var task_status := _find_control(workbench, "WorkbenchTaskCardStatus") as Label
	_check(task_status != null and task_status.size.x >= 80 and task_status.text.find("2/4") >= 0,
			"task_status_visible", {"size": task_status.size.x if task_status != null else 0,
			"text": task_status.text if task_status != null else String()})
	# Chrome copy is TTR'd and now ships in English ("Steps" / "Collapse" /
	# "View all"); the step and queue text below is tool-produced and still Chinese.
	var steps_open := ["步骤", "Steps"]
	var steps_closed := ["收起", "Collapse"]
	var queue_open := ["查看全部", "View all"]
	var task_steps := _find_control(workbench, "WorkbenchTaskSteps") as Button
	_check(task_steps != null and task_steps.visible and task_steps.text in steps_open,
			"task_steps_toggle", task_steps.text if task_steps != null else "missing")
	if task_steps != null:
		task_steps.pressed.emit()
		for i in range(2):
			await get_tree().process_frame
		var expanded_text := task_log.get_parsed_text()
		_check(expanded_text.find("✓ s1") >= 0 and expanded_text.find("✓ s2") >= 0,
				"task_done_steps_in_card", expanded_text)
		_check(task_steps.text in steps_closed, "task_steps_expanded", task_steps.text)
		task_steps.pressed.emit()
		for i in range(2):
			await get_tree().process_frame
		_check(task_log.get_parsed_text().find("下一步：s3") >= 0 and task_steps.text in steps_open,
				"task_steps_collapsed", task_steps.text)

	var next_log := _find_control(workbench, "WorkbenchNextLog") as RichTextLabel
	var next_text := next_log.get_parsed_text() if next_log != null else String()
	_check(next_text.find("继续执行下一步：" + STEP_INTENTS[2]) >= 0, "next_suggestion_real", next_text)
	var next_action := _find_control(workbench, "WorkbenchNextAction") as Button
	_check(next_action != null and next_action.visible and next_action.text == "运行",
			"next_action_visible", next_action.text if next_action != null else "missing")
	var next_title := _find_control(workbench, "WorkbenchNextTitle") as Label
	_check(next_title != null and next_title.text == "下一步", "next_title_real",
			next_title.text if next_title != null else "missing")
	var more := _find_control(workbench, "WorkbenchMore") as MenuButton
	_check(more != null and more.get_popup().item_count == 3, "workbench_more_menu",
			more.get_popup().item_count if more != null else -1)

	var queue_action := _find_control(workbench, "WorkbenchQueueCardAction") as Button
	_check(queue_action != null and queue_action.visible, "queue_expand_visible")
	var queue_log := _find_control(workbench, "WorkbenchQueueCardLog") as RichTextLabel
	var queue_text := queue_log.get_parsed_text() if queue_log != null else String()
	_check(queue_text.find("队列任务 1") >= 0, "queue_first_item", queue_text)
	var queue_row := _find_control(workbench, "WorkbenchQueueRow1") as Button
	_check(queue_row != null and queue_row.visible and queue_row.size.y >= 30, "queue_row_real",
			queue_row.size.y if queue_row != null else -1)
	if queue_row != null:
		queue_row.pressed.emit()
		for i in range(2):
			await get_tree().process_frame
		var details := workbench.find_child("WorkbenchRowDetails", true, false) as AcceptDialog
		var details_text := workbench.find_child("WorkbenchRowDetailsText", true, false) as RichTextLabel
		_check(details != null and details.visible and details_text != null
				and details_text.get_parsed_text().find("队列任务 1") >= 0,
				"queue_row_click", details_text.get_parsed_text() if details_text != null else "missing")
		if details != null:
			details.hide()
	if queue_action != null and queue_log != null:
		_check(queue_action.text in queue_open, "queue_action_collapsed", queue_action.text)
		queue_action.pressed.emit()
		for i in range(2):
			await get_tree().process_frame
		var expanded_text := queue_log.get_parsed_text()
		_check(queue_action.text in steps_closed, "queue_action_expanded", queue_action.text)
		_check(expanded_text.find("队列任务 9") >= 0, "queue_expanded_nine", expanded_text)
		queue_action.pressed.emit()
		for i in range(2):
			await get_tree().process_frame
		_check(queue_action.text in queue_open, "queue_collapsed_again", queue_action.text)

	var tasks_back := _find_control(workbench, "WorkbenchPageTasksBack") as Button
	if tasks_back != null:
		tasks_back.pressed.emit()
	for i in range(4):
		await get_tree().process_frame
	var hub_team_entry := _find_control(workbench, "WorkbenchHubTeam") as Button
	if hub_team_entry != null:
		hub_team_entry.pressed.emit()
	for i in range(6):
		await get_tree().process_frame
	var team_page := _find_control(workbench, "WorkbenchPageTeam") as Control
	_check(team_page != null and team_page.is_visible_in_tree(), "team_page_visible")

	var team_active_before := _find_control(workbench, "AgentsActive") as Control
	_check(team_active_before != null and team_active_before.is_visible_in_tree()
			and team_active_before.get_child_count() > 1, "team_activity_shows_queue",
			team_active_before.get_child_count() if team_active_before != null else "missing")
	var team_actions := _find_control(workbench, "AgentsActions") as HFlowContainer
	_check(team_actions != null, "team_actions_wrap_container")
	var team_log_toggle := _find_control(workbench, "AgentsLogToggle") as Button
	_check(team_log_toggle != null and team_log_toggle.is_visible_in_tree(), "team_log_toggle_visible")
	var agents_log_view := _find_control(workbench, "AgentsLog") as RichTextLabel
	_check(agents_log_view != null and not agents_log_view.is_visible_in_tree(), "team_log_collapsed_default")
	if team_log_toggle != null:
		team_log_toggle.pressed.emit()
		for i in range(3):
			await get_tree().process_frame
		_check(agents_log_view != null and agents_log_view.is_visible_in_tree(), "team_log_expands")
		team_log_toggle.pressed.emit()
		for i in range(3):
			await get_tree().process_frame
		_check(agents_log_view != null and not agents_log_view.is_visible_in_tree(), "team_log_collapses")
	var team_log := _find_control(workbench, "WorkbenchTeamCardLog") as RichTextLabel
	var team_text := team_log.get_parsed_text() if team_log != null else String()
	print("G211_TEAM_TEXT=", team_text.replace("\n", " | "))
	_check(team_text.find("队列已暂停") >= 0, "team_paused_hint", team_text)
	_check(team_text.find("引擎核心") >= 0, "team_roles_real", team_text)
	var footer_hint := _find_control(workbench, "WorkbenchFooterHint") as Label
	var footer_text := footer_hint.text if footer_hint != null else String()
	_check(footer_text.find("运行 0") >= 0 and footer_text.find("排队 12") >= 0 and footer_text.find("自动续跑关") >= 0,
			"footer_status_real", footer_text)
	var activity_row := _find_control(workbench, "WorkbenchActivityRow1") as Button
	_check(activity_row != null and activity_row.visible and activity_row.size.y >= 20, "activity_row_real",
			activity_row.size.y if activity_row != null else -1)

	for i in range(4):
		await get_tree().process_frame
	_save_shot("--g211-shot=", "shot_saved")
	await get_tree().process_frame

	# The driver runs a local socket that accepts this request and never answers,
	# so the real child stays "running" while the member rows are asserted.
	var endpoint := _cmdline_value("--g211-llm-endpoint=")
	_check(not endpoint.is_empty(), "llm_endpoint_present", endpoint)
	host.llm_configure({
		"provider": "custom",
		"api_style": "openai",
		"endpoint": endpoint,
		"api_key": "g211-test",
		"api_key_required": true,
		"model": "g211-test",
		"enabled": true,
	})
	var spawned: Dictionary = host.llm_subagent_spawn(chat_id, "", "检查工作台成员行", ["engine-core"], 10, 30000, true, false, [], [])
	if bool(spawned.get("ok", false)):
		for i in range(8):
			await get_tree().process_frame
		var children: Array = host.llm_subagents(chat_id)
		print("G211_CHILDREN=", children.size(), " ",
				String(Dictionary(children[0]).get("status", "?")) if not children.is_empty() else "-")
		var live_badge := _find_control(workbench, "WorkbenchHeadBadge") as Label
		_check(live_badge != null and live_badge.text.find("1 名成员运行中") >= 0,
				"head_badge_member", live_badge.text if live_badge != null else "missing")
		var rows := _find_control(workbench, "WorkbenchTeamRows") as VBoxContainer
		var member_bar := _find_control(workbench, "WorkbenchMemberProgress1") as ProgressBar
		_check(rows != null and rows.visible and rows.get_child_count() >= 1, "team_member_row_real",
				rows.get_child_count() if rows != null else -1)
		_check(member_bar != null, "team_member_progress_real")
		var member_card := _find_control(workbench, "WorkbenchMemberCard1") as PanelContainer
		_check(member_card != null and member_card.is_visible_in_tree() and member_card.size.y >= 40.0,
				"team_member_card_visible", member_card.size if member_card != null else "missing")
		var state_pill := _find_control(workbench, "WorkbenchMemberStatePill1") as PanelContainer
		_check(state_pill != null and state_pill.is_visible_in_tree()
				and state_pill.size.x >= 20.0 and state_pill.size.y >= 14.0,
				"team_member_state_pill", state_pill.size if state_pill != null else "missing")
		var detail_button := _find_control(workbench, "WorkbenchMemberDetail1") as Button
		_check(detail_button != null and detail_button.is_visible_in_tree() and detail_button.size.y >= 27.5,
				"team_member_detail_hit_target", detail_button.size if detail_button != null else "missing")
		var active_rows_after := _find_control(workbench, "AgentsActive") as Control
		_check(active_rows_after != null and active_rows_after.is_visible_in_tree()
				and active_rows_after.get_child_count() > 1, "team_activity_visible_with_rows",
				active_rows_after.get_child_count() if active_rows_after != null else "missing")
		for i in range(4):
			await get_tree().process_frame
		_save_shot("--g211-team-shot=", "team_shot_saved")
		var pause_button := _find_control(workbench, "WorkbenchMemberPause1") as Button
		_check(pause_button != null and pause_button.visible and pause_button.text == "暂停",
				"member_pause_action", pause_button.text if pause_button != null else "missing")
		_check(pause_button != null and pause_button.is_visible_in_tree() and pause_button.size.y >= 27.5,
				"member_pause_hit_target", pause_button.size if pause_button != null else "missing")
		if pause_button != null:
			pause_button.pressed.emit()
			var paused_seen := false
			for i in range(90):
				await get_tree().process_frame
				var member_state := _find_control(workbench, "WorkbenchMemberState1") as Label
				if member_state != null and member_state.text == "已暂停":
					paused_seen = true
					break
			_check(paused_seen, "member_paused")
			if paused_seen:
				for i in range(4):
					await get_tree().process_frame
				_save_shot("--g211-paused-shot=", "paused_shot_saved")
			var resume_button := _find_control(workbench, "WorkbenchMemberResume1") as Button
			_check(resume_button != null and resume_button.visible and resume_button.text == "继续",
					"member_resume_action", resume_button.text if resume_button != null else "missing")
			if resume_button != null:
				resume_button.pressed.emit()
				for i in range(4):
					await get_tree().process_frame
				var resumed_children: Array = host.llm_subagents(chat_id)
				var resumed_status := String(Dictionary(resumed_children[0]).get("status", "")) if not resumed_children.is_empty() else String()
				_check(resumed_status == "running", "member_resumed", resumed_status)
		var stop_button := _find_control(workbench, "WorkbenchMemberStop1") as Button
		_check(stop_button != null and stop_button.visible and stop_button.text == "停止",
				"member_stop_action", stop_button.text if stop_button != null else "missing")
		if stop_button != null:
			stop_button.pressed.emit()
			for i in range(6):
				await get_tree().process_frame
			var after_stop: Array = host.llm_subagents(chat_id)
			var stopped_status := String(Dictionary(after_stop[0]).get("status", "")) if not after_stop.is_empty() else String()
			_check(stopped_status == "cancelled", "member_cancelled", stopped_status)
		host.llm_team_cancel(chat_id, String(spawned.get("child_id", "")), "probe finished")

		var team_back := _find_control(workbench, "WorkbenchPageTeamBack") as Button
		if team_back != null:
			team_back.pressed.emit()
		for i in range(4):
			await get_tree().process_frame
		var hub_tasks_again := _find_control(workbench, "WorkbenchHubTasks") as Button
		if hub_tasks_again != null:
			hub_tasks_again.pressed.emit()
		for i in range(4):
			await get_tree().process_frame
		var queue_time := _find_control(workbench, "WorkbenchQueueTime1") as Label
		var time_before := queue_time.text if queue_time != null else String()
		await get_tree().create_timer(1.2).timeout
		var time_after := queue_time.text if queue_time != null else String()
		_check(not time_before.is_empty() and time_before != time_after, "queue_time_refreshes",
				{"before": time_before, "after": time_after})

		var queue_menu := workbench.find_child("WorkbenchQueueMenu", true, false) as PopupMenu
		var queue_row2 := _find_control(workbench, "WorkbenchQueueRow2") as Button
		var right_click := InputEventMouseButton.new()
		right_click.button_index = MOUSE_BUTTON_RIGHT
		right_click.pressed = true
		if queue_row2 != null:
			queue_row2.gui_input.emit(right_click)
			for i in range(2):
				await get_tree().process_frame
		_check(queue_menu != null and queue_menu.visible and queue_menu.item_count >= 5,
				"queue_menu_opens", queue_menu.item_count if queue_menu != null else -1)
		var menu_queue_before: Array = host.llm_team_roster(chat_id).get("queue", [])
		var second_id := String(Dictionary(menu_queue_before[1]).get("id", "")) if menu_queue_before.size() > 1 else String()
		if queue_menu != null and not second_id.is_empty():
			queue_menu.id_pressed.emit(1)
			for i in range(3):
				await get_tree().process_frame
			var queue_after_up: Array = host.llm_team_roster(chat_id).get("queue", [])
			_check(not queue_after_up.is_empty()
					and String(Dictionary(queue_after_up[0]).get("id", "")) == second_id,
					"queue_move_up", queue_after_up)
			queue_menu.id_pressed.emit(2)
			for i in range(3):
				await get_tree().process_frame
			var queue_after_down: Array = host.llm_team_roster(chat_id).get("queue", [])
			_check(queue_after_down.size() > 1
					and String(Dictionary(queue_after_down[1]).get("id", "")) == second_id,
					"queue_move_down", queue_after_down)
			var queue_row1 := _find_control(workbench, "WorkbenchQueueRow1") as Button
			if queue_row1 != null:
				queue_row1.gui_input.emit(right_click)
				for i in range(2):
					await get_tree().process_frame
				queue_menu.id_pressed.emit(3)
				for i in range(3):
					await get_tree().process_frame
				var queue_after_cancel: Array = host.llm_team_roster(chat_id).get("queue", [])
				_check(queue_after_cancel.size() == queue_after_down.size() - 1,
						"queue_cancel_removed", queue_after_cancel)
	else:
		print("G211_MEMBER_SPAWN_SKIPPED=", spawned.get("message", "unknown"))

	var roster_after: Dictionary = host.llm_team_roster(chat_id)
	var queue_after: Array = roster_after.get("queue", []) if roster_after.get("queue") is Array else []
	print("G211_QUEUE_AFTER=", queue_after.size())
	_finish(0)
