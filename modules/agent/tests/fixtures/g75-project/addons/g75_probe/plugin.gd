@tool
extends EditorPlugin

var failures: Array = []


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G75_PASS=", name)
	else:
		failures.append(name)
		print("G75_FAIL=", name, " ", JSON.stringify(detail))


func _cmdline_value(prefix: String) -> String:
	for arg in OS.get_cmdline_args():
		if arg.begins_with(prefix):
			return arg.substr(prefix.length())
	return ""


func _has_tool(host: Object, tool_name: String) -> bool:
	for item in host.list_tools():
		if typeof(item) == TYPE_DICTIONARY and String(item.get("name", "")) == tool_name:
			return true
	return false


func _wait_phase(host: Object, wanted: String, limit: int = 1200) -> Dictionary:
	var state: Dictionary = {}
	for i in range(limit):
		await get_tree().process_frame
		state = host.llm_state()
		if String(state.get("phase", "")) == wanted:
			return state
	return state


func _card_of_kind(cards: Array, kind: String, status: String = "") -> Dictionary:
	for card in cards:
		if typeof(card) != TYPE_DICTIONARY:
			continue
		if String(card.get("kind", "")) != kind:
			continue
		if not status.is_empty() and String(card.get("status", "")) != status:
			continue
		return card
	return {}


func _card_of_tool(cards: Array, tool_name: String) -> Dictionary:
	for card in cards:
		if typeof(card) == TYPE_DICTIONARY and String(card.get("kind", "")) == "tool" and String(card.get("tool", "")) == tool_name:
			return card
	return {}


func _wait_card_kind(chat_cards: Control, kind: String, status: String, limit: int = 180) -> bool:
	for i in range(limit):
		await get_tree().process_frame
		for child in chat_cards.get_children():
			if String(child.get_meta("kind", "")) == kind and String(child.get_meta("status", "")) == status:
				return true
	return false


func _wait_raw(chat_log: RichTextLabel, needle: String, limit: int = 180) -> bool:
	# The raw view is rebuilt from the projected history on every render, so a
	# just-finished turn can still be one frame behind when the check runs.
	for i in range(limit):
		await get_tree().process_frame
		if chat_log.get_parsed_text().find(needle) >= 0:
			return true
	return false


func _enter_tree() -> void:
	call_deferred("_run")


