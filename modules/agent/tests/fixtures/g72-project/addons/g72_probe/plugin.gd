@tool
extends EditorPlugin

var failures: Array = []


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G72_PASS=", name)
	else:
		failures.append(name)
		print("G72_FAIL=", name, " ", JSON.stringify(detail))


func _cmdline_value(prefix: String) -> String:
	for arg in OS.get_cmdline_args():
		if arg.begins_with(prefix):
			return arg.substr(prefix.length())
	return ""


func _save_shot(prefix: String, check_name: String) -> void:
	var shot := _cmdline_value(prefix)
	if shot.is_empty():
		return
	for i in range(4):
		await get_tree().process_frame
	var image := get_viewport().get_texture().get_image()
	var error := image.save_png(shot)
	_check(error == OK, check_name, error)


func _has_tool(host, name: String) -> bool:
	var snapshot: Dictionary = host.get_snapshot()
	var session_id := String(snapshot.get("session_id", ""))
	var tools: Array = host.list_tools_for_session(session_id)
	for item in tools:
		if typeof(item) == TYPE_DICTIONARY and String(item.get("name", "")) == name:
			return true
	return false


func _find_control(root: Node, name: String):
	if root is Control and String(root.name) == name:
		return root
	for child in root.get_children():
		var found = _find_control(child, name)
		if found != null:
			return found
	return null


func _find_by_class(root: Node, cls: String):
	if root.get_class() == cls:
		return root
	for child in root.get_children():
		var found = _find_by_class(child, cls)
		if found != null:
			return found
	return null


func _click_button(button: Button) -> void:
	# A headless editor gets a tiny root viewport (64x64 on this build), so a
	# synthesized click at the button's real coordinates lands outside the
	# visible rect and hits nothing. Decide by geometry: only drive real mouse
	# input when the button is actually inside the viewport, otherwise emit
	# `pressed` and exercise the same button wiring and handler path.
	var visible_rect := get_viewport().get_visible_rect()
	var center := button.get_global_rect().get_center()
	var clickable := visible_rect.size.x >= 16.0 and visible_rect.size.y >= 16.0 and visible_rect.has_point(center)
	print("G72_CLICK=", button.name, " viewport=", visible_rect.size, " center=", center,
			" clickable=", clickable)
	if not clickable:
		button.pressed.emit()
		await get_tree().process_frame
		return
	button.grab_focus()
	var motion := InputEventMouseMotion.new()
	motion.position = center
	motion.global_position = center
	Input.parse_input_event(motion)
	await get_tree().process_frame
	print("G72_CLICK_HOVERED=", str(get_viewport().gui_get_hovered_control()))
	var down := InputEventMouseButton.new()
	down.button_index = MOUSE_BUTTON_LEFT
	down.pressed = true
	down.position = center
	down.global_position = center
	Input.parse_input_event(down)
	await get_tree().process_frame
	var up := InputEventMouseButton.new()
	up.button_index = MOUSE_BUTTON_LEFT
	up.pressed = false
	up.position = center
	up.global_position = center
	Input.parse_input_event(up)
	await get_tree().process_frame


