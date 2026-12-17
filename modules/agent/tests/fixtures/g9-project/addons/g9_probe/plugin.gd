@tool
extends EditorPlugin

var failures: Array = []


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G9_PASS=", name)
	else:
		failures.append(name)
		print("G9_FAIL=", name, " ", JSON.stringify(detail))


func _finish(code: int) -> void:
	print("G9_FAILURES=", failures.size())
	print("G9_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(code)


func _settle(frames: int = 36) -> void:
	for i in range(frames):
		await get_tree().process_frame


func _data(result: Dictionary) -> Dictionary:
	var value = result.get("data", {})
	return value if value is Dictionary else {}


func _status(host) -> Dictionary:
	var reply: Dictionary = host.call_tool("task.status", {}, false, false)
	return _data(reply)


func _steps_by_id(status: Dictionary) -> Dictionary:
	var out := {}
	for step in status.get("steps", []):
		if step is Dictionary:
			out[String(step.get("id", ""))] = step
	return out


func _enter_tree() -> void:
	call_deferred("_run")


func _run() -> void:
	var fs = EditorInterface.get_resource_filesystem()
	var waited := 0
	while fs != null and fs.is_scanning() and waited < 600:
		await get_tree().process_frame
		waited += 1
	await _settle(12)

	var host = Engine.get_singleton("AgentHost")
	_check(host != null, "host_present")
	if host == null:
		_finish(2)
		return

	var base := EditorInterface.get_base_control()
	var tabs: TabContainer = null
	for i in range(600):
		tabs = base.find_child("WorkbenchTabs", true, false) as TabContainer
		if tabs != null:
			break
		await get_tree().process_frame
	_check(tabs != null, "tabs_present")
	if tabs == null:
		_finish(3)
		return

	var names := []
	for i in range(tabs.get_tab_count()):
		names.append(String(tabs.get_child(i).name))
	_check(names == ["Chat", "Agents", "Approvals", "Resources", "Activity", "Problems", "Diff"], "tabs_full", names)

	var task_status := base.find_child("WorkbenchTaskCardStatus", true, false) as Label
	var task_log := base.find_child("WorkbenchTaskCardLog", true, false) as RichTextLabel
	_check(task_status != null and task_log != null, "task_controls")
	if task_status == null or task_log == null:
		_finish(4)
		return
	# Legacy Tasks tab migrated into the visible workbench drawer: expand its
	# step list so the full plan projection is rendered into the log.
	var task_steps := base.find_child("WorkbenchTaskSteps", true, false) as Button
	if task_steps != null:
		task_steps.pressed.emit()
		for i in range(2):
			await get_tree().process_frame
	_check(task_status.text.find("No task plan yet.") >= 0, "task_empty_status", task_status.text)
	_check(task_log.get_parsed_text().find("task.plan") >= 0, "task_empty_hint", task_log.get_parsed_text())

	var plan_args := {
		"title": "G9 参数匹配计划",
		"steps": [
			{"id": "s1", "intent": "读取 project.godot", "tool": "workspace.read", "match": {"path": "project.godot"}},
			{"id": "s2", "intent": "读取 g9_b.gd", "tool": "workspace.read", "match": {"path": "g9_b.gd"}},
			{"id": "s3", "intent": "读取 g9_a.gd", "tool": "workspace.read", "match": {"path": "g9_a.gd"}},
		],
		"acceptance": ["三份文件都按参数匹配完成"],
	}
	var planned: Dictionary = host.call_tool("task.plan", plan_args, false, false)
	var plan_data := _data(planned)
	_check(bool(planned.get("ok", false)) and bool(plan_data.get("applied", false)), "task_plan_applied", planned)
	_check(plan_data.get("state", "") == "planning", "task_plan_state", plan_data)
	_check(int(plan_data.get("step_count", 0)) == 3, "task_plan_steps", plan_data)
	var task_id := String(plan_data.get("task_id", ""))
	_check(task_id.begins_with("task-"), "task_plan_id", plan_data)
	await _settle()
	var log_after_plan := task_log.get_parsed_text()
	_check(task_status.text.find(task_id) >= 0 and task_status.text.find("| Planning |") >= 0, "task_ui_planning", task_status.text)
	_check(log_after_plan.find("G9 参数匹配计划") >= 0, "task_ui_title", log_after_plan)
	_check(log_after_plan.find("读取 g9_b.gd") >= 0 and log_after_plan.find("g9_b.gd") >= 0, "task_ui_match", log_after_plan)
	_check(log_after_plan.find("三份文件都按参数匹配完成") >= 0, "task_ui_acceptance", log_after_plan)

	# Deliberately run s2 before s1. A name-only matcher would wrongly complete s1.
	var read_b: Dictionary = host.call_tool("workspace.read", {"path": "g9_b.gd"}, false, false)
	_check(bool(read_b.get("ok", false)), "read_b_ok", read_b)
	await _settle()
	var after_b := _status(host)
	var steps_b := _steps_by_id(after_b)
	_check(String(steps_b.get("s2", {}).get("state", "")) == "done", "match_s2_done", steps_b)
	_check(String(steps_b.get("s1", {}).get("state", "")) == "pending", "match_s1_pending", steps_b)
	_check(String(steps_b.get("s3", {}).get("state", "")) == "pending", "match_s3_pending", steps_b)
	_check(after_b.get("state", "") == "executing", "match_executing", after_b)
	_check(String(steps_b.get("s2", {}).get("args_digest", "")).length() == 64, "match_args_digest", steps_b)
	_check(task_log.get_parsed_text().find("读取 g9_b.gd") >= 0, "task_ui_after_step", task_log.get_parsed_text())

	var read_a: Dictionary = host.call_tool("workspace.read", {"path": "g9_a.gd"}, false, false)
	_check(bool(read_a.get("ok", false)), "read_a_ok", read_a)
	await _settle()
	var after_a := _status(host)
	var steps_a := _steps_by_id(after_a)
	_check(String(steps_a.get("s3", {}).get("state", "")) == "done", "match_s3_done", steps_a)
	_check(String(steps_a.get("s1", {}).get("state", "")) == "pending", "match_s1_still_pending", steps_a)

	var read_project: Dictionary = host.call_tool("workspace.read", {"path": "project.godot"}, false, false)
	_check(bool(read_project.get("ok", false)), "read_project_ok", read_project)
	await _settle()
	var after_all := _status(host)
	var steps_all := _steps_by_id(after_all)
	_check(String(steps_all.get("s1", {}).get("state", "")) == "done", "match_s1_done", steps_all)
	_check(after_all.get("state", "") == "verifying", "match_verifying", after_all)
	_check(int(after_all.get("acceptance_passed", -1)) == 0 and int(after_all.get("acceptance_count", 0)) == 1, "match_acceptance_open", after_all)
	_check(String(steps_all.get("s1", {}).get("result_digest", "")).length() == 64, "match_result_digest", steps_all)
	_check(task_status.text.find("| Verifying |") >= 0 and task_status.text.find("3/3 steps") >= 0, "task_ui_verifying", task_status.text)
	_check(task_log.get_parsed_text().find("Status Verifying") >= 0, "task_ui_state_text", task_log.get_parsed_text())

	# A tool that matches no step must not advance the plan.
	var plan2: Dictionary = host.call_tool("task.plan", {
		"title": "G9 无匹配保护",
		"steps": [
			{"id": "p1", "intent": "读取 project.godot", "tool": "workspace.read", "match": {"path": "project.godot"}},
			{"id": "p2", "intent": "读取 g9_a.gd", "tool": "workspace.read", "match": {"path": "g9_a.gd"}},
		],
		"acceptance": ["只匹配声明的参数"],
	}, false, false)
	_check(bool(plan2.get("ok", false)) and bool(_data(plan2).get("applied", false)), "task_plan2_applied", plan2)
	var read_unmatched: Dictionary = host.call_tool("workspace.read", {"path": "g9_b.gd"}, false, false)
	_check(bool(read_unmatched.get("ok", false)), "read_unmatched_ok", read_unmatched)
	await _settle()
	var after_unmatched := _status(host)
	var steps_unmatched := _steps_by_id(after_unmatched)
	_check(String(steps_unmatched.get("p1", {}).get("state", "")) == "pending", "unmatched_p1_pending", steps_unmatched)
	_check(String(steps_unmatched.get("p2", {}).get("state", "")) == "pending", "unmatched_p2_pending", steps_unmatched)
	_check(after_unmatched.get("state", "") == "planning", "unmatched_state", after_unmatched)

	var read_declared: Dictionary = host.call_tool("workspace.read", {"path": "g9_a.gd"}, false, false)
	_check(bool(read_declared.get("ok", false)), "read_declared_ok", read_declared)
	await _settle()
	var after_declared := _status(host)
	var steps_declared := _steps_by_id(after_declared)
	_check(String(steps_declared.get("p2", {}).get("state", "")) == "done", "declared_p2_done", steps_declared)
	_check(String(steps_declared.get("p1", {}).get("state", "")) == "pending", "declared_p1_pending", steps_declared)

	var invalid: Dictionary = host.call_tool("task.plan", {
		"title": "G9 坏 match",
		"steps": [{"intent": "坏", "tool": "workspace.read", "match": "not-an-object"}],
	}, false, false)
	_check(not bool(invalid.get("ok", true)), "invalid_match_rejected", invalid)
	_check(String(invalid.get("code", "")) == "invalid_params", "invalid_match_code", invalid)
	_check(String(_data(invalid).get("param", "")) == "match", "invalid_match_param", invalid)
	var still := _status(host)
	_check(String(still.get("title", "")) == "G9 无匹配保护", "invalid_match_no_replace", still)

	_finish(0 if failures.is_empty() else 1)