func _finish(code: int) -> void:
	print("G75_FAILURES=", failures.size())
	print("G75_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(code)


func _run() -> void:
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

	var cards_box := tabs.find_child("ChatCards", true, false) as VBoxContainer
	var cards_scroll := tabs.find_child("ChatBodyScroll", true, false)
	var raw_toggle := tabs.find_child("ChatRawToggle", true, false) as Button
	var chat_log := tabs.find_child("ChatLog", true, false) as RichTextLabel
	_check(cards_box != null, "cards_box")
	_check(cards_scroll != null, "cards_scroll")
	_check(raw_toggle != null, "raw_toggle")
	_check(chat_log != null, "chat_log")
	_check(host.has_method("llm_cards"), "cards_api")

	var endpoint := _cmdline_value("--g75-endpoint=")
	var configured: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"model": "g75-mock",
		"api_key": "g75-test-key",
		"max_steps": 8,
		# Same reason as the plan phase below: 4096 cannot hold the tool schemas
		# plus the system prompt, so the builder compacts the history and the mock
		# never sees the rejected tool result it has to answer.
		"context_tokens": 16384,
		"plan_auto": false,
		"auto_continue": true,
	})
	_check(bool(configured.get("configured", false)), "configured", configured)
	var tier: Dictionary = host.set_host_tier("write")
	_check(bool(tier.get("ok", false)), "tier_write", tier)
	_check(_has_tool(host, "workspace.apply_patch"), "write_tool_visible")

	# Phase A: a rejected write produces a rejected tool card and an approval card.
	var asked: Dictionary = host.llm_ask("g75 approval", "")
	_check(bool(asked.get("ok", false)), "approval_ask", asked)
	var waiting: Dictionary = await _wait_phase(host, "waiting_approval")
	_check(String(waiting.get("phase", "")) == "waiting_approval", "approval_waiting", waiting)
	var pending: Dictionary = waiting.get("pending_approval", {})
	_check(String(pending.get("tool", "")) == "workspace.apply_patch", "approval_pending_tool", pending)
	_check(not String(pending.get("call_id", "")).is_empty(), "approval_pending_call", pending)
	var waiting_cards: Array = host.llm_cards()
	var waiting_tool := _card_of_kind(waiting_cards, "tool", "pending")
	_check(not waiting_tool.is_empty(), "pending_tool_card", waiting_cards)
	_check(String(waiting_tool.get("call_id", "")) == String(pending.get("call_id", "")), "pending_tool_call_id", waiting_tool)

	var rejected: Dictionary = host.llm_approve(false, "probe rejects")
	_check(bool(rejected.get("ok", false)), "approval_reject_call", rejected)
	var rejected_state: Dictionary = await _wait_phase(host, "done")
	_check(String(rejected_state.get("phase", "")) == "done", "approval_done", rejected_state)
	var approvals: Array = rejected_state.get("approvals", [])
	_check(approvals.size() == 1, "approval_history_one", approvals)
	_check(approvals.size() == 1 and bool(approvals[0].get("approved", true)) == false, "approval_history_rejected", approvals)
	var rejected_cards: Array = host.llm_cards()
	var rejected_tool := _card_of_kind(rejected_cards, "tool", "rejected")
	var rejected_card := _card_of_kind(rejected_cards, "approval", "rejected")
	_check(not rejected_tool.is_empty(), "rejected_tool_card", rejected_cards)
	_check(String(rejected_tool.get("content", "")).find("已拒绝") >= 0, "rejected_tool_chinese", rejected_tool)
	_check(not rejected_card.is_empty(), "rejected_approval_card", rejected_cards)
	_check(not String(rejected_card.get("args", {}).get("patch", "")).is_empty(), "approval_card_args", rejected_card)
	# A resolved approval is history, not live conversation: the transcript
	# deliberately drops it (the Approvals workbench keeps the decision log), so
	# the UI must show no approval panel while the API history above still has it.
	_check(not await _wait_card_kind(cards_box, "approval", "rejected", 30), "approval_card_hidden")
	_check(await _wait_raw(chat_log, "G75_APPROVAL_REJECTED"), "raw_log_approval", chat_log.get_parsed_text())

	# The raw log is a compatibility view; toggling it must not remove cards.
	raw_toggle.emit_signal("pressed")
	_check(chat_log.visible, "raw_toggle_visible")
	raw_toggle.emit_signal("pressed")
	_check(not chat_log.visible, "raw_toggle_hidden")
	_check(cards_box.get_child_count() > 0, "cards_visible_after_toggle")

	# Phase B: a plan run produces message, tool, note and plan cards.
	host.llm_new_chat("G75 cards")
	var plan_config: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"model": "g75-mock",
		"api_key": "g75-test-key",
		"max_steps": 8,
		# This phase is about the cards a plan run leaves behind, not about
		# compaction. The tool schemas alone are ~5.6k tokens and the system prompt
		# ~3.2k, so a 4096 budget cannot hold even the current turn: the builder
		# folds the read result into a digest, the mock then sees zero tool
		# messages and replays the plan tool call. Keep the budget clearly above
		# the fixed overhead so the plan flow is measured intact.
		"context_tokens": 16384,
		"plan_auto": true,
		"max_repair_rounds": 2,
		"auto_continue": true,
	})
	_check(bool(plan_config.get("configured", false)), "plan_configured", plan_config)
	var plan_asked: Dictionary = host.llm_ask("g75 plan", "")
	_check(bool(plan_asked.get("ok", false)), "plan_ask", plan_asked)
	var plan_state: Dictionary = await _wait_phase(host, "done")
	_check(String(plan_state.get("phase", "")) == "done", "plan_done", plan_state)
	_check(String(plan_state.get("assistant_text", "")).find("G75_CARDS_OK") >= 0, "plan_final", plan_state)

	var plan_cards: Array = host.llm_cards()
	var user_card := _card_of_kind(plan_cards, "message", "info")
	var tool_card := _card_of_tool(plan_cards, "workspace.read")
	var plan_card := _card_of_kind(plan_cards, "plan", "done")
	var note_card := _card_of_kind(plan_cards, "note")
	_check(not user_card.is_empty(), "message_card", plan_cards)
	_check(not tool_card.is_empty(), "tool_card", plan_cards)
	_check(String(tool_card.get("tool", "")) == "workspace.read", "tool_card_name", tool_card)
	_check(not String(tool_card.get("call_id", "")).is_empty(), "tool_card_call", tool_card)
	_check(typeof(tool_card.get("args", null)) == TYPE_DICTIONARY, "tool_card_args", tool_card)
	var tool_content := String(tool_card.get("content", ""))
	_check(tool_content.find("已") >= 0 and tool_content.find("{") < 0, "tool_card_chinese_summary", tool_card)
	_check(not plan_card.is_empty(), "plan_card", plan_cards)
	_check(not String(plan_card.get("task_id", "")).is_empty(), "plan_card_task", plan_card)
	_check(not note_card.is_empty(), "note_card", plan_cards)
	_check(await _wait_card_kind(cards_box, "plan", "done"), "plan_card_ui")
	# Consecutive tool cards collapse into one "运行 N 个工具" panel. Count the
	# expected panel runs instead of comparing against raw API card count; the
	# old comparison only passed because a bottom spacer was a fake child.
	var expected_panels := 0
	var card_index := 0
	while card_index < plan_cards.size():
		var card: Dictionary = plan_cards[card_index]
		var run := 1
		if String(card.get("kind", "")) == "tool" and not String(card.get("group_id", "")).is_empty():
			while card_index + run < plan_cards.size():
				var next_card: Dictionary = plan_cards[card_index + run]
				if String(next_card.get("kind", "")) != "tool" or String(next_card.get("group_id", "")).is_empty():
					break
				run += 1
		expected_panels += 1
		card_index += run
	# The turn rail inserts a decor anchor between cards; it is not a card panel, so
	# count only real panels.
	var ui_panels := 0
	for _child in cards_box.get_children():
		if String(_child.get_name()).begins_with("TurnAnchor"):
			continue
		ui_panels += 1
	_check(ui_panels == expected_panels, "cards_ui_count",
			{"ui": ui_panels, "expected": expected_panels, "api": plan_cards.size(), "children": cards_box.get_child_count()})
	# The raw log is written behind the turn finishing, so wait for the line the
	# same way the approval phase does; reading it synchronously races the write.
	_check(await _wait_raw(chat_log, "G75_CARDS_OK"), "raw_log_plan", chat_log.get_parsed_text())

	_finish(0 if failures.is_empty() else 1)
