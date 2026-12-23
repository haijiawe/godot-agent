@tool
extends EditorPlugin

# G159 acceptance probe: controlled write members. A child may only request
# tools/paths inside the parent-granted scope, and every non-read call pauses
# until the orchestrator explicitly approves it through agent.team.

var failures: Array = []
var probe_session_id := ""
var probe_chat_id := ""


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G159_PASS=", name)
	else:
		failures.append(name)
		print("G159_FAIL=", name, " ", JSON.stringify(detail))


func _find_control(node: Node, wanted: String) -> Node:
	if node == null:
		return null
	if node.name == wanted:
		return node
	for child in node.get_children():
		var found := _find_control(child, wanted)
		if found != null:
			return found
	return null


func _tool_names(host, session_id: String, roles: Array) -> Array:
	var names: Array = []
	for item in host.list_tools_for_roles(session_id, roles):
		if typeof(item) == TYPE_DICTIONARY:
			names.append(String(item.get("name", "")))
	return names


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


func _first_child_id(items: Array) -> String:
	if items.is_empty() or typeof(items[0]) != TYPE_DICTIONARY:
		return ""
	var item: Dictionary = items[0]
	return String(item.get("child_id", ""))


func _pending_of(child: Dictionary) -> Dictionary:
	var pending: Dictionary = child.get("pending_write", {})
	return pending


func _wait_child(host, child_id: String, want_pending: bool, max_ticks: int = 240) -> Dictionary:
	for i in range(max_ticks):
		await get_tree().create_timer(0.05).timeout
		var child := _find_child(host.llm_subagents(probe_chat_id), child_id)
		if child.is_empty():
			continue
		var status := String(child.get("status", ""))
		var pending := _pending_of(child)
		if want_pending and not pending.is_empty():
			return child
		if not want_pending and status != "running":
			return child
		if status != "running":
			return child
	return {}


# Wall-clock budget, not a frame count: the dock refreshes the bar on its own
# timer, and this probe runs in a headless editor where 60 "frames" can elapse in
# a couple of milliseconds, long before that timer ever fires.
func _wait_approval_bar(timeout_sec: float = 5.0) -> VBoxContainer:
	var deadline := Time.get_ticks_msec() + int(timeout_sec * 1000.0)
	while Time.get_ticks_msec() < deadline:
		await get_tree().process_frame
		var bar := _find_control(EditorInterface.get_base_control(), "TeamApprovalBar") as VBoxContainer
		if bar != null and bar.visible:
			return bar
	return _find_control(EditorInterface.get_base_control(), "TeamApprovalBar") as VBoxContainer


func _spawn_write(host, role: String, task: String, tools: Array, paths: Array) -> Dictionary:
	var tasks: Array = [{
		"role": role,
		"task": task,
		"write": true,
		"write_tools": tools,
		"write_paths": paths,
	}]
	return host.llm_team_spawn(probe_chat_id, probe_session_id, tasks, 5, 30000)


func _call_team_raw(host, args: Dictionary, dry_run: bool = true) -> Dictionary:
	var options := {"dry_run": dry_run, "chat_id": probe_chat_id}
	return host.call_tool_ex(probe_session_id, "agent.team", args, options)


func _capture(path: String) -> void:
	if path.is_empty():
		return
	await get_tree().process_frame
	RenderingServer.force_draw(false)
	var image := get_viewport().get_texture().get_image()
	var error := image.save_png(path)
	print("G159_SCREENSHOT=", path, " ERROR=", error)


func _capture_if_requested(final_stage: bool = false) -> void:
	var team_target := _cmdline_value("--g159-shot-team=")
	var report_target := _cmdline_value("--g159-shot-report=")
	if not final_stage and not team_target.is_empty():
		var team_entry := _find_control(EditorInterface.get_base_control(), "ChatTeamBadge") as Button
		if team_entry != null:
			team_entry.emit_signal("pressed")
		for i in range(8):
			await get_tree().process_frame
		await _capture(team_target)
	if final_stage and not report_target.is_empty():
		var team_entry := _find_control(EditorInterface.get_base_control(), "ChatTeamBadge") as Button
		if team_entry != null:
			team_entry.emit_signal("pressed")
		for i in range(6):
			await get_tree().process_frame
		var report_button := _find_control(EditorInterface.get_base_control(), "AgentsReport") as Button
		if report_button != null and report_button.text == "汇总报告":
			report_button.emit_signal("pressed")
			for i in range(6):
				await get_tree().process_frame
		await _capture(report_target)


