@tool
extends EditorPlugin

# G157 acceptance probe: the parent orchestrator plus independently-contexted
# read-only team members, and the Chinese-only Workbench surface.

var failures: Array = []
var probe_session_id := ""
var probe_chat_id := ""


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G157_PASS=", name)
	else:
		failures.append(name)
		print("G157_FAIL=", name, " ", JSON.stringify(detail))


func _has_cjk(text: String) -> bool:
	for i in text.length():
		var code := text.unicode_at(i)
		if code >= 0x4E00 and code <= 0x9FFF:
			return true
	return false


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


func _call_team(host, args: Dictionary, dry_run: bool = true) -> Dictionary:
	var options := {"dry_run": dry_run, "chat_id": probe_chat_id}
	var result: Dictionary = host.call_tool_ex(probe_session_id, "agent.team", args, options)
	_check(bool(result.get("ok", false)), "team_tool_ok_" + String(args.get("action", "?")), result)
	return result.get("data", {})


func _capture(path: String) -> void:
	if path.is_empty():
		return
	await get_tree().process_frame
	RenderingServer.force_draw(false)
	var image := get_viewport().get_texture().get_image()
	var error := image.save_png(path)
	print("G157_SCREENSHOT=", path, " ERROR=", error)


func _capture_if_requested() -> void:
	var chat_target := ""
	var team_target := ""
	var report_target := ""
	for arg in OS.get_cmdline_args():
		if arg.begins_with("--g157-shot-chat="):
			chat_target = arg.substr("--g157-shot-chat=".length())
		elif arg.begins_with("--g157-shot-team="):
			team_target = arg.substr("--g157-shot-team=".length())
		elif arg.begins_with("--g157-shot-report="):
			report_target = arg.substr("--g157-shot-report=".length())
	if not team_target.is_empty() or not report_target.is_empty():
		var tabs_team := _find_control(EditorInterface.get_base_control(), "WorkbenchTabs") as TabContainer
		var report_button := _find_control(EditorInterface.get_base_control(), "AgentsReport") as Button
		if tabs_team != null:
			tabs_team.current_tab = 1
			for i in range(8):
				await get_tree().process_frame
		if report_button != null and report_button.text == "返回成员":
			report_button.emit_signal("pressed")
			for i in range(6):
				await get_tree().process_frame
		if not team_target.is_empty():
			await _capture(team_target)
		if not report_target.is_empty():
			if report_button != null and report_button.text == "汇总报告":
				report_button.emit_signal("pressed")
				for i in range(6):
					await get_tree().process_frame
			await _capture(report_target)
	if not chat_target.is_empty():
		var tabs_chat := _find_control(EditorInterface.get_base_control(), "WorkbenchTabs") as TabContainer
		if tabs_chat != null:
			tabs_chat.current_tab = 0
			for i in range(8):
				await get_tree().process_frame
			await _capture(chat_target)


