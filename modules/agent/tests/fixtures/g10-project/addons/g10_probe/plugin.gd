@tool
extends EditorPlugin

var failures: Array = []


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G10_PASS=", name)
	else:
		failures.append(name)
		print("G10_FAIL=", name, " ", JSON.stringify(detail))


func _finish(code: int) -> void:
	print("G10_FAILURES=", failures.size())
	print("G10_RESULT=", "PASS" if failures.is_empty() else "FAIL")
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


func _steps(status: Dictionary) -> Dictionary:
	var out := {}
	for step in status.get("steps", []):
		if step is Dictionary:
			out[String(step.get("id", ""))] = step
	return out


func _acceptance(status: Dictionary) -> Array:
	var value = status.get("acceptance", [])
	return value if value is Array else []


func _first_call_id(status: Dictionary, step_id: String = "s1") -> String:
	var steps := _steps(status)
	if not steps.has(step_id):
		return ""
	for item in steps[step_id].get("evidence", []):
		if item is Dictionary and bool(item.get("ok", false)) and String(item.get("call_id", "")) != "":
			return String(item["call_id"])
	return ""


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
	var task_status := base.find_child("WorkbenchTaskCardStatus", true, false) as Label
	var task_log := base.find_child("WorkbenchTaskCardLog", true, false) as RichTextLabel
	_check(task_status != null and task_log != null, "task_controls")
	if task_status == null or task_log == null:
		_finish(4)
		return
	# Expanded drawer log carries the full plan title/verification projection.
	var task_steps := base.find_child("WorkbenchTaskSteps", true, false) as Button
	if task_steps != null:
		task_steps.pressed.emit()
		for i in range(2):
			await get_tree().process_frame

	var planned: Dictionary = host.call_tool("task.plan", {
		"title": "G10 验收闭环",
		"steps": [
			{"id": "s1", "intent": "读取 project.godot", "tool": "workspace.read", "match": {"path": "project.godot"}},
		],
		"acceptance": ["project.godot 读取成功", "验收证据能按 call_id 回读"],
	}, false, false)
	var plan := _data(planned)
	_check(bool(planned.get("ok", false)) and bool(plan.get("applied", false)), "plan_applied", planned)
	var task_id := String(plan.get("task_id", ""))
	_check(task_id.begins_with("task-"), "plan_id", plan)
	_check(plan.get("state", "") == "planning", "plan_state", plan)
	_check(int(plan.get("acceptance_count", 0)) == 2, "plan_acceptance_count", plan)
	_check(int(plan.get("acceptance_passed", -1)) == 0, "plan_acceptance_open", plan)

	# Verification before execution must fail without touching the plan.
	var early: Dictionary = host.call_tool("task.verify", {
		"task_id": task_id,
		"results": [{"index": 0, "passed": true, "evidence_call_ids": ["call-fake"]}],
	}, false, false)
	_check(not bool(early.get("ok", true)), "early_rejected", early)
	_check(String(early.get("code", "")) == "precondition_failed", "early_code", early)
	_check(_status(host).get("state", "") == "planning", "early_no_mutation", _status(host))

	var read: Dictionary = host.call_tool("workspace.read", {"path": "project.godot"}, false, false)
	_check(bool(read.get("ok", false)), "read_ok", read)
	await _settle()
	var after_read := _status(host)
	_check(after_read.get("state", "") == "verifying", "read_verifying", after_read)
	_check(int(after_read.get("acceptance_passed", -1)) == 0, "read_acceptance_open", after_read)
	var call_id := _first_call_id(after_read)
	_check(call_id.begins_with("call-"), "read_call_id", after_read)
	_check(task_status.text.find("1/1 steps") >= 0 and task_status.text.find("verification 0/2") >= 0, "ui_verifying", task_status.text)

	var missing: Dictionary = host.call_tool("task.verify", {"task_id": task_id}, false, false)
	_check(not bool(missing.get("ok", true)) and String(missing.get("code", "")) == "invalid_params", "missing_results_code", missing)
	var empty: Dictionary = host.call_tool("task.verify", {"task_id": task_id, "results": []}, false, false)
	_check(not bool(empty.get("ok", true)) and String(empty.get("code", "")) == "invalid_params", "empty_results_code", empty)
	var bad_index: Dictionary = host.call_tool("task.verify", {
		"task_id": task_id,
		"results": [{"index": 2, "passed": true, "evidence_call_ids": [call_id]}],
	}, false, false)
	_check(not bool(bad_index.get("ok", true)) and String(bad_index.get("code", "")) == "invalid_params", "bad_index_code", bad_index)
	_check(String(_data(bad_index).get("param", "")) == "index", "bad_index_param", bad_index)
	var no_evidence: Dictionary = host.call_tool("task.verify", {
		"task_id": task_id,
		"results": [{"index": 0, "passed": true}],
	}, false, false)
	_check(not bool(no_evidence.get("ok", true)) and String(no_evidence.get("code", "")) == "invalid_params", "no_evidence_code", no_evidence)
	var fake_evidence: Dictionary = host.call_tool("task.verify", {
		"task_id": task_id,
		"results": [{"index": 0, "passed": true, "evidence_call_ids": ["call-fake"]}],
	}, false, false)
	_check(not bool(fake_evidence.get("ok", true)) and String(fake_evidence.get("code", "")) == "precondition_failed", "fake_evidence_code", fake_evidence)
	var duplicate: Dictionary = host.call_tool("task.verify", {
		"task_id": task_id,
		"results": [
			{"index": 0, "passed": true, "evidence_call_ids": [call_id]},
			{"index": 0, "passed": true, "evidence_call_ids": [call_id]},
		],
	}, false, false)
	_check(not bool(duplicate.get("ok", true)) and String(duplicate.get("code", "")) == "invalid_params", "duplicate_index_code", duplicate)
	await _settle(2)
	var still_open := _status(host)
	_check(int(still_open.get("acceptance_passed", -1)) == 0, "errors_no_mutation", still_open)

	var dry: Dictionary = host.call_tool("task.verify", {
		"task_id": task_id,
		"results": [{"index": 0, "passed": true, "evidence_call_ids": [call_id], "note": "dry run"}],
	}, true, false)
	var dry_data := _data(dry)
	_check(bool(dry.get("ok", false)) and not bool(dry_data.get("applied", true)), "dry_run_applied_false", dry)
	_check(dry_data.get("would_state", "") == "verifying", "dry_run_would_state", dry)
	_check(int(dry_data.get("acceptance_passed", -1)) == 1, "dry_run_passed_count", dry)
	_check(int(_status(host).get("acceptance_passed", -1)) == 0, "dry_run_no_mutation", _status(host))

	var first: Dictionary = host.call_tool("task.verify", {
		"task_id": task_id,
		"results": [{"index": 0, "passed": true, "evidence_call_ids": [call_id], "note": "read succeeded"}],
	}, false, false)
	var first_data := _data(first)
	_check(bool(first.get("ok", false)) and bool(first_data.get("applied", false)), "first_applied", first)
	_check(first_data.get("state", "") == "verifying", "first_state", first_data)
	_check(int(first_data.get("acceptance_passed", -1)) == 1, "first_count", first_data)
	var first_acceptance := _acceptance(first_data)
	_check(first_acceptance.size() == 2 and bool(first_acceptance[0].get("passed", false)), "first_item_passed", first_acceptance)
	_check(first_acceptance[0].get("evidence", []).size() == 1 and String(first_acceptance[0]["evidence"][0].get("call_id", "")) == call_id, "first_evidence_call", first_acceptance)
	_check(int(first_acceptance[0].get("verified_at", 0)) > 0, "first_verified_at", first_acceptance)
	await _settle(90)
	_check(task_status.text.find("verification 1/2") >= 0, "ui_first", task_status.text)

	var second: Dictionary = host.call_tool("task.verify", {
		"task_id": task_id,
		"results": [{"index": 1, "passed": true, "evidence_call_ids": [call_id], "note": "digest readable"}],
	}, false, false)
	var second_data := _data(second)
	_check(bool(second.get("ok", false)) and bool(second_data.get("applied", false)), "second_applied", second)
	_check(second_data.get("state", "") == "done", "second_done", second_data)
	_check(int(second_data.get("acceptance_passed", -1)) == 2, "second_count", second_data)
	_check(second_data.get("status", "") == "completed", "second_status", second_data)
	await _settle()
	_check(task_status.text.find("Done") >= 0 and task_status.text.find("verification 2/2") >= 0, "ui_done", task_status.text)
	_check(task_log.get_parsed_text().find("G10 验收闭环") >= 0 and task_log.get_parsed_text().find("验收") >= 0, "ui_log", task_log.get_parsed_text())

	var after_done: Dictionary = host.call_tool("task.verify", {
		"task_id": task_id,
		"results": [{"index": 0, "passed": true, "evidence_call_ids": [call_id]}],
	}, false, false)
	_check(not bool(after_done.get("ok", true)) and String(after_done.get("code", "")) == "precondition_failed", "done_rejected", after_done)

	# A failed acceptance keeps the task open; a later pass can still close it.
	var failed_plan: Dictionary = host.call_tool("task.plan", {
		"title": "G10 失败验收",
		"steps": [{"id": "f1", "intent": "读取 g10_target.gd", "tool": "workspace.read", "match": {"path": "g10_target.gd"}}],
		"acceptance": ["g10_target.gd 可读"],
	}, false, false)
	_check(bool(failed_plan.get("ok", false)), "failed_plan_ok", failed_plan)
	var failed_read: Dictionary = host.call_tool("workspace.read", {"path": "g10_target.gd"}, false, false)
	_check(bool(failed_read.get("ok", false)), "failed_read_ok", failed_read)
	await _settle()
	var failed_status := _status(host)
	var failed_call := _first_call_id(failed_status, "f1")
	_check(failed_call.begins_with("call-"), "failed_call_id", failed_status)
	var rejected: Dictionary = host.call_tool("task.verify", {
		"task_id": String(_data(failed_plan).get("task_id", "")),
		"results": [{"index": 0, "passed": false, "note": "needs a cleaner file"}],
	}, false, false)
	var rejected_data := _data(rejected)
	_check(bool(rejected.get("ok", false)) and rejected_data.get("state", "") == "verifying", "failed_acceptance_open", rejected)
	_check(int(rejected_data.get("acceptance_passed", -1)) == 0, "failed_acceptance_count", rejected_data)
	var repair: Dictionary = host.call_tool("task.verify", {
		"task_id": String(_data(failed_plan).get("task_id", "")),
		"results": [{"index": 0, "passed": true, "evidence_call_ids": [failed_call]}],
	}, false, false)
	_check(bool(repair.get("ok", false)) and _data(repair).get("state", "") == "done", "failed_then_pass_done", repair)

	# A plan without acceptance criteria can be closed with an empty results array.
	var bare_plan: Dictionary = host.call_tool("task.plan", {
		"title": "G10 无验收项",
		"steps": [{"id": "b1", "intent": "读取 project.godot", "tool": "workspace.read", "match": {"path": "project.godot"}}],
	}, false, false)
	var bare_id := String(_data(bare_plan).get("task_id", ""))
	_check(bool(bare_plan.get("ok", false)) and bare_id.begins_with("task-"), "bare_plan_ok", bare_plan)
	var bare_read: Dictionary = host.call_tool("workspace.read", {"path": "project.godot"}, false, false)
	_check(bool(bare_read.get("ok", false)), "bare_read_ok", bare_read)
	await _settle()
	_check(_status(host).get("state", "") == "verifying", "bare_verifying", _status(host))
	var bare_done: Dictionary = host.call_tool("task.verify", {"task_id": bare_id, "results": []}, false, false)
	_check(bool(bare_done.get("ok", false)) and _data(bare_done).get("state", "") == "done", "bare_done", bare_done)

	_finish(0 if failures.is_empty() else 1)
