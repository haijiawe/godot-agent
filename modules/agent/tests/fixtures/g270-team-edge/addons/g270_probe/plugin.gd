@tool
extends EditorPlugin

# G270 acceptance probe: run the failure and boundary scenarios that the happy
# path cannot prove. It uses the real `agent.team` surface and the real tool
# gate; only the model's responses are mocked.

const ROOT := "res://g270/"
const TERMINAL := ["done", "timeout", "cancelled", "failed", "interrupted"]

var failures: Array = []
var checks := 0
var probe_session_id := ""
var probe_chat_id := ""


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	checks += 1
	if condition:
		print("G270_CHECK=", name, " PASS")
	else:
		failures.append(name)
		print("G270_FAIL=", name, " ", JSON.stringify(detail))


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


func _recent_tool(child: Dictionary, tool: String) -> Dictionary:
	for item in child.get("recent_tools", []):
		if typeof(item) == TYPE_DICTIONARY and String(item.get("name", "")) == tool:
			return item
	return {}


func _tool_call(host, name: String, args: Dictionary, confirm: bool = false) -> Dictionary:
	var options := {"dry_run": false, "chat_id": probe_chat_id}
	if confirm:
		options["confirm"] = true
	var reply: Dictionary = host.call_tool_ex(probe_session_id, name, args, options)
	if not bool(reply.get("ok", false)):
		print("G270_TOOL_FAIL=", name, " ", JSON.stringify(reply))
	return reply


func _team_call(host, args: Dictionary, confirm: bool = false) -> Dictionary:
	return _tool_call(host, "agent.team", args, confirm)


func _team_data(host, args: Dictionary) -> Dictionary:
	return _team_call(host, args).get("data", {})


func _spawn(host, marker: String, role: String, write: bool, tools: Array, paths: Array,
		timeout_ms: int = 30000, max_steps: int = 2) -> Dictionary:
	var task := {"role": role, "task": marker + " 执行边界场景"}
	if write:
		task["write"] = true
		task["write_tools"] = tools
		task["write_paths"] = paths
	var reply := _team_call(host, {
		"action": "spawn",
		"tasks": [task],
		"max_steps": max_steps,
		"timeout_ms": timeout_ms,
	})
	var data: Dictionary = reply.get("data", {})
	var started: Array = data.get("started", [])
	var child_id := ""
	if not started.is_empty() and typeof(started[0]) == TYPE_DICTIONARY:
		child_id = String(Dictionary(started[0]).get("child_id", ""))
	return {"reply": reply, "data": data, "child_id": child_id, "started": started}


func _wait_pending(host, child_id: String, ticks: int = 400) -> Dictionary:
	for _i in range(ticks):
		await get_tree().create_timer(0.05).timeout
		var child := _find_child(host.llm_subagents(probe_chat_id), child_id)
		if child.is_empty():
			continue
		if not Dictionary(child.get("pending_write", {})).is_empty():
			return child
		if TERMINAL.has(String(child.get("status", ""))):
			return child
	return {}


func _wait_terminal(host, child_id: String, ticks: int = 600) -> Dictionary:
	var last := {}
	for _i in range(ticks):
		await get_tree().create_timer(0.05).timeout
		var child := _find_child(host.llm_subagents(probe_chat_id), child_id)
		if child.is_empty():
			continue
		last = child
		if TERMINAL.has(String(child.get("status", ""))):
			return child
	return last


func _wait_child_present(host, child_id: String, ticks: int = 80) -> Dictionary:
	for _i in range(ticks):
		var child := _find_child(host.llm_subagents(probe_chat_id), child_id)
		if not child.is_empty():
			return child
		await get_tree().create_timer(0.02).timeout
	return {}


func _approve(host, child_id: String, approve: bool, reason: String) -> Dictionary:
	return _team_call(host, {
		"action": "approve", "child_id": child_id,
		"approve": approve, "reason": reason,
	})