func _finish(code: int) -> void:
	print("G157_FAILURES=", failures.size())
	print("G157_RESULT=", "PASS" if failures.is_empty() else "FAIL")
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

	var host = Engine.get_singleton("AgentHost")
	_check(host != null, "host_present")
	if host == null:
		_finish(2)
		return

	var policy: Dictionary = host.team_policy()
	_check(bool(policy.get("loaded", false)), "policy_loaded", policy)
	_check(bool(policy.get("valid", false)), "policy_valid", policy)
	_check(String(policy.get("preset", "")) == "godot-engine-team", "policy_preset", policy)

	var labels := {
		"viewer": "巡检员",
		"orchestrator": "编排者",
		"engine-core": "引擎核心",
		"renderer": "渲染",
		"physics": "物理",
		"build": "构建",
		"module": "模块",
		"patch-docs": "补丁文档",
		"admin": "管理员",
	}
	var labels_ok := true
	for role in policy.get("roles", []):
		if typeof(role) != TYPE_DICTIONARY:
			labels_ok = false
			continue
		var role_name := String(role.get("name", ""))
		var role_label := String(role.get("label", ""))
		if role_label.strip_edges().is_empty():
			labels_ok = false
		if labels.has(role_name) and role_label != String(labels[role_name]):
			labels_ok = false
	_check(labels_ok, "policy_chinese_labels", policy.get("roles", []))

	var snapshot: Dictionary = host.get_snapshot()
	probe_session_id = String(snapshot.get("session_id", ""))
	probe_chat_id = String(host.llm_chats().get("active_id", ""))
	_check(not probe_session_id.is_empty(), "session_present", snapshot)
	_check(not probe_chat_id.is_empty(), "chat_present")
	var ui_is_chinese := String(TranslationServer.get_tool_locale()).begins_with("zh")
	var mode_prompt: String = host.work_mode_prompt()
	_check(_has_cjk(mode_prompt) == ui_is_chinese, "work_mode_prompt_locale", mode_prompt)
	var engine_standard := ""
	for row in policy.get("roles", []):
		if String(row.get("name", "")) == "engine-core":
			engine_standard = String(row.get("standard", ""))
	_check(not engine_standard.is_empty() and _has_cjk(engine_standard) == ui_is_chinese,
			"role_standard_locale", engine_standard)
	if probe_session_id.is_empty() or probe_chat_id.is_empty():
		_finish(2)
		return

	var set_lead: Dictionary = host.llm_set_roles(probe_chat_id, ["orchestrator"])
	_check(bool(set_lead.get("ok", false)), "set_orchestrator", set_lead)

	var orchestrator_tools := _tool_names(host, probe_session_id, ["orchestrator"])
	_check(orchestrator_tools.has("agent.team"), "orchestrator_has_agent_team", orchestrator_tools)
	var viewer_tools := _tool_names(host, probe_session_id, ["viewer"])
	_check(not viewer_tools.has("agent.team"), "viewer_hides_agent_team", viewer_tools)

	var roster: Dictionary = host.llm_team_roster(probe_chat_id)
	_check(bool(roster.get("ok", false)), "roster_ok", roster)
	_check(String(roster.get("team_name", "")) == "引擎研发团队", "roster_team_name", roster)
	_check(String(roster.get("lead_role", "")) == "orchestrator", "roster_lead_role", roster)
	_check(int(roster.get("member_count", 0)) == Array(roster.get("members", [])).size() and int(roster.get("member_count", 0)) > 0, "roster_member_count", roster)
	var members: Array = roster.get("members", [])
	var member_labels_ok := true
	for member in members:
		if typeof(member) != TYPE_DICTIONARY:
			member_labels_ok = false
			continue
		if String(member.get("label", "")).strip_edges().is_empty():
			member_labels_ok = false
		if String(member.get("name", "")) == "admin" or String(member.get("name", "")) == "orchestrator":
			member_labels_ok = false
	_check(member_labels_ok, "roster_member_labels", members)
	_check(String(roster.get("note", "")).contains("只读子代理"), "roster_read_only_note", roster)

	var roster_tool := _call_team(host, {"action": "roster"})
	_check(String(roster_tool.get("team_name", "")) == "引擎研发团队", "team_tool_roster", roster_tool)
	_check(int(roster_tool.get("member_count", 0)) == Array(roster_tool.get("members", [])).size() and int(roster_tool.get("member_count", 0)) == int(roster.get("member_count", -1)), "team_tool_member_count", roster_tool)

	var tasks: Array = [
		{"role": "engine-core", "task": "检查引擎入口与构建脚本的调用链"},
		{"role": "renderer", "task": "检查渲染流程和截图回读路径"},
	]
	var spawn_preview := _call_team(host, {"action": "spawn", "tasks": tasks, "max_steps": 3, "timeout_ms": 20000})
	_check(int(spawn_preview.get("would_spawn", 0)) == 2, "team_tool_spawn_preview_count", spawn_preview)
	_check(bool(spawn_preview.get("read_only", false)), "team_tool_spawn_preview_read_only", spawn_preview)
	var preview_roles: Array = spawn_preview.get("roles", [])
	_check(preview_roles.has("engine-core") and preview_roles.has("renderer"), "team_tool_spawn_preview_roles", spawn_preview)

	var cancel_preview := _call_team(host, {"action": "cancel", "child_id": ""})
	_check(String(cancel_preview.get("would_cancel", "")).contains("全部"), "team_tool_cancel_preview", cancel_preview)

	var five_tasks: Array = []
	for i in range(5):
		five_tasks.append({"role": "engine-core", "task": "任务 " + str(i)})
	var too_many: Dictionary = host.llm_team_spawn(probe_chat_id, probe_session_id, five_tasks, 1, 5000)
	_check(not bool(too_many.get("ok", false)), "team_spawn_rejects_five", too_many)
	_check(String(too_many.get("code", "")) == "invalid_params", "team_spawn_five_code", too_many)

	var bad_role: Dictionary = host.llm_team_spawn(probe_chat_id, probe_session_id,
			[{"role": "admin", "task": "不应被派出"}], 1, 5000)
	_check(not bool(bad_role.get("ok", false)), "team_spawn_rejects_admin", bad_role)

	# Without a configured model the member cannot start; the lead must get a
	# clean failure and no running child left behind.
	var no_model: Dictionary = host.llm_team_spawn(probe_chat_id, probe_session_id,
			[{"role": "engine-core", "task": "只读检查入口"}], 1, 5000)
	_check(not bool(no_model.get("ok", false)), "team_spawn_no_model_fails", no_model)
	_check(Array(no_model.get("started", [])).is_empty(), "team_spawn_no_model_no_started", no_model)
	var running_left := 0
	for child in host.llm_subagents(probe_chat_id):
		if typeof(child) == TYPE_DICTIONARY and String(child.get("status", "")) == "running":
			running_left += 1
	_check(running_left == 0, "team_spawn_no_model_no_running", running_left)

	# With the deterministic mock endpoint configured, two members must actually
	# start, run in their own contexts, and finish with their own reports.
	var endpoint := _cmdline_value("--g157-endpoint=")
	_check(not endpoint.is_empty(), "mock_endpoint", endpoint)
	var config: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"api_key": "g157-test-key",
		"model": "g157-mock",
		"max_steps": 2,
		"max_tokens": 256,
		"timeout_sec": 20.0,
	})
	_check(bool(config.get("configured", false)), "mock_llm_configured", config)
	var mock_tasks: Array = [
		{"role": "engine-core", "task": "G157_TEAM_EC 只读检查入口"},
		{"role": "renderer", "task": "G157_TEAM_RENDER 只读检查渲染"},
	]
	var mock_spawn: Dictionary = host.llm_team_spawn(probe_chat_id, probe_session_id, mock_tasks, 2, 20000)
	_check(bool(mock_spawn.get("ok", false)), "team_spawn_mock_ok", mock_spawn)
	_check(Array(mock_spawn.get("started", [])).size() == 2, "team_spawn_mock_started", mock_spawn)
	var mock_done := false
	var reports := {"engine_core_report": false, "renderer_report": false}
	for i in range(200):
		await get_tree().create_timer(0.05).timeout
		var running := 0
		for child in host.llm_subagents(probe_chat_id):
			if typeof(child) != TYPE_DICTIONARY:
				continue
			if String(child.get("status", "")) == "running":
				running += 1
			var text := String(child.get("text", ""))
			if text.find("engine_core_report") >= 0:
				reports["engine_core_report"] = true
			if text.find("renderer_report") >= 0:
				reports["renderer_report"] = true
		if running == 0 and reports["engine_core_report"] and reports["renderer_report"]:
			mock_done = true
			break
	_check(mock_done, "team_spawn_mock_members_done", reports)
	_check(bool(reports["engine_core_report"]) and bool(reports["renderer_report"]), "team_spawn_mock_reports", reports)
	var after_team: Array = host.llm_chats().get("chats", [])
	_check(after_team.size() == 1, "team_never_becomes_chats", after_team.size())

	var team_report: Dictionary = host.llm_team_report(probe_chat_id)
	_check(bool(team_report.get("ok", false)), "team_report_ok", team_report)
	_check(int(team_report.get("member_count", 0)) == 2, "team_report_member_count", team_report)
	var report_text := String(team_report.get("report", ""))
	_check(report_text.contains("团队汇总报告") and report_text.contains("engine_core_report") and report_text.contains("renderer_report"),
			"team_report_contains_member_reports", report_text)
	var report_tool := _call_team(host, {"action": "report"})
	_check(String(report_tool.get("report", "")).contains("团队汇总报告"), "team_tool_report", report_tool)

	# Force one dock refresh through a normal host write. The Workbench polls on
	# its own timer in a real editor; headless process frames are too slow to
	# wait for a 30-frame tick inside this probe.
	host.llm_set_roles(probe_chat_id, ["orchestrator"])
	for i in range(4):
		await get_tree().process_frame

	var brand := _find_control(EditorInterface.get_base_control(), "AgentBrand") as Label
	_check(brand != null and brand.text == "智能体", "workbench_brand_chinese")
	var tabs := _find_control(EditorInterface.get_base_control(), "WorkbenchTabs") as TabContainer
	_check(tabs != null, "workbench_tabs_present")
	if tabs != null:
		var expected_titles := ["对话", "团队", "审批", "资源", "任务", "活动", "问题", "审阅"]
		var titles: Array = []
		for i in range(tabs.get_tab_count()):
			titles.append(tabs.get_tab_title(i))
		_check(titles == expected_titles, "workbench_tabs_chinese", titles)
	var phase := _find_control(EditorInterface.get_base_control(), "ChatPhase") as Label
	_check(phase != null and phase.text == "空闲", "workbench_phase_chinese", phase.text if phase != null else "")
	var roster_label := _find_control(EditorInterface.get_base_control(), "AgentsRoster") as Label
	_check(roster_label != null and roster_label.text.contains("引擎研发团队"), "workbench_roster_team", roster_label.text if roster_label != null else "")
	_check(roster_label != null and roster_label.text.contains("编排者"), "workbench_roster_lead_chinese", roster_label.text if roster_label != null else "")
	var roster_cards := _find_control(EditorInterface.get_base_control(), "AgentsRosterCards") as GridContainer
	_check(roster_cards != null and roster_cards.get_child_count() == 8, "workbench_roster_cards", str(roster_cards.get_child_count()) if roster_cards != null else "missing")
	var card_status_ok := false
	var card_status_detail := ""
	if roster_cards != null:
		for card in roster_cards.get_children():
			if String(card.get_meta("role", "")) != "engine-core":
				continue
			var title := card.get_node_or_null("CardBody/RoleName") as Label
			var subtitle := card.get_node_or_null("CardBody/RoleStatus") as Label
			card_status_detail = (title.text if title != null else "?") + " / " + (subtitle.text if subtitle != null else "?")
			card_status_ok = title != null and title.text == "引擎核心" and subtitle != null and subtitle.text.contains("完成")
			break
	_check(card_status_ok, "workbench_roster_live_status", card_status_detail)
	var report_button := _find_control(EditorInterface.get_base_control(), "AgentsReport") as Button
	_check(report_button != null and not report_button.disabled, "workbench_report_button")
	if report_button != null:
		report_button.emit_signal("pressed")
		for i in range(8):
			await get_tree().process_frame
	var agents_log := _find_control(EditorInterface.get_base_control(), "AgentsLog") as RichTextLabel
	var agents_text := agents_log.get_parsed_text() if agents_log != null else ""
	_check(agents_log != null and agents_text.contains("团队汇总报告"), "workbench_report_rendered", agents_text.substr(0, 240))
	_check(agents_log != null and agents_text.contains("engine_core_report") and agents_text.contains("renderer_report"),
			"workbench_report_member_text", agents_text.substr(0, 480))
	var role_select := _find_control(EditorInterface.get_base_control(), "ChatRoleSelect") as OptionButton
	_check(role_select != null, "workbench_role_select_present")
	if role_select != null:
		var raw_ids_exposed := false
		var chinese_labels_exposed := false
		for i in range(role_select.get_item_count()):
			var text := role_select.get_item_text(i)
			if text.contains("engine-core") or text.contains("orchestrator"):
				raw_ids_exposed = true
			if text.contains("引擎核心") or text.contains("编排者"):
				chinese_labels_exposed = true
		_check(not raw_ids_exposed, "workbench_role_ids_hidden", role_select.get_item_text(0))
		_check(chinese_labels_exposed, "workbench_role_labels_chinese")

	await _capture_if_requested()
	_finish(0)
