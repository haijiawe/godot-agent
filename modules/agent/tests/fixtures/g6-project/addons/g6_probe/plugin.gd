@tool
extends EditorPlugin

var failures: Array = []


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G6_PASS=", name)
	else:
		failures.append(name)
		print("G6_FAIL=", name, " ", JSON.stringify(detail))


func _descendant_text(node: Node) -> String:
	var text := ""
	for child in node.get_children():
		if child is Label:
			text += (child as Label).text + "\n"
		text += _descendant_text(child)
	return text


func _find_control(root: Node, name: String) -> Control:
	if root is Control and String(root.name) == name:
		return root
	for child in root.get_children():
		var found := _find_control(child, name)
		if found != null:
			return found
	return null


func _cmdline_value(prefix: String) -> String:
	for arg in OS.get_cmdline_args():
		if arg.begins_with(prefix):
			return arg.substr(prefix.length())
	return ""


func _finish(code: int) -> void:
	print("G6_FAILURES=", failures.size())
	print("G6_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(code)


func _enter_tree() -> void:
	call_deferred("_run")


func _run() -> void:
	var fs = EditorInterface.get_resource_filesystem()
	var waited := 0
	while fs != null and fs.is_scanning() and waited < 600:
		await get_tree().process_frame
		waited += 1
	for i in range(20):
		await get_tree().process_frame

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
	_check(names == ["Chat", "Agents", "Approvals", "Resources", "Tasks", "Activity", "Problems", "Diff"], "tabs_eight", names)
	_check(not tabs.are_tabs_visible(), "tabs_hidden", tabs.are_tabs_visible())

	var chat_input := _find_control(base, "ChatInput") as TextEdit
	var chat_send := _find_control(base, "ChatSend") as Button
	var chat_log := _find_control(base, "ChatLog") as RichTextLabel
	var chat_cards := _find_control(base, "ChatCards") as VBoxContainer
	var session_title := _find_control(base, "ChatSessionTitle") as Label
	var history_button := _find_control(base, "ChatHistoryButton") as Button
	var history_drawer := _find_control(base, "ChatHistoryDrawer") as Control
	var history_overlay := _find_control(base, "ChatHistoryOverlay") as Control
	var history_close := _find_control(base, "ChatHistoryClose") as Button
	var workbench := _find_control(base, "WorkbenchSurface") as Control
	var workbench_back := _find_control(base, "WorkbenchBack") as Button
	var head_more := _find_control(base, "AgentHeaderMore") as MenuButton
	_check(chat_input != null and chat_send != null and chat_log != null, "chat_controls")
	_check(chat_cards != null and session_title != null, "chat_shell")
	_check(history_button != null and history_drawer != null and history_overlay != null and history_close != null, "history_controls")
	_check(workbench != null and workbench_back != null and head_more != null, "workbench_controls")
	if chat_input == null or chat_send == null or chat_log == null or chat_cards == null:
		_finish(4)
		return

	_check(String(session_title.text).strip_edges() != "", "session_title_real", session_title.text)

	var endpoint := _cmdline_value("--g6-endpoint=")
	var configured: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"model": "g6-mock",
		"api_key": "test-key",
		"max_steps": 4,
	})
	_check(bool(configured.get("configured", false)), "llm_configured", configured)

	# Real composer path: type into ChatInput and press ChatSend. The mock delays
	# each SSE chunk so the probe can prove frames keep running while streaming.
	chat_input.text = "g6 workbench chat"
	chat_send.pressed.emit()
	var saw_streaming := false
	var live_text_seen := false
	var frames_while_streaming := 0
	var state: Dictionary = {}
	for i in range(600):
		await get_tree().process_frame
		state = host.llm_state()
		var phase := String(state.get("phase", ""))
		if phase == "streaming":
			saw_streaming = true
			frames_while_streaming += 1
			if chat_log.get_parsed_text().find("G6 streaming") >= 0 or _descendant_text(chat_cards).find("G6 streaming") >= 0:
				live_text_seen = true
		if phase == "done" or phase == "failed":
			break
	_check(saw_streaming, "chat_streamed")
	_check(frames_while_streaming >= 5, "chat_frames_not_blocked", frames_while_streaming)
	_check(live_text_seen, "chat_live_text", chat_log.get_parsed_text())
	_check(String(state.get("phase", "")) == "done", "chat_done", state)
	_check(int(state.get("tool_call_count", 0)) == 1, "chat_one_tool", state)

	for i in range(45):
		await get_tree().process_frame
	var chat_text := chat_log.get_parsed_text()
	var card_text := _descendant_text(chat_cards)
	_check(chat_text.find("G6_CHAT_OK") >= 0 or card_text.find("G6_CHAT_OK") >= 0, "chat_final_text", chat_text)
	_check(chat_text.find("workspace_read") >= 0 or card_text.find("workspace_read") >= 0 or card_text.find("读取文件") >= 0, "chat_tool_row", card_text)

	# History is a drawer, not a permanent left rail.
	history_button.pressed.emit()
	for i in range(5):
		await get_tree().process_frame
	_check(history_overlay.visible and history_drawer.visible, "history_drawer_open", history_drawer.visible)
	history_close.pressed.emit()
	for i in range(5):
		await get_tree().process_frame
	_check(not history_overlay.visible, "history_drawer_closed", history_overlay.visible)

	# Workbench is a context surface over chat; opening it hides the tab pages.
	head_more.get_popup().id_pressed.emit(9)
	for i in range(5):
		await get_tree().process_frame
	_check(workbench.visible, "workbench_open", workbench.visible)
	var badge := _find_control(workbench, "WorkbenchHeadBadge") as Label
	_check(badge != null and String(badge.text).strip_edges() != "", "workbench_badge", badge.text if badge != null else "missing")
	var history_visible_while_workbench := history_overlay.visible
	_check(not history_visible_while_workbench, "workbench_clean_surface", history_visible_while_workbench)
	workbench_back.pressed.emit()
	for i in range(5):
		await get_tree().process_frame
	_check(not workbench.visible and tabs.visible, "workbench_closed", {"workbench": workbench.visible, "tabs": tabs.visible})

	_finish(0 if failures.is_empty() else 1)