func _finish() -> void:
	print("G270_CHECKS=", checks)
	print("G270_FAILURES=", failures.size())
	print("G270_RESULT=", "PASS" if failures.is_empty() else "FAIL")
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
	_check(bool(host.llm_set_roles(probe_chat_id, ["orchestrator"]).get("ok", false)), "set_orchestrator")

	var endpoint := _cmdline_value("--g270-endpoint=")
	_check(not endpoint.is_empty(), "mock_endpoint", endpoint)
	var config: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"api_key": "g270-test-key",
		"model": "g270-mock",
		"max_steps": 3,
		"max_tokens": 256,
		"timeout_sec": 30.0,
	})
	_check(bool(config.get("configured", false)), "mock_llm_configured", config)

	# --- read-only: a child without write cannot reach workspace.batch ----
	var nowrite := _spawn(host, "G270_NOWRITE", "godot", false, [], [])
	_check(bool(nowrite.reply.get("ok", false)), "nowrite_spawn_ok", nowrite.reply)
	_check(not nowrite.child_id.is_empty(), "nowrite_child_id", nowrite)
	if not nowrite.child_id.is_empty():
		var nowrite_done: Dictionary = await _wait_terminal(host, nowrite.child_id)
		_check(String(nowrite_done.get("status", "")) == "done", "nowrite_done", nowrite_done)
		_check(not bool(nowrite_done.get("write_enabled", true)), "nowrite_write_disabled", nowrite_done)
		_check(Dictionary(nowrite_done.get("pending_write", {})).is_empty(), "nowrite_no_pending", nowrite_done)
		var nowrite_tool := _recent_tool(nowrite_done, "workspace.batch")
		# A read-only child may not see workspace.batch in its schema at all, so
		# an empty recent_tools entry is acceptable. What matters is that no
		# successful write call exists.
		_check(not bool(nowrite_tool.get("ok", false)), "nowrite_tool_not_successful", nowrite_tool)
		_check(not FileAccess.file_exists(ROOT + "nowrite.txt"), "nowrite_file_absent")

	# --- rejection: the lead refuses a pending write ---------------------
	var reject := _spawn(host, "G270_REJECT", "godot", true, ["workspace.batch"], [ROOT])
	_check(bool(reject.reply.get("ok", false)), "reject_spawn_ok", reject.reply)
	if not reject.child_id.is_empty():
		var reject_pending: Dictionary = await _wait_pending(host, reject.child_id)
		_check(not Dictionary(reject_pending.get("pending_write", {})).is_empty(), "reject_pending", reject_pending)
		_check(not FileAccess.file_exists(ROOT + "rejected.txt"), "reject_not_written_before_decision")
		var rejected := _approve(host, reject.child_id, false, "G270 reject scenario")
		_check(bool(rejected.get("ok", false)), "reject_ok", rejected)
		var reject_done: Dictionary = await _wait_terminal(host, reject.child_id)
		_check(String(reject_done.get("status", "")) == "done", "reject_done", reject_done)
		_check(int(reject_done.get("writes_rejected", 0)) == 1, "reject_count", reject_done)
		_check(not FileAccess.file_exists(ROOT + "rejected.txt"), "reject_file_absent")

	# --- timeout: a child that never answers is stopped by timeout_ms ----
	var timeout := _spawn(host, "G270_TIMEOUT", "godot", false, [], [], 5000, 1)
	_check(bool(timeout.reply.get("ok", false)), "timeout_spawn_ok", timeout.reply)
	if not timeout.child_id.is_empty():
		var timeout_done: Dictionary = await _wait_terminal(host, timeout.child_id, 700)
		_check(String(timeout_done.get("status", "")) == "timeout", "timeout_status", timeout_done)
		_check(String(timeout_done.get("error", "")).find("exceeded") >= 0, "timeout_error", timeout_done)

	# --- cancel: the lead can stop a running child -----------------------
	var cancel := _spawn(host, "G270_CANCEL", "godot", false, [], [], 30000, 1)
	_check(bool(cancel.reply.get("ok", false)), "cancel_spawn_ok", cancel.reply)
	if not cancel.child_id.is_empty():
		await _wait_child_present(host, cancel.child_id)
		var cancelled := _team_call(host, {"action": "cancel", "child_id": cancel.child_id})
		_check(bool(cancelled.get("ok", false)), "cancel_ok", cancelled)
		var cancel_data: Dictionary = cancelled.get("data", {})
		_check(Array(cancel_data.get("cancelled", [])).has(cancel.child_id), "cancel_child_listed", cancel_data)
		var cancel_done: Dictionary = await _wait_terminal(host, cancel.child_id)
		_check(String(cancel_done.get("status", "")) == "cancelled", "cancel_status", cancel_done)

	# --- path escape: lexical traversal must never become pending --------
	var escape := _spawn(host, "G270_ESCAPE", "godot", true, ["workspace.batch"], [ROOT])
	_check(bool(escape.reply.get("ok", false)), "escape_spawn_ok", escape.reply)
	if not escape.child_id.is_empty():
		var escape_done: Dictionary = await _wait_terminal(host, escape.child_id)
		_check(String(escape_done.get("status", "")) == "done", "escape_done", escape_done)
		_check(Dictionary(escape_done.get("pending_write", {})).is_empty(), "escape_no_pending", escape_done)
		_check(not FileAccess.file_exists("res://escape.txt"), "escape_file_absent")

	# --- I/O failure: writing over an existing directory must fail cleanly ----
	var io := _spawn(host, "G270_IO", "godot", true, ["workspace.batch"], [ROOT])
	_check(bool(io.reply.get("ok", false)), "io_spawn_ok", io.reply)
	if not io.child_id.is_empty():
		var io_pending: Dictionary = await _wait_pending(host, io.child_id)
		_check(not Dictionary(io_pending.get("pending_write", {})).is_empty(), "io_pending", io_pending)
		var io_approve := _approve(host, io.child_id, true, "G270 io scenario")
		_check(bool(io_approve.get("ok", false)), "io_approve_ok", io_approve)
		var io_done: Dictionary = await _wait_terminal(host, io.child_id)
		_check(String(io_done.get("status", "")) == "done", "io_done", io_done)
		var io_tool := _recent_tool(io_done, "workspace.batch")
		_check(not io_tool.is_empty() and not bool(io_tool.get("ok", true)), "io_failure_reported", io_tool)
		_check(DirAccess.dir_exists_absolute(ROOT + "blocked_dir"), "io_directory_kept")
		_check(FileAccess.get_file_as_string(ROOT + "blocked_dir/.keep") == "keep directory", "io_directory_contents_kept")

	# --- batch conflict: a later bad operation is reported, but earlier
	# operations in the same sequential batch have already completed. This is
	# the documented workspace.batch contract, not an atomic transaction.
	var batch := _spawn(host, "G270_BATCH", "godot", true, ["workspace.batch"], [ROOT])
	_check(bool(batch.reply.get("ok", false)), "batch_spawn_ok", batch.reply)
	if not batch.child_id.is_empty():
		var batch_pending: Dictionary = await _wait_pending(host, batch.child_id)
		_check(not Dictionary(batch_pending.get("pending_write", {})).is_empty(), "batch_pending", batch_pending)
		var batch_approve := _approve(host, batch.child_id, true, "G270 batch scenario")
		_check(bool(batch_approve.get("ok", false)), "batch_approve_ok", batch_approve)
		var batch_done: Dictionary = await _wait_terminal(host, batch.child_id)
		_check(String(batch_done.get("status", "")) == "done", "batch_done", batch_done)
		var batch_tool := _recent_tool(batch_done, "workspace.batch")
		_check(not batch_tool.is_empty() and not bool(batch_tool.get("ok", true)), "batch_failure_reported", batch_tool)
		_check(FileAccess.file_exists(ROOT + "batch_ok.txt"), "batch_first_op_completed")
		_check(FileAccess.get_file_as_string(ROOT + "existing.txt") == "keep-me\n", "batch_second_op_not_applied")

	# --- parallel: two children start in one team call -------------------
	var parallel := _team_call(host, {
		"action": "spawn",
		"tasks": [
			{"role": "godot", "task": "G270_PARALLEL_A 并行任务 A"},
			{"role": "godot", "task": "G270_PARALLEL_B 并行任务 B"},
		],
		"max_steps": 1,
		"timeout_ms": 30000,
	})
	_check(bool(parallel.get("ok", false)), "parallel_spawn_ok", parallel)
	var parallel_started: Array = parallel.get("data", {}).get("started", [])
	_check(parallel_started.size() == 2, "parallel_started_two", parallel_started)
	if parallel_started.size() == 2:
		var p_a := String(Dictionary(parallel_started[0]).get("child_id", ""))
		var p_b := String(Dictionary(parallel_started[1]).get("child_id", ""))
		_check(not p_a.is_empty() and not p_b.is_empty() and p_a != p_b, "parallel_distinct_ids", [p_a, p_b])
		var done_a: Dictionary = await _wait_terminal(host, p_a)
		var done_b: Dictionary = await _wait_terminal(host, p_b)
		_check(String(done_a.get("status", "")) == "done", "parallel_a_done", done_a)
		_check(String(done_b.get("status", "")) == "done", "parallel_b_done", done_b)
		_check(String(done_a.get("text", "")).find("G270_PARALLEL_A") >= 0, "parallel_a_report", done_a)
		_check(String(done_b.get("text", "")).find("G270_PARALLEL_B") >= 0, "parallel_b_report", done_b)

	# --- final report: terminal states and reports are aggregated --------
	var report := _team_data(host, {"action": "report"})
	var text := String(report.get("report", ""))
	_check(bool(report.get("ok", false)), "team_report_ok", report)
	_check(text.find("G270_REJECT_DONE") >= 0, "report_has_reject", text)
	_check(text.find("G270_TIMEOUT") >= 0, "report_has_timeout", text)
	_check(text.find("G270_PARALLEL_B") >= 0, "report_has_parallel", text)

	_finish()
