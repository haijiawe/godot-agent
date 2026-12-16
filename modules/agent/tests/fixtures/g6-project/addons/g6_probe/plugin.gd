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


func _find_code_edit(root: Node, needle: String) -> CodeEdit:
	if root is CodeEdit and (root as CodeEdit).text.find(needle) >= 0:
		return root
	for child in root.get_children():
		var found := _find_code_edit(child, needle)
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
	var card_view_output := _find_control(base, "CardViewOutput") as Button
	_check(card_view_output != null and card_view_output.visible and card_view_output.text == "查看输出",
			"chat_card_view_output", card_view_output.text if card_view_output != null else "missing")

	# Second real turn: approve-free write in danger mode produces a file edit
	# card and the assistant footer must offer "查看改动" back to the editor.
	chat_input.text = "g6 write changes"
	chat_send.pressed.emit()
	var write_state: Dictionary = {}
	var write_approvals := 0
	var approved_call := ""
	for i in range(900):
		await get_tree().process_frame
		write_state = host.llm_state()
		var write_phase := String(write_state.get("phase", ""))
		if write_phase == "waiting_approval":
			var pending: Dictionary = write_state.get("pending_approval", {})
			var call_id := String(pending.get("call_id", ""))
			if not call_id.is_empty() and call_id != approved_call:
				var approval: Dictionary = host.llm_approve(true, "g6 probe approves write flow")
				if bool(approval.get("ok", false)):
					approved_call = call_id
					write_approvals += 1
		if write_phase == "done" or write_phase == "failed":
			break
	_check(write_approvals >= 2 and String(write_state.get("phase", "")) == "done" and
			int(write_state.get("tool_call_count", 0)) >= 3,
			"chat_write_done", write_state)
	for i in range(45):
		await get_tree().process_frame
	for i in range(35):
		await get_tree().process_frame
	_check(FileAccess.file_exists("res://g6_written.txt"), "chat_write_kept")
	for i in range(10):
		await get_tree().process_frame
	var write_text := chat_log.get_parsed_text() + "\n" + _descendant_text(chat_cards)
	_check(write_text.find("G6_WRITE_OK") >= 0, "chat_write_final_text", write_text.right(200))
	var card_view_changes := _find_control(chat_cards, "CardViewChanges") as Button
	_check(card_view_changes != null and card_view_changes.visible and
			card_view_changes.text == "查看改动",
			"chat_card_view_changes", card_view_changes.text if card_view_changes != null else "missing")
	if card_view_changes != null:
		var chat_status := _find_control(base, "ChatStatus") as Label
		if chat_status != null:
			chat_status.text = ""
		card_view_changes.pressed.emit()
		for i in range(12):
			await get_tree().process_frame
		var status_text := chat_status.text if chat_status != null else ""
		_check(tabs.current_tab == 0 and
				(status_text.find("定位") >= 0 or status_text.find("Located") >= 0 or
				 status_text.find("g6_written") >= 0),
				"chat_card_view_changes_opens",
				{"tab": tabs.current_tab, "status": status_text})

	# Third real turn: a script open in the ScriptEditor has unsaved user edits.
	# Agent read/write must use the editor buffer (not raw disk) and finish
	# without the "modified outside Godot" modal.
	var script_res := ResourceLoader.load("res://g6_scene.gd") as Script
	var script_tab_ready := false
	if script_res != null:
		EditorInterface.edit_script(script_res, 0, 0, true)
		for i in range(30):
			await get_tree().process_frame
	var code_edit := _find_code_edit(base, "G6_SCENE") if script_res != null else null
	var unsaved_edit_ready := false
	if code_edit != null:
		var last_line := code_edit.get_line_count() - 1
		code_edit.set_caret_line(last_line)
		code_edit.set_caret_column(code_edit.get_line(last_line).length())
		code_edit.insert_text("\nvar g6_unsaved := \"G6_UNSAVED_EDIT\"\n", last_line, code_edit.get_line(last_line).length())
		for i in range(8):
			await get_tree().process_frame
		script_tab_ready = code_edit.text.find("G6_UNSAVED_EDIT") >= 0
		unsaved_edit_ready = script_tab_ready
	else:
		script_tab_ready = false
	_check(unsaved_edit_ready, "script_dirty_tab_ready", {"script": script_res != null, "code_edit": code_edit != null})

	chat_input.text = "g6 script write"
	chat_send.pressed.emit()
	var script_state: Dictionary = {}
	var script_approvals := 0
	var script_approved_call := ""
	for i in range(900):
		await get_tree().process_frame
		script_state = host.llm_state()
		var script_phase := String(script_state.get("phase", ""))
		if script_phase == "waiting_approval":
			var pending: Dictionary = script_state.get("pending_approval", {})
			var call_id := String(pending.get("call_id", ""))
			if not call_id.is_empty() and call_id != script_approved_call:
				var approval: Dictionary = host.llm_approve(true, "g6 probe approves script write flow")
				if bool(approval.get("ok", false)):
					script_approved_call = call_id
					script_approvals += 1
		if script_phase == "done" or script_phase == "failed":
			break
	_check(script_approvals >= 1 and String(script_state.get("phase", "")) == "done",
			"script_agent_done", script_state)
	for i in range(20):
		await get_tree().process_frame
	var disk_script := FileAccess.get_file_as_string("res://g6_scene.gd")
	_check(disk_script.find("G6_UNSAVED_EDIT") >= 0 and disk_script.find("G6_SCRIPT_AGENT_OK") >= 0,
			"script_write_keeps_unsaved_and_agent_edit", disk_script)
	code_edit = _find_code_edit(base, "G6_SCENE")
	var buffer_script := code_edit.text if code_edit != null else ""
	_check(code_edit != null and buffer_script.find("G6_UNSAVED_EDIT") >= 0 and
			buffer_script.find("G6_SCRIPT_AGENT_OK") >= 0,
			"script_write_updates_editor_buffer", buffer_script)
	_check(code_edit != null and code_edit.has_selection(),
			"script_write_highlights_change",
			{"selection": code_edit.has_selection() if code_edit != null else false})
	# Trigger the same focus-in check that pops the dialog in real use.
	get_tree().root.propagate_notification(NOTIFICATION_APPLICATION_FOCUS_IN)
	for i in range(25):
		await get_tree().process_frame
	var popup_title := ""
	for window in get_tree().root.get_children():
		if window is AcceptDialog and (window as AcceptDialog).visible:
			var title := String((window as AcceptDialog).title)
			if title.find("modified outside") >= 0 or title.find("外部") >= 0:
				popup_title = title
				break
	_check(popup_title.is_empty(), "script_write_no_external_modal", popup_title)
	var script_shot := _cmdline_value("--g6-shot=")
	if not script_shot.is_empty():
		var shot_image := base.get_viewport().get_texture().get_image()
		var shot_error := shot_image.save_png(script_shot)
		_check(shot_error == OK, "script_write_shot_saved", shot_error)

	# Fourth real turn: the script is closed when the agent writes it. The write
	# must open it in the ScriptEditor and make that code visible, still without
	# the external-modification modal.
	var auto_closed_before := _find_code_edit(base, "G6_AUTO_CLOSED") == null
	_check(auto_closed_before, "script_auto_closed_before")
	chat_input.text = "g6 auto script"
	chat_send.pressed.emit()
	var auto_state: Dictionary = {}
	var auto_approvals := 0
	var auto_approved_call := ""
	for i in range(900):
		await get_tree().process_frame
		auto_state = host.llm_state()
		var auto_phase := String(auto_state.get("phase", ""))
		if auto_phase == "waiting_approval":
			var pending: Dictionary = auto_state.get("pending_approval", {})
			var call_id := String(pending.get("call_id", ""))
			if not call_id.is_empty() and call_id != auto_approved_call:
				var approval: Dictionary = host.llm_approve(true, "g6 probe approves auto script flow")
				if bool(approval.get("ok", false)):
					auto_approved_call = call_id
					auto_approvals += 1
		if auto_phase == "done" or auto_phase == "failed":
			break
	_check(auto_approvals >= 1 and String(auto_state.get("phase", "")) == "done",
			"script_auto_agent_done", auto_state)
	for i in range(20):
		await get_tree().process_frame
	var auto_disk_script := FileAccess.get_file_as_string("res://g6_auto.gd")
	_check(auto_disk_script.find("G6_AUTO_OPEN") >= 0,
			"script_auto_disk_written", auto_disk_script)
	var auto_code_edit := _find_code_edit(base, "G6_AUTO_OPEN")
	_check(auto_code_edit != null and auto_code_edit.is_visible_in_tree(),
			"script_auto_opened_in_editor",
			{"found": auto_code_edit != null,
			 "visible": auto_code_edit.is_visible_in_tree() if auto_code_edit != null else false})
	get_tree().root.propagate_notification(NOTIFICATION_APPLICATION_FOCUS_IN)
	for i in range(25):
		await get_tree().process_frame
	var auto_popup_title := ""
	for window in get_tree().root.get_children():
		if window is AcceptDialog and (window as AcceptDialog).visible:
			var title := String((window as AcceptDialog).title)
			if title.find("modified outside") >= 0 or title.find("外部") >= 0:
				auto_popup_title = title
				break
	_check(auto_popup_title.is_empty(), "script_auto_no_external_modal", auto_popup_title)

	# Direct script tools also route through the ScriptEditor.
	var direct_session := String(auto_state.get("session_id", ""))
	var format_args := {"paths": ["res://g6_format.gd"]}
	var format_conf: Dictionary = host.request_confirmation(direct_session, "script.format", format_args, false)
	var format_token := String(Dictionary(format_conf.get("data", {})).get("token", ""))
	var format_result: Dictionary = host.call_tool_ex(direct_session, "script.format", format_args,
			{"dry_run": false, "confirm_token": format_token, "chat_id": "g6_direct_script"})
	for i in range(12):
		await get_tree().process_frame
	var format_edit := _find_code_edit(base, "G6_FORMAT")
	var format_disk := FileAccess.get_file_as_string("res://g6_format.gd")
	_check(bool(format_result.get("ok", false)) and bool(format_result.get("data", {}).get("formatted", false)) and
			format_edit != null and format_edit.is_visible_in_tree() and
			format_edit.text.find("\"G6_FORMAT\"   ") < 0 and format_disk.find("\"G6_FORMAT\"   ") < 0,
			"script_format_uses_editor", format_result)

	var batch_write_text := "extends Node\n\nvar marker := \"G6_BATCH_WRITE\"\n"
	var batch_write_args := {
		"operations": [{
			"action": "write",
			"to": "res://g6_batch.gd",
			"data_base64": Marshalls.raw_to_base64(batch_write_text.to_utf8_buffer()),
			"overwrite": false,
			"create_dirs": false,
		}],
	}
	var bw_conf: Dictionary = host.request_confirmation(direct_session, "workspace.batch", batch_write_args, false)
	var bw_token := String(Dictionary(bw_conf.get("data", {})).get("token", ""))
	var batch_write_result: Dictionary = host.call_tool_ex(direct_session, "workspace.batch", batch_write_args,
			{"dry_run": false, "confirm_token": bw_token, "chat_id": "g6_direct_script"})
	for i in range(12):
		await get_tree().process_frame
	var batch_edit := _find_code_edit(base, "G6_BATCH_WRITE")
	_check(bool(batch_write_result.get("ok", false)) and FileAccess.file_exists("res://g6_batch.gd") and
			batch_edit != null and batch_edit.is_visible_in_tree(),
			"batch_script_write_uses_editor", batch_write_result)

	var batch_move_args := {
		"operations": [{
			"action": "move",
			"from": "res://g6_batch.gd",
			"to": "res://g6_batch_moved.gd",
		}],
	}
	var bm_conf: Dictionary = host.request_confirmation(direct_session, "workspace.batch", batch_move_args, false)
	var bm_token := String(Dictionary(bm_conf.get("data", {})).get("token", ""))
	var batch_move_result: Dictionary = host.call_tool_ex(direct_session, "workspace.batch", batch_move_args,
			{"dry_run": false, "confirm_token": bm_token, "chat_id": "g6_direct_script"})
	for i in range(12):
		await get_tree().process_frame
	var moved_edit := _find_code_edit(base, "G6_BATCH_WRITE")
	_check(bool(batch_move_result.get("ok", false)) and not FileAccess.file_exists("res://g6_batch.gd") and
			FileAccess.file_exists("res://g6_batch_moved.gd") and
			moved_edit != null and moved_edit.is_visible_in_tree(),
			"batch_script_move_uses_editor", batch_move_result)

	var mixed_patch := "--- a/g6_mixed.gd\n+++ b/g6_mixed.gd\n@@ -1,3 +1,3 @@\n extends Node\n \n-var marker := \"G6_MIXED_OLD\"\n+var marker := \"G6_MIXED_NEW\"\n--- a/g6_mixed.txt\n+++ b/g6_mixed.txt\n@@ -1 +1 @@\n-G6_TXT_OLD\n+G6_TXT_NEW\n"
	var mixed_args := {"patch": mixed_patch, "dry_run": false}
	var mx_conf: Dictionary = host.request_confirmation(direct_session, "workspace.apply_patch", mixed_args, false)
	var mx_token := String(Dictionary(mx_conf.get("data", {})).get("token", ""))
	var mixed_result: Dictionary = host.call_tool_ex(direct_session, "workspace.apply_patch", mixed_args,
			{"dry_run": false, "stage_writes": true, "confirm_token": mx_token, "chat_id": "g6_direct_script"})
	for i in range(12):
		await get_tree().process_frame
	var mixed_edit := _find_code_edit(base, "G6_MIXED_NEW")
	var mixed_disk := FileAccess.get_file_as_string("res://g6_mixed.gd")
	var mixed_txt_disk := FileAccess.get_file_as_string("res://g6_mixed.txt")
	var mixed_data: Dictionary = mixed_result.get("data", {})
	_check(bool(mixed_result.get("ok", false)) and mixed_edit != null and mixed_edit.is_visible_in_tree() and
			mixed_disk.find("G6_MIXED_NEW") >= 0 and mixed_txt_disk.find("G6_TXT_OLD") >= 0 and
			bool(mixed_data.get("staged", false)) and Array(mixed_data.get("direct_files", [])).has("res://g6_mixed.gd"),
			"mixed_patch_script_direct_txt_staged", mixed_result)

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
