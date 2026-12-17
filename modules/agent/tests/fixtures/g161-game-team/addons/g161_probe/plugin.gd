@tool
extends EditorPlugin

# G161 acceptance probe: the professional game-development role pack. The
# the 22 member jobs must be visible in Chinese, carry distinct tool scopes,
# and run as independent children under the producer/orchestrator.

var failures: Array = []
var probe_session_id := ""
var probe_chat_id := ""

const ROLE_LABELS := {
	"orchestrator": "项目负责人",
	"qa": "测试（QA）",
	"performance": "性能与兼容性测试",
	"release": "构建与发布",
	"localization": "本地化",
	"designer": "主策划",
	"combat": "战斗策划",
	"numeric": "数值策划",
	"level": "关卡策划",
	"narrative": "文案策划",
	"art": "主美术",
	"concept": "原画（概念设计）",
	"model-3d": "3D 角色",
	"environment": "3D 场景与地编",
	"ui": "UI 与 UX 设计",
	"animation": "动画",
	"vfx": "特效（VFX）",
	"tech-art": "技术美术（TA）",
	"audio": "音频设计",
	"program-lead": "主程序",
	"godot": "Godot 游戏开发",
	"engine-dev": "引擎与图形渲染开发",
	"server": "服务端开发",
	"tools": "工具与管线工程师",
	"security": "安全与合规工程师",
}

const ROLE_MATRIX := {
	"qa": [["test.run", "playtest.run"], ["workspace.apply_patch"]],
	"performance": [["runtime.stats", "playtest.run"], ["workspace.apply_patch"]],
	"release": [["export.run", "project.query"], ["scene.mutate"]],
	"localization": [["localization.mutate", "resource.mutate"], ["scene.mutate"]],
	"designer": [["workspace.batch", "resource.mutate", "resource.save", "playtest.run"], ["scene.mutate", "engine.build"]],
	"combat": [["scene.mutate", "physics.mutate", "script.run"], ["audio.mutate"]],
	"numeric": [["resource.mutate", "curve.mutate", "script.run"], ["scene.mutate"]],
	"level": [["scene.mutate", "tilemap.mutate", "tileset.mutate", "navigation.bake", "physics.mutate", "playtest.run"], ["workspace.apply_patch", "script.run"]],
	"narrative": [["localization.mutate", "workspace.batch", "resource.mutate"], ["scene.mutate", "image.mutate"]],
	"art": [["image.mutate", "material.mutate", "shader.mutate", "theme.mutate", "mesh.mutate"], ["script.run", "scene.mutate"]],
	"concept": [["image.mutate", "resource.mutate"], ["scene.mutate"]],
	"model-3d": [["mesh.mutate", "material.mutate"], ["scene.mutate"]],
	"environment": [["scene.mutate", "tileset.mutate", "navigation.bake"], ["script.run"]],
	"ui": [["theme.mutate", "runtime.ui", "project.setting"], ["audio.mutate"]],
	"animation": [["animation.mutate", "curve.mutate", "runtime.animation", "scene.mutate", "resource.mutate", "resource.save", "skeleton.mutate"], ["audio.mutate"]],
	"vfx": [["particles.mutate", "material.mutate", "shader.mutate", "shader.validate"], ["script.run"]],
	"tech-art": [["material.mutate", "shader.mutate", "shader.query", "gi.bake"], ["script.run"]],
	"audio": [["audio.mutate", "audio.query", "runtime.audio"], ["scene.mutate", "image.mutate"]],
	"program-lead": [["workspace.apply_patch", "script.run", "engine.build", "project.input", "project.setting", "playtest.run"], ["scene.mutate", "audio.mutate"]],
	"godot": [["script.run", "engine.build", "scene.mutate", "scene.create", "scene.save", "scene.open"], ["audio.mutate"]],
	"engine-dev": [["engine.build", "project.input"], ["scene.mutate"]],
	"server": [["script.run", "runtime.input"], ["scene.mutate"]],
	"tools": [["workspace.batch", "engine.build", "sandbox.probe"], ["scene.mutate", "runtime.run"]],
	"security": [["sandbox.status", "git.diff", "workspace.apply_patch"], ["scene.mutate", "export.run"]],
}


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G161_PASS=", name)
	else:
		failures.append(name)
		print("G161_FAIL=", name, " ", JSON.stringify(detail))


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