func _finish(code: int) -> void:
	print("G159_FAILURES=", failures.size())
	print("G159_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(code if failures.is_empty() else 2)


func _run() -> void:
	var fs = EditorInterface.get_resource_filesystem()
	var waited := 0
	while fs != null and fs.is_scanning() and waited < 600:
		await get_tree().process_frame
		waited += 1
	for i in range(30):
		await get_tree().process_frame

	var host = Engine.get_singleton("AgentHost")
	_check(host != null, "host_present")
	if host == null:
		_finish(2)
		return

	var policy: Dictionary = host.team_policy()
	_check(bool(policy.get("loaded", false)), "policy_loaded", policy)
	_check(bool(policy.get("valid", false)), "policy_valid", policy)

	var snapshot: Dictionary = host.get_snapshot()
	probe_session_id = String(snapshot.get("session_id", ""))
	probe_chat_id = String(host.llm_chats().get("active_id", ""))
	_check(not probe_session_id.is_empty(), "session_present", snapshot)
	_check(not probe_chat_id.is_empty(), "chat_present")
	if probe_session_id.is_empty() or probe_chat_id.is_empty():
		_finish(2)
		return
	_check(bool(host.llm_set_roles(probe_chat_id, ["orchestrator"]).get("ok", false)), "set_orchestrator")

	var roster: Dictionary = host.llm_team_roster(probe_chat_id)
	_check(bool(roster.get("ok", false)), "roster_ok", roster)
	_check(String(roster.get("note", "")).contains("只读子代理"), "roster_default_read_only_note", roster)
	_check(String(roster.get("note", "")).contains("批准"), "roster_write_approval_note", roster)

	var preview_args := {
		"action": "spawn",
		"tasks": [{
			"role": "engine-core",
			"task": "G159 preview",
			"write": true,
			"write_tools": ["workspace.batch"],
			"write_paths": ["res://g159_out/"],
		}],
		"max_steps": 3,
		"timeout_ms": 20000,
	}
	var preview_result := _call_team_raw(host, preview_args, true)
	_check(bool(preview_result.get("ok", false)), "spawn_write_preview_ok", preview_result)
	var preview: Dictionary = preview_result.get("data", {})
	_check(not bool(preview.get("read_only", true)), "spawn_write_preview_not_read_only", preview)
	_check(int(preview.get("write_count", 0)) == 1, "spawn_write_preview_count", preview)

	var invalid_args := preview_args.duplicate(true)
	invalid_args["tasks"][0]["write"] = false
	var invalid_result := _call_team_raw(host, invalid_args, true)
	_check(not bool(invalid_result.get("ok", false)), "write_scope_requires_write_true", invalid_result)
	_check(String(invalid_result.get("code", "")) == "invalid_params", "write_scope_invalid_params", invalid_result)

	var orchestrator_tools := _tool_names(host, probe_session_id, ["orchestrator"])
	_check(orchestrator_tools.has("agent.team"), "orchestrator_has_agent_team", orchestrator_tools)
	var engine_tools := _tool_names(host, probe_session_id, ["engine-core"])
	_check(engine_tools.has("workspace.batch"), "engine_core_has_write_tool", engine_tools)

	var endpoint := _cmdline_value("--g159-endpoint=")
	_check(not endpoint.is_empty(), "mock_endpoint", endpoint)
	var config: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"api_key": "g159-test-key",
		"model": "g159-mock",
		"max_steps": 3,
		"max_tokens": 256,
		"timeout_sec": 20.0,
	})
	_check(bool(config.get("configured", false)), "mock_llm_configured", config)

	# --- approved write -------------------------------------------------
	var write_spawn := _spawn_write(host, "engine-core", "G159_TEAM_WRITE 受控写文件",
			["workspace.batch"], ["res://g159_out/"])
	_check(bool(write_spawn.get("ok", false)), "write_spawn_ok", write_spawn)
	_check(not bool(write_spawn.get("read_only", true)), "write_spawn_not_read_only", write_spawn)
	_check(int(write_spawn.get("write_count", 0)) == 1, "write_spawn_write_count", write_spawn)
	var write_started: Array = write_spawn.get("started", [])
	# _spawn_write asks for 5 steps. A writing member needs one call per file plus a
	# read-back, so the host raises the floor instead of letting it run out.
	var write_member: Dictionary = write_started[0] if write_started.size() > 0 else {}
	_check(int(write_member.get("max_steps", 0)) == 16, "write_spawn_steps_floor", write_spawn)
	_check(bool(write_member.get("max_steps_raised", false)), "write_spawn_steps_raised", write_spawn)
	var write_id := _first_child_id(write_started)
	_check(not write_id.is_empty(), "write_child_id", write_spawn)
	var pending_child := await _wait_child(host, write_id, true)
	var pending_write: Dictionary = pending_child.get("pending_write", {})
	_check(not pending_child.is_empty(), "write_child_reached_pending", pending_child)
	_check(not pending_write.is_empty(), "write_pending_present", pending_child)
	_check(String(pending_write.get("tool", "")) == "workspace.batch", "write_pending_tool", pending_write)
	_check(JSON.stringify(pending_write.get("args", {})).contains("res://g159_out/write.txt"), "write_pending_args_path", pending_write)
	_check(not FileAccess.file_exists("res://g159_out/write.txt"), "write_not_applied_before_approval")
	_check(String(pending_child.get("status", "")) == "running", "write_child_running_while_pending", pending_child)

	host.llm_set_roles(probe_chat_id, ["orchestrator"])
	for i in range(6):
		await get_tree().process_frame
	var roster_label := _find_control(EditorInterface.get_base_control(), "AgentsRoster") as Label
	var roster_cards := _find_control(EditorInterface.get_base_control(), "AgentsRosterCards") as GridContainer
	var agents_status := _find_control(EditorInterface.get_base_control(), "AgentsStatus") as Label
	_check(roster_label != null and roster_label.text.contains("等待批准"), "workbench_roster_pending_write", roster_label.text if roster_label != null else "")
	_check(agents_status != null and agents_status.text.contains("1 个写入等待批准"), "workbench_status_pending_write", agents_status.text if agents_status != null else "")
	var pending_card_ok := false
	var pending_card_detail := ""
	if roster_cards != null:
		for card in roster_cards.get_children():
			if String(card.get_meta("role", "")) != "engine-core":
				continue
			var title := card.get_node_or_null("CardBody/RoleName") as Label
			var subtitle := card.get_node_or_null("CardBody/RoleStatus") as Label
			pending_card_detail = (title.text if title != null else "?") + " / " + (subtitle.text if subtitle != null else "?")
			pending_card_ok = title != null and title.text == "引擎核心" and subtitle != null and subtitle.text.contains("等待批准")
			break
	_check(pending_card_ok, "workbench_card_pending_write", pending_card_detail)

	await _capture_if_requested(false)

	var approve_preview := _call_team_raw(host, {"action": "approve", "child_id": write_id, "approve": true}, true)
	_check(bool(approve_preview.get("ok", false)), "approve_preview_ok", approve_preview)
	_check(String(approve_preview.get("data", {}).get("would_approve", "")) == write_id, "approve_preview_child", approve_preview)

	var approved := _call_team_raw(host, {"action": "approve", "child_id": write_id, "approve": true}, false)
	_check(bool(approved.get("ok", false)), "approve_write_ok", approved)
	var approved_data: Dictionary = approved.get("data", {})
	_check(bool(approved_data.get("approved", false)), "approve_write_approved", approved_data)
	_check(String(approved_data.get("actor", "")) == "team_lead", "approve_write_actor", approved_data)
	var write_done := await _wait_child(host, write_id, false)
	_check(not write_done.is_empty() and String(write_done.get("status", "")) == "done", "write_child_done", write_done)
	_check(FileAccess.get_file_as_string("res://g159_out/write.txt") == "g159-ok", "write_file_content", FileAccess.get_file_as_string("res://g159_out/write.txt"))
	_check(String(write_done.get("text", "")).contains("g159_write_report"), "write_child_report", write_done)
	_check(int(write_done.get("writes_approved", 0)) == 1, "write_approved_count", write_done)
	_check(not bool(write_done.get("read_only", true)), "write_child_read_only_false", write_done)

	# --- human approval through the Workbench team page -----------------
	var human_spawn := _spawn_write(host, "engine-core", "G159_TEAM_HUMAN 人工批准写文件",
			["workspace.batch"], ["res://g159_out/"])
	_check(bool(human_spawn.get("ok", false)), "human_spawn_ok", human_spawn)
	var human_id := _first_child_id(human_spawn.get("started", []))
	var human_pending := await _wait_child(host, human_id, true)
	_check(not human_pending.is_empty(), "human_pending_present", human_pending)
	var approval_bar := await _wait_approval_bar()
	var approval_label := _find_control(EditorInterface.get_base_control(), "TeamApprovalStatus") as Label
	var approve_button := _find_control(EditorInterface.get_base_control(), "TeamWriteApprove") as Button
	_check(approval_bar != null and approval_bar.visible, "human_bar_visible", approval_bar)
	_check(approval_label != null and approval_label.text.contains("写入待批"), "human_bar_text", approval_label.text if approval_label != null else "")
	_check(approve_button != null, "human_approve_button", approve_button)
	if approve_button != null:
		approve_button.emit_signal("pressed")
	var human_done := await _wait_child(host, human_id, false)
	_check(not human_done.is_empty() and String(human_done.get("status", "")) == "done", "human_child_done", human_done)
	_check(FileAccess.get_file_as_string("res://g159_out/human.txt") == "g159-ok", "human_file_content", FileAccess.get_file_as_string("res://g159_out/human.txt"))
	_check(int(human_done.get("writes_approved", 0)) == 1, "human_approved_count", human_done)
	_check(String(human_done.get("last_approval_actor", "")) == "user", "human_approval_actor", human_done)

	var human_reject_spawn := _spawn_write(host, "engine-core", "G159_TEAM_HUMAN_REJECT 人工拒绝写文件",
			["workspace.batch"], ["res://g159_out/"])
	_check(bool(human_reject_spawn.get("ok", false)), "human_reject_spawn_ok", human_reject_spawn)
	var human_reject_id := _first_child_id(human_reject_spawn.get("started", []))
	var human_reject_pending := await _wait_child(host, human_reject_id, true)
	_check(not human_reject_pending.is_empty(), "human_reject_pending", human_reject_pending)
	var reject_bar := await _wait_approval_bar()
	var reject_button := _find_control(EditorInterface.get_base_control(), "TeamWriteReject") as Button
	_check(reject_bar != null and reject_bar.visible, "human_reject_bar_visible", reject_bar)
	_check(reject_button != null, "human_reject_button", reject_button)
	if reject_button != null:
		reject_button.emit_signal("pressed")
	var human_reject_done := await _wait_child(host, human_reject_id, false)
	_check(not human_reject_done.is_empty() and String(human_reject_done.get("status", "")) == "done", "human_reject_done", human_reject_done)
	_check(not FileAccess.file_exists("res://g159_out/human_reject.txt"), "human_reject_file_absent")
	_check(int(human_reject_done.get("writes_rejected", 0)) == 1, "human_reject_count", human_reject_done)
	_check(String(human_reject_done.get("last_approval_actor", "")) == "user", "human_reject_actor", human_reject_done)

	# --- rejected write -------------------------------------------------
	var reject_spawn := _spawn_write(host, "engine-core", "G159_TEAM_REJECT 拒绝写文件",
			["workspace.batch"], ["res://g159_out/"])
	_check(bool(reject_spawn.get("ok", false)), "reject_spawn_ok", reject_spawn)
	var reject_started: Array = reject_spawn.get("started", [])
	var reject_id := _first_child_id(reject_started)
	var reject_pending := await _wait_child(host, reject_id, true)
	_check(not _pending_of(reject_pending).is_empty(), "reject_pending_present", reject_pending)
	var rejected := _call_team_raw(host, {"action": "approve", "child_id": reject_id, "approve": false, "reason": "不要让子代理写这个文件"}, false)
	_check(bool(rejected.get("ok", false)), "reject_write_ok", rejected)
	var rejected_data: Dictionary = rejected.get("data", {})
	_check(not bool(rejected_data.get("approved", true)), "reject_write_not_approved", rejected_data)
	var reject_done := await _wait_child(host, reject_id, false)
	_check(not reject_done.is_empty() and String(reject_done.get("status", "")) == "done", "reject_child_done", reject_done)
	_check(not FileAccess.file_exists("res://g159_out/rejected.txt"), "reject_file_absent")
	_check(String(reject_done.get("text", "")).contains("g159_reject_report"), "reject_child_report", reject_done)
	_check(int(reject_done.get("writes_rejected", 0)) == 1, "reject_count", reject_done)

	# --- path scope denied ----------------------------------------------
	var scope_spawn := _spawn_write(host, "engine-core", "G159_TEAM_SCOPE 越界写文件",
			["workspace.batch"], ["res://g159_out/"])
	_check(bool(scope_spawn.get("ok", false)), "scope_spawn_ok", scope_spawn)
	var scope_started: Array = scope_spawn.get("started", [])
	var scope_id := _first_child_id(scope_started)
	var scope_done := await _wait_child(host, scope_id, false)
	_check(not scope_done.is_empty() and String(scope_done.get("status", "")) == "done", "scope_child_done", scope_done)
	_check(_pending_of(scope_done).is_empty(), "scope_never_pending", scope_done)
	_check(String(scope_done.get("text", "")).contains("g159_scope_report"), "scope_child_report", scope_done)
	_check(not FileAccess.file_exists("res://forbidden/scope.txt"), "scope_file_absent")

	# --- read-only member cannot write ----------------------------------
	var readonly_spawn: Dictionary = host.llm_team_spawn(probe_chat_id, probe_session_id,
			[{"role": "engine-core", "task": "G159_TEAM_READONLY 试图写文件"}], 3, 30000)
	_check(bool(readonly_spawn.get("ok", false)), "readonly_spawn_ok", readonly_spawn)
	var readonly_started: Array = readonly_spawn.get("started", [])
	var readonly_id := _first_child_id(readonly_started)
	var readonly_done := await _wait_child(host, readonly_id, false)
	_check(not readonly_done.is_empty() and String(readonly_done.get("status", "")) == "done", "readonly_child_done", readonly_done)
	_check(String(readonly_done.get("text", "")).contains("g159_readonly_report"), "readonly_child_report", readonly_done)
	_check(not FileAccess.file_exists("res://g159_out/readonly.txt"), "readonly_file_absent")
	# g296: a read-only member reported "the write tools do not exist" and the lead
	# believed it. The grant, not the system, hid them; both the prompt and the
	# result have to say that.
	_check(String(readonly_done.get("scope_note", "")).contains("只读"),
			"readonly_scope_note", readonly_done)
	var readonly_child := _find_child(host.llm_subagents(probe_chat_id), readonly_id)
	_check(String(readonly_child.get("task", "")).contains("按只读权限过滤"),
			"readonly_prompt_scope_warning", readonly_child)

	# --- tool scope denied ----------------------------------------------
	var toolscope_spawn := _spawn_write(host, "patch-docs", "G159_TEAM_TOOLSCOPE 越界工具",
			["workspace.apply_patch"], ["res://g159_out/"])
	_check(bool(toolscope_spawn.get("ok", false)), "toolscope_spawn_ok", toolscope_spawn)
	var toolscope_started: Array = toolscope_spawn.get("started", [])
	var toolscope_id := _first_child_id(toolscope_started)
	var toolscope_done := await _wait_child(host, toolscope_id, false)
	_check(not toolscope_done.is_empty() and String(toolscope_done.get("status", "")) == "done", "toolscope_child_done", toolscope_done)
	_check(String(toolscope_done.get("text", "")).contains("g159_toolscope_report"), "toolscope_child_report", toolscope_done)
	_check(not FileAccess.file_exists("res://g159_out/toolscope.txt"), "toolscope_file_absent")

	# --- lexical traversal cannot escape the granted path prefix ---------
	var traverse_spawn := _spawn_write(host, "engine-core", "G159_TEAM_TRAVERSE 路径穿越",
			["workspace.batch"], ["res://g159_out/"])
	_check(bool(traverse_spawn.get("ok", false)), "traverse_spawn_ok", traverse_spawn)
	var traverse_started: Array = traverse_spawn.get("started", [])
	var traverse_id := _first_child_id(traverse_started)
	var traverse_done := await _wait_child(host, traverse_id, false)
	_check(not traverse_done.is_empty() and String(traverse_done.get("status", "")) == "done", "traverse_child_done", traverse_done)
	_check(_pending_of(traverse_done).is_empty(), "traverse_never_pending", traverse_done)
	_check(String(traverse_done.get("text", "")).contains("g159_traverse_report"), "traverse_child_report", traverse_done)
	_check(not FileAccess.file_exists("res://forbidden/traverse.txt"), "traverse_file_absent")

	# --- file-level scope: one granted file, content mentions other paths ---
	# G296: the lead grants write_paths=["res://g159_out/only.txt"] and the
	# member writes exactly that file with a body that mentions another project
	# path. Both used to fail: the prefix check turned a file grant into
	# "res://g159_out/only.txt/", and the scope scan read the content string as a
	# second target. A team that cannot write a scene, a script or an acceptance
	# contract that names its own resources cannot do the job at all.
	var filescope_spawn := _spawn_write(host, "engine-core", "G159_TEAM_FILE_SCOPE 单文件授权写入",
			["workspace.write"], ["res://g159_out/only.txt"])
	_check(bool(filescope_spawn.get("ok", false)), "filescope_spawn_ok", filescope_spawn)
	var filescope_id := _first_child_id(filescope_spawn.get("started", []))
	var filescope_pending := await _wait_child(host, filescope_id, true)
	var filescope_pending_write: Dictionary = filescope_pending.get("pending_write", {})
	_check(not filescope_pending_write.is_empty(), "filescope_pending_present", filescope_pending)
	_check(JSON.stringify(filescope_pending_write.get("args", {})).contains("res://forbidden/mention.txt"),
			"filescope_pending_args_content", filescope_pending_write)
	await _call_team_raw(host, {"action": "approve", "child_id": filescope_id, "approve": true}, false)
	# workspace.write stages the file; the member then has to call changes.keep,
	# which is itself a child write and stops for a second approval.
	for i in range(240):
		await get_tree().create_timer(0.05).timeout
		var keep_child := _find_child(host.llm_subagents(probe_chat_id), filescope_id)
		if keep_child.is_empty():
			break
		var keep_pending_write := _pending_of(keep_child)
		if String(keep_pending_write.get("tool", "")) == "changes.keep":
			await _call_team_raw(host, {"action": "approve", "child_id": filescope_id, "approve": true}, false)
			break
		if String(keep_child.get("status", "")) != "running":
			break
	var filescope_done := await _wait_child(host, filescope_id, false)
	_check(not filescope_done.is_empty() and String(filescope_done.get("status", "")) == "done",
			"filescope_child_done", filescope_done)
	_check(FileAccess.get_file_as_string("res://g159_out/only.txt").contains("res://forbidden/mention.txt"),
			"filescope_file_content", FileAccess.get_file_as_string("res://g159_out/only.txt"))
	_check(String(filescope_done.get("text", "")).contains("g159_filescope_report"),
			"filescope_report", filescope_done)

	# --- file-level scope still denies a different file -------------------
	var fileescape_spawn := _spawn_write(host, "engine-core", "G159_TEAM_FILE_ESCAPE 单文件越界",
			["workspace.write"], ["res://g159_out/only.txt"])
	_check(bool(fileescape_spawn.get("ok", false)), "fileescape_spawn_ok", fileescape_spawn)
	var fileescape_id := _first_child_id(fileescape_spawn.get("started", []))
	var fileescape_done := await _wait_child(host, fileescape_id, false)
	_check(_pending_of(fileescape_done).is_empty(), "fileescape_never_pending", fileescape_done)
	_check(not fileescape_done.is_empty() and String(fileescape_done.get("status", "")) == "done",
			"fileescape_child_done", fileescape_done)
	_check(not FileAccess.file_exists("res://g159_out/other.txt"), "fileescape_file_absent")
	_check(String(fileescape_done.get("text", "")).contains("g159_fileescape_report"),
			"fileescape_report", fileescape_done)

	# --- a writing member with a tiny step budget gets a floor ------------
	# g296: the lead spawned members with max_steps=4 plus write scope and then had
	# to cancel them with nothing on disk. A write grant must buy enough steps to
	# finish, so this member needs six reads plus a report - more than the 5 asked.
	var floor_spawn := _spawn_write(host, "engine-core", "G159_TEAM_FLOOR 小预算写成员",
			["workspace.write"], ["res://g159_out/"])
	_check(bool(floor_spawn.get("ok", false)), "floor_spawn_ok", floor_spawn)
	var floor_started: Array = floor_spawn.get("started", [])
	var floor_id := _first_child_id(floor_started)
	var floor_done := await _wait_child(host, floor_id, false)
	_check(not floor_done.is_empty() and String(floor_done.get("status", "")) == "done",
			"floor_child_done", floor_done)
	_check(int(floor_done.get("steps", 0)) > 5, "floor_child_used_over_budget", floor_done)
	_check(int(floor_done.get("max_steps", 0)) == 16, "floor_child_max_steps", floor_done)
	_check(String(floor_done.get("text", "")).contains("g159_floor_report"), "floor_child_report", floor_done)

	# --- running out of steps must not read as "done" ---------------------
	# A read-only member gets no floor, so this one burns all 5 steps and can only
	# manage a wrap-up. The lead has to be able to see that difference.
	var budget_tasks: Array = [{"role": "engine-core", "task": "G159_TEAM_BUDGET 步数耗尽"}]
	var budget_spawn: Dictionary = host.llm_team_spawn(probe_chat_id, probe_session_id, budget_tasks, 5, 30000)
	_check(bool(budget_spawn.get("ok", false)), "budget_spawn_ok", budget_spawn)
	var budget_id := _first_child_id(budget_spawn.get("started", []))
	var budget_done := await _wait_child(host, budget_id, false)
	_check(not budget_done.is_empty() and String(budget_done.get("status", "")) == "done",
			"budget_child_done", budget_done)
	_check(int(budget_done.get("steps", 0)) == 5, "budget_child_steps", budget_done)
	_check(int(budget_done.get("max_steps", 0)) == 5, "budget_child_max_steps", budget_done)
	_check(bool(budget_done.get("budget_exhausted", false)), "budget_child_flagged", budget_done)

	# --- report and UI after completion --------------------------------
	var final_report: Dictionary = host.llm_team_report(probe_chat_id)
	_check(bool(final_report.get("ok", false)), "team_report_ok", final_report)
	var report_text := String(final_report.get("report", ""))
	_check(report_text.contains("写权限") and report_text.contains("g159_write_report"), "team_report_write_member", report_text)
	# The report must carry the same verdict, not only the per-child snapshot.
	var report_flagged := false
	for entry in final_report.get("members", []):
		if bool(Dictionary(entry).get("budget_exhausted", false)):
			report_flagged = true
	_check(report_flagged, "team_report_budget_member", final_report.get("members", []))
	_check(report_text.contains("g159_reject_report"), "team_report_rejected_member", report_text)
	var report_summary: Dictionary = final_report.get("summary", {})
	_check(int(report_summary.get("writes_pending", -1)) == 0, "team_report_no_pending_write", report_summary)
	_check(int(report_summary.get("write_children", 0)) >= 3, "team_report_write_children", report_summary)

	var after_team: Array = host.llm_chats().get("chats", [])
	_check(after_team.size() == 1, "team_never_becomes_chats", after_team.size())

	host.llm_set_roles(probe_chat_id, ["orchestrator"])
	for i in range(4):
		await get_tree().process_frame
	var final_status := _find_control(EditorInterface.get_base_control(), "AgentsStatus") as Label
	_check(final_status != null and final_status.text.contains("已派出"), "workbench_team_status_after_write", final_status.text if final_status != null else "")

	await _capture_if_requested(true)
	_finish(0)


func _enter_tree() -> void:
	call_deferred("_run")