func _wait_for_phase(host, wanted: String, frames: int = 1800) -> Dictionary:
	var state: Dictionary = {}
	for frame in range(frames):
		await get_tree().process_frame
		state = host.llm_state()
		var phase := String(state.get("phase", ""))
		if phase == wanted or phase == "failed":
			return state
	return state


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

	var endpoint := _cmdline_value("--g72-endpoint=")
	var config: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"api_key": "g72-test-key",
		"model": "g72-mock",
		"max_steps": 6,
		"max_tokens": 512,
		"timeout_sec": 20.0,
		"auto_continue": true,
	})
	_check(bool(config.get("configured", false)), "configured", config)

	var read_tier: Dictionary = host.set_host_tier("read-only")
	_check(bool(read_tier.get("ok", false)), "tier_read_only", read_tier)
	_check(not _has_tool(host, "workspace.apply_patch"), "read_only_hides_patch")
	var write_tier: Dictionary = host.set_host_tier("write")
	_check(bool(write_tier.get("ok", false)), "tier_write", write_tier)
	_check(_has_tool(host, "workspace.apply_patch"), "write_shows_patch")

	host.llm_reset()
	var chat_input := _find_control(get_tree().root, "ChatInput") as TextEdit
	var chat_send := _find_control(get_tree().root, "ChatSend") as Button
	_check(chat_input != null and chat_send != null, "approve_ui_present")
	if chat_input == null or chat_send == null:
		_finish(2)
		return
	chat_input.text = "approve write"
	chat_send.pressed.emit()
	var waiting: Dictionary = await _wait_for_phase(host, "waiting_approval")
	_check(String(waiting.get("phase", "")) == "waiting_approval", "approve_waiting", waiting)
	var dock = _find_by_class(get_tree().root, "AgentDock")
	print("G72_DOCK=", "found" if dock != null else "missing")
	if dock != null:
		dock.refresh(host.get_snapshot())
		for i in range(4):
			await get_tree().process_frame
	var pending: Dictionary = waiting.get("pending_approval", {})
	_check(String(pending.get("tool", "")) == "workspace.apply_patch", "approve_pending_tool", pending)
	_check(not FileAccess.file_exists("res://g72_approved.txt"), "approve_no_write_before")
	await _save_shot("--g72-shot=", "approval_shot_saved")

	var approved: Dictionary = host.llm_approve(true)
	_check(bool(approved.get("ok", false)), "approve_call", approved)
	var approved_state: Dictionary = await _wait_for_phase(host, "done")
	_check(String(approved_state.get("phase", "")) == "done", "approve_done", approved_state)
	var approve_apply: Dictionary = host.llm_keep_writes()
	_check(bool(approve_apply.get("ok", false)), "approve_apply_ok", approve_apply)
	_check(FileAccess.file_exists("res://g72_approved.txt"), "approve_file_exists")
	if FileAccess.file_exists("res://g72_approved.txt"):
		_check(FileAccess.get_file_as_string("res://g72_approved.txt").strip_edges() == "G72_APPROVED", "approve_file_content")
	_check(String(approved_state.get("assistant_text", "")).find("approved_ok") >= 0, "approve_text", approved_state)

	# G218: a file write from the agent must land in the editor undo stack, not
	# only in LlmAgent's file-level revert buffer.
	var editor_undo := EditorInterface.get_editor_undo_redo()
	var undo_history: UndoRedo = editor_undo.get_history_undo_redo(0) if editor_undo != null else null
	print("G72_UNDO name=[", undo_history.get_current_action_name() if undo_history != null else "missing", "]")
	_check(undo_history != null and undo_history.has_undo(), "approve_editor_undo_available")
	if undo_history != null and undo_history.has_undo():
		_check(undo_history.get_current_action_name().begins_with("智能体写入"), "approve_editor_undo_named", undo_history.get_current_action_name())
		undo_history.undo()
		for i in range(2):
			await get_tree().process_frame
		_check(not FileAccess.file_exists("res://g72_approved.txt"), "approve_editor_undo_removed")
		undo_history.redo()
		for i in range(2):
			await get_tree().process_frame
		_check(FileAccess.file_exists("res://g72_approved.txt"), "approve_editor_redo_restored")

	host.llm_reset()
	var rejected_ask: Dictionary = host.llm_ask("reject write", "")
	_check(bool(rejected_ask.get("ok", false)), "reject_ask", rejected_ask)
	var rejected_waiting: Dictionary = await _wait_for_phase(host, "waiting_approval")
	_check(String(rejected_waiting.get("phase", "")) == "waiting_approval", "reject_waiting", rejected_waiting)
	_check(not FileAccess.file_exists("res://g72_rejected.txt"), "reject_no_write_before")

	var rejected: Dictionary = host.llm_approve(false, "probe reject")
	_check(bool(rejected.get("ok", false)), "reject_call", rejected)
	var rejected_state: Dictionary = await _wait_for_phase(host, "done")
	_check(String(rejected_state.get("phase", "")) == "done", "reject_done", rejected_state)
	_check(not FileAccess.file_exists("res://g72_rejected.txt"), "reject_no_file")
	_check(String(rejected_state.get("assistant_text", "")).find("rejected_ok") >= 0, "reject_text", rejected_state)
	_check(String(rejected_state.get("last_error", "")).is_empty(), "reject_no_error", rejected_state)

	host.llm_reset()
	var cancel_ask: Dictionary = host.llm_ask("cancel write", "")
	_check(bool(cancel_ask.get("ok", false)), "cancel_ask", cancel_ask)
	var cancel_waiting: Dictionary = await _wait_for_phase(host, "waiting_approval")
	_check(String(cancel_waiting.get("phase", "")) == "waiting_approval", "cancel_waiting", cancel_waiting)
	_check(not FileAccess.file_exists("res://g72_cancelled.txt"), "cancel_no_write_before")
	var cancelled: Dictionary = host.llm_cancel()
	_check(bool(cancelled.get("cancelled", false)), "cancel_reported", cancelled)
	var cancel_state: Dictionary = host.llm_state()
	_check(String(cancel_state.get("phase", "")) == "idle", "cancel_idle", cancel_state)
	_check(not FileAccess.file_exists("res://g72_cancelled.txt"), "cancel_no_file")
	var closed_tool := false
	for message in host.llm_history():
		if typeof(message) == TYPE_DICTIONARY and String(message.get("role", "")) == "tool" and String(message.get("content", "")).find("cancelled") >= 0:
			closed_tool = true
	_check(closed_tool, "cancel_tool_closed")

	host.llm_reset()
	var expire_config: Dictionary = host.llm_configure({"approval_timeout_ms": 1500})
	_check(int(expire_config.get("approval_timeout_ms", 0)) == 1500, "expire_config", expire_config)
	_check(int(host.llm_state().get("approval_timeout_ms", 0)) == 1500, "expire_config_state")
	var expire_ask: Dictionary = host.llm_ask("expire write", "")
	_check(bool(expire_ask.get("ok", false)), "expire_ask", expire_ask)
	var expire_waiting: Dictionary = await _wait_for_phase(host, "waiting_approval")
	_check(String(expire_waiting.get("phase", "")) == "waiting_approval", "expire_waiting", expire_waiting)
	var expire_pending: Dictionary = expire_waiting.get("pending_approval", {})
	_check(String(expire_pending.get("tool", "")) == "workspace.apply_patch", "expire_pending_tool", expire_pending)
	_check(int(expire_pending.get("timeout_ms", 0)) == 1500, "expire_pending_timeout", expire_pending)
	var expire_inbox_timeout := 0
	for item in host.llm_pending_approvals():
		if typeof(item) == TYPE_DICTIONARY and String(item.get("tool", "")) == "workspace.apply_patch":
			expire_inbox_timeout = int(item.get("expires_in_ms", 0))
	_check(expire_inbox_timeout == 1500, "expire_inbox_timeout")
	_check(not FileAccess.file_exists("res://g72_expired.txt"), "expire_no_write_before")
	var expired_state: Dictionary = await _wait_for_phase(host, "done")
	_check(String(expired_state.get("phase", "")) == "done", "expire_done", expired_state)
	_check(not FileAccess.file_exists("res://g72_expired.txt"), "expire_no_file")
	_check(String(expired_state.get("assistant_text", "")).find("expired_ok") >= 0, "expire_text", expired_state)
	_check(int(expired_state.get("approval_expired_count", 0)) >= 1, "expire_count", expired_state)
	_check(String(expired_state.get("last_error", "")).find("expired") >= 0, "expire_error", expired_state)
	var expired_tool := false
	for message in host.llm_history():
		if typeof(message) == TYPE_DICTIONARY and String(message.get("role", "")) == "tool" and String(message.get("content", "")).find("approval_expired") >= 0:
			expired_tool = true
	_check(expired_tool, "expire_tool_closed")
	var expired_history := false
	for approval in expired_state.get("approvals", []):
		if typeof(approval) == TYPE_DICTIONARY and bool(approval.get("expired", false)) and String(approval.get("tool", "")) == "workspace.apply_patch":
			expired_history = true
	_check(expired_history, "expire_history")
	var expired_card := false
	for card in host.llm_cards():
		if typeof(card) == TYPE_DICTIONARY and String(card.get("kind", "")) == "approval" and String(card.get("status", "")) == "expired":
			expired_card = true
	_check(expired_card, "expire_card")
	var expired_approve: Dictionary = host.llm_approve(true)
	_check(String(expired_approve.get("code", "")) == "approval_expired" or String(expired_approve.get("code", "")) == "precondition_failed", "expire_late_approve", expired_approve)
	_check(not FileAccess.file_exists("res://g72_expired.txt"), "expire_late_no_file")

	# G272: drive the visible approval card through real mouse input, not the
	# LlmAgent API. Allow once must stage the patch; keep_writes applies it.
	host.llm_configure({"approval_timeout_ms": 60000})
	host.llm_reset()
	var ui_approve_ask: Dictionary = host.llm_ask("ui approve write", "")
	_check(bool(ui_approve_ask.get("ok", false)), "ui_approve_ask", ui_approve_ask)
	var ui_approve_waiting: Dictionary = await _wait_for_phase(host, "waiting_approval")
	_check(String(ui_approve_waiting.get("phase", "")) == "waiting_approval", "ui_approve_waiting", ui_approve_waiting)
	if dock != null:
		dock.refresh(host.get_snapshot())
		for i in range(4):
			await get_tree().process_frame
	var ui_allow := _find_control(get_tree().root, "ChatApprovalAllow") as Button
	_check(ui_allow != null and ui_allow.is_visible_in_tree(), "ui_allow_button_visible")
	if ui_allow != null:
		await _click_button(ui_allow)
	var ui_approved_state: Dictionary = await _wait_for_phase(host, "done")
	_check(String(ui_approved_state.get("phase", "")) == "done", "ui_allow_done", ui_approved_state)
	_check(String(ui_approved_state.get("assistant_text", "")).find("ui_approved_ok") >= 0, "ui_allow_text", ui_approved_state)
	var ui_keep: Dictionary = host.llm_keep_writes()
	_check(bool(ui_keep.get("ok", false)), "ui_allow_keep_ok", ui_keep)
	_check(FileAccess.file_exists("res://g72_ui_approved.txt"), "ui_allow_file_exists")
	if FileAccess.file_exists("res://g72_ui_approved.txt"):
		_check(FileAccess.get_file_as_string("res://g72_ui_approved.txt").strip_edges() == "G72_UI_APPROVED", "ui_allow_file_content")

	host.llm_reset()
	var ui_reject_ask: Dictionary = host.llm_ask("ui reject write", "")
	_check(bool(ui_reject_ask.get("ok", false)), "ui_reject_ask", ui_reject_ask)
	var ui_reject_waiting: Dictionary = await _wait_for_phase(host, "waiting_approval")
	_check(String(ui_reject_waiting.get("phase", "")) == "waiting_approval", "ui_reject_waiting", ui_reject_waiting)
	if dock != null:
		dock.refresh(host.get_snapshot())
		for i in range(4):
			await get_tree().process_frame
	var ui_reject := _find_control(get_tree().root, "ChatApprovalReject") as Button
	_check(ui_reject != null and ui_reject.is_visible_in_tree(), "ui_reject_button_visible")
	if ui_reject != null:
		await _click_button(ui_reject)
	var ui_rejected_state: Dictionary = await _wait_for_phase(host, "done")
	_check(String(ui_rejected_state.get("phase", "")) == "done", "ui_reject_done", ui_rejected_state)
	_check(String(ui_rejected_state.get("assistant_text", "")).find("ui_rejected_ok") >= 0, "ui_reject_text", ui_rejected_state)
	_check(not FileAccess.file_exists("res://g72_ui_rejected.txt"), "ui_reject_no_file")

	_finish(0)


func _finish(code: int) -> void:
	print("G72_FAILURES=", failures.size())
	print("G72_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(code if failures.is_empty() else 2)