func _cmdline_value(prefix: String) -> String:
	for arg in OS.get_cmdline_args():
		if arg.begins_with(prefix):
			return arg.substr(prefix.length())
	return ""


func _tool_names(host, session_id: String, roles: Array) -> Array:
	var names: Array = []
	for item in host.list_tools_for_roles(session_id, roles):
		if typeof(item) == TYPE_DICTIONARY:
			names.append(String(item.get("name", "")))
	return names


func _expect_tools(host, session_id: String, role: String, present: Array, absent: Array) -> void:
	var names := _tool_names(host, session_id, [role])
	_check(names.size() > 0, role + "_nonempty", names.size())
	for name in present:
		_check(names.has(name), role + "_has_" + String(name), names)
	for name in absent:
		_check(not names.has(name), role + "_hides_" + String(name), names)


func _call_team(host, args: Dictionary, dry_run: bool = true) -> Dictionary:
	var options := {"dry_run": dry_run, "chat_id": probe_chat_id}
	var result: Dictionary = host.call_tool_ex(probe_session_id, "agent.team", args, options)
	_check(bool(result.get("ok", false)), "team_tool_ok_" + String(args.get("action", "?")), result)
	return result.get("data", {})


func _wait_reports(host, wanted: Array, max_ticks: int = 400) -> Dictionary:
	var seen := {}
	for i in range(max_ticks):
		await get_tree().create_timer(0.05).timeout
		var running := 0
		for child in host.llm_subagents(probe_chat_id):
			if typeof(child) != TYPE_DICTIONARY:
				continue
			if String(child.get("status", "")) == "running":
				running += 1
			var text := String(child.get("text", ""))
			for tag in wanted:
				if text.find(String(tag)) >= 0:
					seen[tag] = true
		if running == 0 and seen.size() == wanted.size():
			break
	return seen


func _capture(path: String) -> void:
	if path.is_empty():
		return
	await get_tree().process_frame
	RenderingServer.force_draw(false)
	var image := get_viewport().get_texture().get_image()
	var error := image.save_png(path)
	print("G161_SCREENSHOT=", path, " ERROR=", error)


func _capture_if_requested() -> void:
	var chat_target := _cmdline_value("--g161-shot-chat=")
	var team_target := _cmdline_value("--g161-shot-team=")
	var report_target := _cmdline_value("--g161-shot-report=")
	if chat_target.is_empty() and team_target.is_empty() and report_target.is_empty():
		return
	var tabs := _find_control(EditorInterface.get_base_control(), "WorkbenchTabs") as TabContainer
	if not chat_target.is_empty():
		if tabs != null:
			tabs.current_tab = 0
			for i in range(8):
				await get_tree().process_frame
		var chat_open := _find_control(EditorInterface.get_base_control(), "TeamActivityOpen") as Button
		if chat_open != null:
			chat_open.emit_signal("pressed")
			for i in range(5):
				await get_tree().process_frame
		await _capture(chat_target)
	var team_entry := _find_control(EditorInterface.get_base_control(), "ChatTeamBadge") as Button
	if team_entry != null:
		team_entry.emit_signal("pressed")
		for i in range(8):
			await get_tree().process_frame
	var report_button := _find_control(EditorInterface.get_base_control(), "AgentsReport") as Button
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


