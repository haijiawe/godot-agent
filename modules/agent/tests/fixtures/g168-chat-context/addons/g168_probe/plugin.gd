@tool
extends EditorPlugin

var failures: Array = []
var base: Control


func _cmdline_value(prefix: String) -> String:
	for arg in OS.get_cmdline_args():
		if arg.begins_with(prefix):
			return arg.substr(prefix.length())
	return ""


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G168_PASS=", name)
	else:
		failures.append(name)
		print("G168_FAIL=", name, " ", JSON.stringify(detail))


func _finish(code: int) -> void:
	print("G168_FAILURES=", failures.size())
	print("G168_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(code)


func _save_shot(path: String, name: String, window: Window = null) -> void:
	if path.is_empty():
		return
	# Headless has no framebuffer, so get_image() is empty and save_png fails for
	# reasons that say nothing about the UI. Report it as a skip, never as a pass.
	if DisplayServer.get_name() == "headless":
		print("G168_SKIP=", name, " headless has no framebuffer")
		return
	var image: Image
	if window != null:
		image = window.get_texture().get_image()
	else:
		image = base.get_viewport().get_texture().get_image()
	_check(image != null and image.save_png(path) == OK, name, path)


func _enter_tree() -> void:
	call_deferred("_run")


func _run() -> void:
	var fs := EditorInterface.get_resource_filesystem()
	var waited := 0
	while fs != null and fs.is_scanning() and waited < 600:
		await get_tree().process_frame
		waited += 1
	for i in range(20):
		await get_tree().process_frame

	base = EditorInterface.get_base_control()
	var host = Engine.get_singleton("AgentHost")
	_check(host != null, "host_present")
	if host == null:
		_finish(2)
		return

	var endpoint := _cmdline_value("--g168-endpoint=")
	var configured: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"model": "g168-mock",
		"api_key": "test-key",
		"max_steps": 4,
	})
	_check(bool(configured.get("configured", false)), "llm_configured", configured)

	var chat_page: Control = null
	for i in range(600):
		chat_page = base.find_child("Chat", true, false) as Control
		if chat_page != null:
			break
		await get_tree().process_frame
	_check(chat_page != null, "tabs_present")
	if chat_page == null:
		_finish(3)
		return
	var chain := ""
	var chain_node: Node = chat_page
	while chain_node != null:
		if chain_node is Control:
			chain += "%s(%s)=%s " % [chain_node.name, chain_node.get_class(), (chain_node as Control).size]
		chain_node = chain_node.get_parent()
	print("G168_CHAIN=", chain)

	var chat_input := base.find_child("ChatInput", true, false) as TextEdit
	var chat_send := base.find_child("ChatSend", true, false) as Button
	_check(chat_input != null and chat_send != null, "chat_controls")
	if chat_input == null or chat_send == null:
		_finish(4)
		return

	chat_input.text = "帮我看一下玩家移动脚本，哪里会导致卡顿？"
	chat_send.emit_signal("pressed")

	for i in range(1200):
		await get_tree().process_frame
		var state: Dictionary = host.llm_state()
		var phase := String(state.get("phase", ""))
		if host.llm_history().size() >= 2 and (phase == "idle" or phase == "done" or phase == "completed"):
			break
	# AgentDock refreshes on its own tick; give the context bar a few refresh
	# intervals after the assistant message is committed (the reply lands in
	# history after the run flips to idle, so one tick is not necessarily enough).
	for i in range(300):
		await get_tree().process_frame

	var history: Array = host.llm_history()
	for message in history:
		if message is Dictionary:
			print("G168_MESSAGE role=", String(message.get("role", "")), " len=", String(message.get("content", "")).length())
	_check(history.size() >= 2, "chat_history_recorded", history.size())
	var context_label := base.find_child("WorkbenchContextText", true, false) as Label
	_check(context_label != null, "context_bar_present")
	var context_text := context_label.text if context_label != null else ""
	_check(context_text.find("用户：") >= 0 and context_text.find("智能体：") >= 0, "context_bar_has_exchange", context_text)
	if context_label != null:
		var context_bar_node := base.find_child("WorkbenchContextBar", true, false) as Control
		print("G168_CONTEXTBOX size=", context_label.size, " lines=", context_label.get_line_count(),
				" visible_lines=", context_label.get_visible_line_count(),
				" bar=", context_bar_node.size if context_bar_node != null else "missing",
				" text=", context_text.replace("\n", "|"))

	var team_badge := base.find_child("ChatTeamBadge", true, false) as Button
	_check(team_badge != null, "team_badge_present")
	if team_badge != null:
		team_badge.pressed.emit()
	for i in range(10):
		await get_tree().process_frame
	var context_bar := base.find_child("WorkbenchContextBar", true, false) as Control
	var context_label_after := base.find_child("WorkbenchContextText", true, false) as Label
	print("G168_CONTEXTLAYOUT bar=", context_bar.size if context_bar != null else "missing",
			" label=", context_label_after.size if context_label_after != null else "missing",
			" lines=", context_label_after.get_visible_line_count() if context_label_after != null else -1)
	_check(context_bar != null and context_bar.visible, "context_bar_visible_on_team", context_bar != null)
	_check(context_bar != null and context_bar.size.x > 300.0, "context_bar_full_width",
			context_bar.size if context_bar != null else "missing")
	_check(context_label_after != null and context_label_after.get_visible_line_count() >= 2,
			"context_bar_multi_line", context_label_after.get_visible_line_count() if context_label_after != null else -1)
	_check(context_text.find("帮我看一下玩家移动脚本") >= 0, "context_bar_keeps_user_goal", context_text)
	_check(context_text.find("玩家控制器") >= 0, "context_bar_keeps_assistant_conclusion", context_text)

	_save_shot(_cmdline_value("--g168-shot-team="), "shot_team_saved")

	var float_button := base.find_child("WorkbenchFloat", true, false) as Button
	_check(float_button == null, "float_button_removed")
	var sidecar := base.find_child("WorkbenchSidecar", true, false) as Control
	_check(sidecar == null, "sidecar_removed")
	var dock_page := base.find_child("Chat", true, false) as Control
	_check(dock_page != null and dock_page.get_window() == base.get_window(), "dock_same_window")
	if dock_page != null:
		var editor_center := base.get_global_rect().get_center().x
		var dock_center := dock_page.get_global_rect().get_center().x
		_check(dock_center > editor_center, "dock_on_right_side",
				{"dock_center": dock_center, "editor_center": editor_center})
		print("G180_DOCK size=", dock_page.size, " center=", dock_center, " editor_center=", editor_center)

	print("G168_MESSAGES=", history.size())
	print("G168_CONTEXT=", context_text)
	_finish(0)
