@tool
extends EditorPlugin

# G163 acceptance probe: Workbench work modes. The project starts on a game
# team policy. Switching to engine mode must swap the live preset, roster,
# roles and work prompt without touching .agent/team_policy.json.

var failures: Array = []
var probe_session_id := ""
var probe_chat_id := ""


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G163_PASS=", name)
	else:
		failures.append(name)
		print("G163_FAIL=", name, " ", JSON.stringify(detail))


func _cmdline_value(prefix: String) -> String:
	for arg in OS.get_cmdline_args():
		if arg.begins_with(prefix):
			return arg.substr(prefix.length())
	return ""


func _tool_names(host, roles: Array) -> Array:
	var names: Array = []
	for item in host.list_tools_for_roles(probe_session_id, roles):
		if typeof(item) == TYPE_DICTIONARY:
			names.append(String(item.get("name", "")))
	return names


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


func _finish(code: int) -> void:
	print("G163_FAILURES=", failures.size())
	print("G163_RESULT=", "PASS" if failures.is_empty() else "FAIL")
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

	var snapshot: Dictionary = host.get_snapshot()
	probe_session_id = String(snapshot.get("session_id", ""))
	probe_chat_id = String(host.llm_chats().get("active_id", ""))
	_check(not probe_session_id.is_empty(), "session_present", snapshot)
	_check(not probe_chat_id.is_empty(), "chat_present")

	# The project file names godot-game-team, so the initial mode is game and
	# the live policy must be the game preset.
	var initial: Dictionary = host.work_mode_state()
	_check(String(initial.get("mode", "")) == "game", "initial_mode_game", initial)
	_check(String(initial.get("label", "")) == "游戏开发", "initial_mode_label", initial)
	_check(String(initial.get("preset", "")) == "godot-game-team", "initial_mode_preset", initial)
	_check(String(initial.get("default_role", "")) == "orchestrator", "initial_default_role", initial)
	_check(bool(initial.get("policy_loaded", false)), "initial_policy_loaded", initial)
	_check(bool(initial.get("policy_valid", false)), "initial_policy_valid", initial)
	var game_prompt := String(host.work_mode_prompt())
	_check(game_prompt.contains("游戏开发"), "game_prompt_chinese", game_prompt)
	_check(game_prompt.contains("不要主动修改 Godot 引擎源码"), "game_prompt_direction", game_prompt)

	# Initial game team roster.
	var game_roster: Dictionary = host.llm_team_roster(probe_chat_id)
	_check(bool(game_roster.get("ok", false)), "game_roster_ok", game_roster)
	_check(String(game_roster.get("team_name", "")) == "游戏研发团队", "game_roster_team", game_roster)
	_check(int(game_roster.get("member_count", 0)) == Array(game_roster.get("members", [])).size() and int(game_roster.get("member_count", 0)) > 0, "game_roster_members", game_roster)
	_check(String(game_roster.get("lead", {}).get("label", "")) == "项目负责人", "game_roster_lead", game_roster)
	var game_designer_tools := _tool_names(host, ["designer"])
	_check(game_designer_tools.has("workspace.batch"), "game_designer_has_batch", game_designer_tools)
	_check(not game_designer_tools.has("engine.build"), "game_designer_hides_build", game_designer_tools)

	# Switch to engine mode. The preset must change in memory, the active chat
	# must be reset to the new default lead, and the project file stays game.
	var engine_mode: Dictionary = host.set_work_mode("engine")
	_check(bool(engine_mode.get("ok", false)), "engine_switch_ok", engine_mode)
	_check(String(engine_mode.get("mode", "")) == "engine", "engine_mode_value", engine_mode)
	_check(String(engine_mode.get("label", "")) == "引擎开发", "engine_mode_label", engine_mode)
	_check(String(engine_mode.get("preset", "")) == "godot-engine-team", "engine_mode_preset", engine_mode)
	# The engine preset's size is whatever its policy file says; assert the mode
	# switch reports the same number the live policy carries.
	var engine_policy: Dictionary = host.team_policy()
	_check(int(engine_mode.get("role_count", 0)) == Array(engine_policy.get("roles", [])).size() and int(engine_mode.get("role_count", 0)) > 0, "engine_role_count", {
		"mode": engine_mode.get("role_count", 0),
		"policy": Array(engine_policy.get("roles", [])).size(),
	})
	var engine_prompt := String(host.work_mode_prompt())
	_check(engine_prompt.contains("引擎开发"), "engine_prompt_chinese", engine_prompt)
	_check(engine_prompt.contains("补丁"), "engine_prompt_direction", engine_prompt)
	var engine_roster: Dictionary = host.llm_team_roster(probe_chat_id)
	_check(bool(engine_roster.get("ok", false)), "engine_roster_ok", engine_roster)
	_check(String(engine_roster.get("team_name", "")) == "引擎研发团队", "engine_roster_team", engine_roster)
	_check(int(engine_roster.get("member_count", 0)) == Array(engine_roster.get("members", [])).size() and int(engine_roster.get("member_count", 0)) > 0, "engine_roster_members", engine_roster)
	_check(String(engine_roster.get("lead", {}).get("label", "")) == "编排者", "engine_roster_lead", engine_roster)
	_check(String(host.chat_team_role(probe_chat_id)) == "orchestrator", "engine_chat_role_reset")
	var engine_core_tools := _tool_names(host, ["engine-core"])
	_check(engine_core_tools.has("workspace.apply_patch"), "engine_core_has_patch", engine_core_tools)
	_check(engine_core_tools.has("engine.build"), "engine_core_has_build", engine_core_tools)
	_check(not engine_core_tools.has("audio.mutate"), "engine_core_hides_audio", engine_core_tools)

	# Workbench reflects the live mode and the engine roster.
	for i in range(6):
		await get_tree().process_frame
	var badge := _find_control(EditorInterface.get_base_control(), "WorkModeBadge") as Label
	_check(badge != null, "workbench_mode_badge_present")
	_check(badge != null and badge.text == "引擎开发", "workbench_mode_badge_engine", badge.text if badge != null else "")
	var mode_select := _find_control(EditorInterface.get_base_control(), "WorkMode") as OptionButton
	_check(mode_select != null, "workbench_mode_select_present")
	if mode_select != null:
		_check(mode_select.item_count == 3, "workbench_mode_select_count", mode_select.item_count)
		var mode_texts: Array = []
		for i in range(mode_select.item_count):
			mode_texts.append(mode_select.get_item_text(i))
		_check(mode_texts[0].contains("游戏开发"), "workbench_mode_game_label", mode_texts)
		_check(mode_texts[1].contains("引擎开发"), "workbench_mode_engine_label", mode_texts)
		_check(mode_texts[2].contains("项目策略"), "workbench_mode_project_label", mode_texts)
		var raw_ids := "game" in mode_texts or "engine" in mode_texts or "project" in mode_texts
		_check(not raw_ids, "workbench_mode_ids_hidden", mode_texts)
	var roster_label := _find_control(EditorInterface.get_base_control(), "AgentsRoster") as Label
	_check(roster_label != null and roster_label.text.contains("引擎研发团队"), "workbench_roster_engine", roster_label.text if roster_label != null else "")
	_check(roster_label != null and roster_label.text.contains("编排者"), "workbench_roster_engine_lead", roster_label.text if roster_label != null else "")
	var status_label := _find_control(EditorInterface.get_base_control(), "AgentStatus") as Label
	_check(status_label != null and status_label.text.contains("引擎开发"), "workbench_status_engine", status_label.text if status_label != null else "")
	var agents_status := _find_control(EditorInterface.get_base_control(), "AgentsStatus") as Label
	_check(agents_status != null and agents_status.text.contains("编排者"), "workbench_team_standby_lead", agents_status.text if agents_status != null else "")
	var role_select := _find_control(EditorInterface.get_base_control(), "ChatRoleSelect") as OptionButton
	_check(role_select != null and role_select.item_count == int(engine_mode.get("role_count", -1)), "workbench_engine_role_count", role_select.item_count if role_select != null else -1)
	var shot_team := _cmdline_value("--g163-shot-team=")
	if not shot_team.is_empty():
		var team_entry := _find_control(EditorInterface.get_base_control(), "ChatTeamBadge") as Button
		_check(team_entry != null, "workbench_tabs_for_shot", team_entry)
		if team_entry != null:
			team_entry.emit_signal("pressed")
			for i in range(6):
				await get_tree().process_frame
			var team_image := EditorInterface.get_base_control().get_viewport().get_texture().get_image()
			var team_shot_error := team_image.save_png(shot_team)
			_check(team_shot_error == OK, "workbench_team_shot_saved", team_shot_error)

	# Project mode follows the project's game policy again.
	var project_mode: Dictionary = host.set_work_mode("project")
	_check(bool(project_mode.get("ok", false)), "project_switch_ok", project_mode)
	_check(String(project_mode.get("mode", "")) == "project", "project_mode_value", project_mode)
	_check(String(project_mode.get("label", "")) == "项目策略", "project_mode_label", project_mode)
	_check(String(project_mode.get("preset", "")) == "godot-game-team", "project_mode_preset", project_mode)
	var project_roster: Dictionary = host.llm_team_roster(probe_chat_id)
	_check(String(project_roster.get("team_name", "")) == "游戏研发团队", "project_roster_team", project_roster)
	for i in range(6):
		await get_tree().process_frame
	_check(badge != null and badge.text == "项目策略", "workbench_mode_badge_project", badge.text if badge != null else "")
	_check(status_label != null and status_label.text.contains("项目策略"), "workbench_status_project", status_label.text if status_label != null else "")

	# The settings dialog must actually apply the selected mode, not only show
	# it. Configure the mock first so the dialog has a valid endpoint/model,
	# then open settings, choose engine mode and confirm the dialog.
	var mock_endpoint := _cmdline_value("--g163-endpoint=")
	_check(not mock_endpoint.is_empty(), "mock_endpoint", mock_endpoint)
	var config: Dictionary = host.llm_configure({
		"endpoint": mock_endpoint,
		"api_key": "g163-test-key",
		"model": "g163-mock",
		"max_steps": 2,
		"max_tokens": 256,
		"timeout_sec": 20.0,
	})
	_check(bool(config.get("configured", false)), "mock_llm_configured", config)
	var settings_button := _find_control(EditorInterface.get_base_control(), "ChatSettings") as Button
	_check(settings_button != null, "workbench_settings_button")
	if settings_button != null:
		settings_button.emit_signal("pressed")
		for i in range(4):
			await get_tree().process_frame
		var dialog_mode := _find_control(EditorInterface.get_base_control(), "WorkMode") as OptionButton
		_check(dialog_mode != null, "workbench_dialog_mode_present", dialog_mode)
		if dialog_mode != null:
			dialog_mode.select(1)
			var shot_path := _cmdline_value("--g163-shot=")
			if not shot_path.is_empty():
				for i in range(3):
					await get_tree().process_frame
				var image := EditorInterface.get_base_control().get_viewport().get_texture().get_image()
				var shot_error := image.save_png(shot_path)
				_check(shot_error == OK, "workbench_shot_saved", shot_error)
			var settings_dialog := _find_node(EditorInterface.get_base_control(), "LLMSettings")
			_check(settings_dialog != null, "workbench_settings_dialog_present", settings_dialog)
			if settings_dialog != null:
				var ok_button := settings_dialog.call("get_ok_button") as Button
				_check(ok_button != null, "workbench_settings_ok", settings_dialog)
				ok_button.emit_signal("pressed")
				for i in range(4):
					await get_tree().process_frame
		var applied: Dictionary = host.work_mode_state()
		_check(String(applied.get("mode", "")) == "engine", "workbench_mode_save_applied", applied)

	# The settings dialog writes the persisted EditorSettings back, which may
	# point at the developer's real gateway. Re-apply the mock endpoint before
	# the parent request so this probe stays offline and deterministic.
	host.llm_configure({
		"endpoint": mock_endpoint,
		"api_key": "g163-test-key",
		"model": "g163-mock",
		"max_steps": 2,
		"max_tokens": 256,
		"timeout_sec": 20.0,
	})
	# The engine mode must reach the parent LLM system prompt, not only the
	# Workbench label. The Python driver inspects the captured mock request.
	host.set_work_mode("engine")
	host.llm_set_roles(probe_chat_id, ["orchestrator"])
	var asked: Dictionary = host.llm_ask("G163_PARENT 说明你会怎么优化引擎", probe_session_id)
	_check(bool(asked.get("ok", false)), "parent_ask_ok", asked)
	var polls := 0
	while polls < 200:
		await get_tree().create_timer(0.05).timeout
		var state: Dictionary = host.llm_state_chat(probe_chat_id)
		if not bool(state.get("busy", true)) and Array(state.get("trace", [])).size() > 0:
			break
		polls += 1
	_check(polls < 200, "parent_ask_finished", polls)

	_finish(0)