func _finish(code: int) -> void:
	print("G161_FAILURES=", failures.size())
	print("G161_RESULT=", "PASS" if failures.is_empty() else "FAIL")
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
	_check(String(policy.get("preset", "")) == "godot-game-team", "policy_preset", policy)
	_check(String(policy.get("default_role", "")) == "orchestrator", "policy_default_producer", policy)

	var expected_roles: Array = [
		"orchestrator", "qa", "performance", "release", "localization",
		"designer", "combat", "numeric", "level", "narrative",
		"art", "concept", "model-3d", "environment", "ui",
		"animation", "vfx", "tech-art", "audio",
		"program-lead", "godot", "engine-dev", "server",
		"tools", "security",
	]
	_check(int(policy.get("role_count", 0)) == expected_roles.size(), "policy_role_count", policy)
	var role_names: Array = []
	var labels_ok := true
	var descriptions_ok := true
	for role in policy.get("roles", []):
		if typeof(role) != TYPE_DICTIONARY:
			labels_ok = false
			descriptions_ok = false
			continue
		var role_name := String(role.get("name", ""))
		role_names.append(role_name)
		if String(role.get("label", "")).strip_edges().is_empty():
			labels_ok = false
		if ROLE_LABELS.has(role_name) and String(role.get("label", "")) != String(ROLE_LABELS[role_name]):
			labels_ok = false
		if String(role.get("description", "")).strip_edges().is_empty():
			descriptions_ok = false
		if String(role.get("standard", "")).strip_edges().length() < 12:
			descriptions_ok = false
		if int(role.get("allow_count", 0)) <= 0:
			descriptions_ok = false
	_check(labels_ok, "policy_chinese_labels", policy.get("roles", []))
	_check(descriptions_ok, "policy_role_descriptions", policy.get("roles", []))
	for name in expected_roles:
		_check(role_names.has(name), "policy_has_" + String(name), role_names)

	var snapshot: Dictionary = host.get_snapshot()
	probe_session_id = String(snapshot.get("session_id", ""))
	probe_chat_id = String(host.llm_chats().get("active_id", ""))
	_check(not probe_session_id.is_empty(), "session_present", snapshot)
	_check(not probe_chat_id.is_empty(), "chat_present")
	if probe_session_id.is_empty() or probe_chat_id.is_empty():
		_finish(2)
		return

	var set_lead: Dictionary = host.llm_set_roles(probe_chat_id, ["orchestrator"])
	_check(bool(set_lead.get("ok", false)), "set_producer", set_lead)

	var roster: Dictionary = host.llm_team_roster(probe_chat_id)
	_check(bool(roster.get("ok", false)), "roster_ok", roster)
	_check(String(roster.get("team_name", "")) == "游戏研发团队", "roster_team_name", roster)
	_check(String(roster.get("lead_role", "")) == "orchestrator", "roster_lead_role", roster)
	var lead: Dictionary = roster.get("lead", {})
	_check(String(lead.get("label", "")) == "项目负责人", "roster_lead_label", lead)
	# The roster is "every role except the lead", so the count must follow the live
	# policy instead of a snapshot of it: member_count == members.size() == roles - 1.
	var expected_members := int(policy.get("role_count", 0)) - 1
	_check(int(roster.get("member_count", 0)) == Array(roster.get("members", [])).size() and int(roster.get("member_count", 0)) == expected_members, "roster_member_count", {
		"member_count": roster.get("member_count", 0),
		"members": Array(roster.get("members", [])).size(),
		"role_count": policy.get("role_count", 0),
	})
	var member_names: Array = []
	var member_labels_ok := true
	for member in roster.get("members", []):
		if typeof(member) != TYPE_DICTIONARY:
			member_labels_ok = false
			continue
		var member_name := String(member.get("name", ""))
		member_names.append(member_name)
		if String(member.get("label", "")).strip_edges().is_empty():
			member_labels_ok = false
		if member_name == "orchestrator" or member_name == "admin":
			member_labels_ok = false
	_check(member_labels_ok, "roster_member_labels", roster.get("members", []))
	_check(String(roster.get("note", "")).contains("只读子代理"), "roster_read_only_note", roster)

	var roster_tool := _call_team(host, {"action": "roster"})
	_check(String(roster_tool.get("team_name", "")) == "游戏研发团队", "team_tool_roster", roster_tool)
	_check(int(roster_tool.get("member_count", 0)) == Array(roster_tool.get("members", [])).size() and int(roster_tool.get("member_count", 0)) == expected_members, "team_tool_member_count", roster_tool)

	var catalog_tool := _call_team(host, {"action": "catalog"})
	_check(int(catalog_tool.get("member_count", 0)) == Array(catalog_tool.get("members", [])).size() and int(catalog_tool.get("member_count", 0)) == expected_members, "team_tool_catalog_count", catalog_tool)
	var catalog_job: Dictionary = {}
	for item in catalog_tool.get("members", []):
		if typeof(item) == TYPE_DICTIONARY and String(item.get("name", "")) == "designer":
			catalog_job = item
			break
	_check(String(catalog_job.get("label", "")) == "主策划", "team_tool_catalog_job_label", catalog_job)
	_check(not catalog_job.has("allow"), "team_tool_catalog_compact", catalog_job)

	var orchestrator_tools := _tool_names(host, probe_session_id, ["orchestrator"])
	_check(orchestrator_tools.has("agent.team"), "producer_has_agent_team", orchestrator_tools)
	_check(orchestrator_tools.has("playtest.run"), "producer_has_playtest", orchestrator_tools)
	_check(not orchestrator_tools.has("workspace.apply_patch"), "producer_hides_direct_write", orchestrator_tools)

	for role in ROLE_MATRIX:
		var role_spec: Array = ROLE_MATRIX[role]
		_expect_tools(host, probe_session_id, String(role), role_spec[0], role_spec[1])

	var preview_tasks: Array = [
		{"role": "designer", "task": "拆玩法规则"},
		{"role": "level", "task": "搭白盒关卡"},
		{"role": "narrative", "task": "写开场对白"},
		{"role": "art", "task": "定视觉基调"},
	]
	var preview := _call_team(host, {"action": "spawn", "tasks": preview_tasks, "max_steps": 3, "timeout_ms": 20000})
	_check(int(preview.get("would_spawn", 0)) == 4, "team_tool_spawn_preview_count", preview)
	_check(bool(preview.get("read_only", false)), "team_tool_spawn_preview_read_only", preview)

	var endpoint := _cmdline_value("--g161-endpoint=")
	_check(not endpoint.is_empty(), "mock_endpoint", endpoint)
	var config: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"api_key": "g161-test-key",
		"model": "g161-mock",
		"max_steps": 2,
		"max_tokens": 256,
		"timeout_sec": 20.0,
	})
	_check(bool(config.get("configured", false)), "mock_llm_configured", config)

	var spawn_roles: Array = [
		"designer", "qa", "performance", "release", "localization",
		"combat", "numeric", "level", "narrative",
		"art", "concept", "model-3d", "environment", "ui",
		"animation", "vfx", "tech-art", "audio",
		"program-lead", "godot", "engine-dev", "server",
		"tools", "security",
	]
	var spawn_tasks: Array = []
	for role in spawn_roles:
		var tag := "G161_" + String(role).to_upper().replace("-", "_")
		spawn_tasks.append({"role": role, "task": tag + " 只读检查岗位边界"})
	var batch_count := 0
	for i in range(0, spawn_tasks.size(), 4):
		batch_count += 1
		var end_i: int = mini(i + 4, spawn_tasks.size())
		var batch: Array = spawn_tasks.slice(i, end_i)
		var batch_spawn: Dictionary = host.llm_team_spawn(probe_chat_id, probe_session_id, batch, 2, 20000)
		var batch_name := "spawn_batch_" + str(batch_count)
		_check(bool(batch_spawn.get("ok", false)), batch_name + "_ok", batch_spawn)
		_check(Array(batch_spawn.get("started", [])).size() == batch.size(), batch_name + "_started", batch_spawn)
		var wanted: Array = []
		for task in batch:
			wanted.append(String(task.get("role", "")) + "_report")
		var batch_seen := await _wait_reports(host, wanted)
		_check(batch_seen.size() == wanted.size(), batch_name + "_reports", batch_seen)

	var report_names: Array = []
	for role in spawn_roles:
		report_names.append(String(role) + "_report")
	var seen := await _wait_reports(host, report_names)
	_check(seen.size() == report_names.size(), "all_member_reports", seen)

	var child_roles: Array = []
	for child in host.llm_subagents(probe_chat_id):
		if typeof(child) != TYPE_DICTIONARY:
			continue
		var roles: Array = child.get("roles", [])
		if not roles.is_empty():
			child_roles.append(String(roles[0]))
	for role in spawn_roles:
		_check(child_roles.has(role), "child_role_" + role, child_roles)

	var all_tool_count: int = host.list_tools().size()
	var child_schema_scoped := true
	for child in host.llm_subagents(probe_chat_id):
		if typeof(child) != TYPE_DICTIONARY:
			continue
		var schema_count := int(child.get("tool_schema_count", 0))
		if schema_count <= 0 or schema_count >= all_tool_count:
			child_schema_scoped = false
			print("G161_SCHEMA_OUT_OF_SCOPE=", child.get("roles", []), ":", schema_count, "/", all_tool_count)
	_check(child_schema_scoped, "child_tool_schemas_scoped", all_tool_count)

	var team_report: Dictionary = host.llm_team_report(probe_chat_id)
	_check(bool(team_report.get("ok", false)), "team_report_ok", team_report)
	_check(int(team_report.get("member_count", 0)) == expected_members, "team_report_member_count", team_report)
	var report_text := String(team_report.get("report", ""))
	var report_contains_all := true
	for tag in report_names:
		if report_text.find(String(tag)) < 0:
			report_contains_all = false
	_check(report_contains_all, "team_report_contains_all", report_text.substr(0, 600))
	var report_tool := _call_team(host, {"action": "report"})
	_check(String(report_tool.get("report", "")).contains("团队汇总报告"), "team_tool_report", report_tool)

	# The persisted roster is what the inline detail falls back to after a restart.
	# It must keep the per-task recent_tools, not only the live child render.
	var persisted_roster: Dictionary = host.llm_team_roster(probe_chat_id)
	var persisted_designer := {}
	for item in persisted_roster.get("history", []):
		if typeof(item) == TYPE_DICTIONARY and String(item.get("role", "")) == "designer":
			persisted_designer = item
			break
	var persisted_tools: Array = persisted_designer.get("recent_tools", [])
	_check(not persisted_tools.is_empty(), "team_history_recent_tools", persisted_designer)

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
		var expected_titles := ["对话", "审批", "资源", "活动", "问题", "审阅"]
		var titles: Array = []
		for i in range(tabs.get_tab_count()):
			titles.append(tabs.get_tab_title(i))
		_check(titles == expected_titles, "workbench_tabs_chinese", titles)
	var roster_label := _find_control(EditorInterface.get_base_control(), "AgentsRoster") as Label
	_check(roster_label != null and roster_label.text.contains("游戏研发团队"), "workbench_roster_team", roster_label.text if roster_label != null else "")
	_check(roster_label != null and roster_label.text.contains("项目负责人"), "workbench_roster_lead_chinese", roster_label.text if roster_label != null else "")
	var roster_cards := _find_control(EditorInterface.get_base_control(), "AgentsRosterCards") as GridContainer
	_check(roster_cards != null and roster_cards.get_child_count() == 25, "workbench_roster_cards", str(roster_cards.get_child_count()) if roster_cards != null else "missing")
	var designer_card_ok := false
	var designer_detail := ""
	if roster_cards != null:
		for card in roster_cards.get_children():
			if String(card.get_meta("role", "")) != "designer":
				continue
			var title := card.get_node_or_null("CardBody/RoleName") as Label
			var subtitle := card.get_node_or_null("CardBody/RoleStatus") as Label
			designer_detail = (title.text if title != null else "?") + " / " + (subtitle.text if subtitle != null else "?")
			designer_card_ok = title != null and title.text == "主策划" and subtitle != null and subtitle.text.contains("完成")
			break
	_check(designer_card_ok, "workbench_designer_card", designer_detail)
	_check(roster_cards != null and not roster_cards.visible, "workbench_roster_collapsed",
			"visible" if roster_cards != null and roster_cards.visible else "missing")
	var active_rows := _find_control(EditorInterface.get_base_control(), "AgentsActive") as VBoxContainer
	_check(active_rows != null and active_rows.get_child_count() > 1, "workbench_agents_active",
			active_rows.get_child_count() if active_rows != null else "missing")
	var roster_toggle := _find_control(EditorInterface.get_base_control(), "AgentsRosterToggle") as Button
	_check(roster_toggle != null and roster_toggle.text.contains("岗位"), "workbench_roster_toggle",
			roster_toggle.text if roster_toggle != null else "missing")
	var team_activity := _find_control(EditorInterface.get_base_control(), "TeamActivity") as PanelContainer
	_check(team_activity != null, "chat_team_activity", "present" if team_activity != null else "missing")
	var team_summary := _find_control(EditorInterface.get_base_control(), "TeamActivitySummary") as Label
	_check(team_summary != null and team_summary.text.contains("完成"), "chat_team_activity_summary",
			team_summary.text if team_summary != null else "missing")
	var team_open := _find_control(EditorInterface.get_base_control(), "TeamActivityOpen") as Button
	_check(team_open != null, "chat_team_activity_open", "present" if team_open != null else "missing")
	if team_open != null:
		team_open.emit_signal("pressed")
		for i in range(5):
			await get_tree().process_frame
		var detail := _find_control(EditorInterface.get_base_control(), "TeamMemberDetail") as PanelContainer
		var detail_task := _find_control(EditorInterface.get_base_control(), "TeamMemberTask") as Label
		var detail_result := _find_control(EditorInterface.get_base_control(), "TeamMemberResult") as Label
		_check(detail != null and detail_task != null and detail_task.text.contains("G161_DESIGNER"),
				"chat_team_member_detail", detail_task.text if detail_task != null else "missing")
		_check(detail_result != null and detail_result.text.contains("designer_report"),
				"chat_team_member_result", detail_result.text if detail_result != null else "missing")
		var detail_tools := _find_control(EditorInterface.get_base_control(), "TeamMemberTools") as VBoxContainer
		var detail_tool_name := _find_control(EditorInterface.get_base_control(), "TeamMemberToolName") as Label
		_check(detail_tools != null and detail_tools.get_child_count() > 0,
				"chat_team_member_tools", detail_tools.get_child_count() if detail_tools != null else "missing")
		_check(detail_tool_name != null and detail_tool_name.text == "workspace.read",
				"chat_team_member_tool_name", detail_tool_name.text if detail_tool_name != null else "missing")
		var detail_close := _find_control(EditorInterface.get_base_control(), "TeamMemberClose") as Button
		_check(detail_close != null, "chat_team_member_close", "present" if detail_close != null else "missing")
		if detail_close != null:
			detail_close.emit_signal("pressed")
			for i in range(5):
				await get_tree().process_frame
			_check(_find_control(EditorInterface.get_base_control(), "TeamMemberDetail") == null,
					"chat_team_member_closed")
	var role_select := _find_control(EditorInterface.get_base_control(), "ChatRoleSelect") as OptionButton
	_check(role_select != null, "workbench_role_select_present")
	if role_select != null:
		_check(role_select.get_item_count() == int(policy.get("role_count", 0)), "workbench_role_count", {
			"items": role_select.get_item_count(),
			"role_count": policy.get("role_count", 0),
		})
		var raw_ids_exposed := false
		var chinese_labels_exposed := false
		for i in range(role_select.get_item_count()):
			var text := role_select.get_item_text(i)
			if text.contains("designer") or text.contains("narrative") or text.contains("orchestrator"):
				raw_ids_exposed = true
			if text.contains("主策划") or text.contains("项目负责人"):
				chinese_labels_exposed = true
		_check(not raw_ids_exposed, "workbench_role_ids_hidden", role_select.get_item_text(0))
		_check(chinese_labels_exposed, "workbench_role_labels_chinese")

	await _capture_if_requested()
	_finish(0)
