@tool
extends EditorPlugin

var failures: Array = []


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G73_PASS=", name)
	else:
		failures.append(name)
		print("G73_FAIL=", name, " ", JSON.stringify(detail))


func _cmdline_value(prefix: String) -> String:
	for arg in OS.get_cmdline_args():
		if arg.begins_with(prefix):
			return arg.substr(prefix.length())
	return ""


func _wait_for_phase(host, wanted: String, frames: int = 1800) -> Dictionary:
	var state: Dictionary = {}
	for frame in range(frames):
		await get_tree().process_frame
		state = host.llm_state()
		var phase := String(state.get("phase", ""))
		if phase == wanted or phase == "failed":
			return state
	return state


func _history_text(host) -> String:
	var text := ""
	for message in host.llm_history():
		if typeof(message) == TYPE_DICTIONARY:
			text += String(message.get("content", "")) + "\n"
	return text


func _find_chat(host, title_part: String) -> String:
	var data: Dictionary = host.llm_chats()
	for chat in data.get("chats", []):
		if typeof(chat) == TYPE_DICTIONARY and String(chat.get("title", "")).find(title_part) >= 0:
			return String(chat.get("id", ""))
	return ""


func _run_g279(host) -> void:
	var chats: Dictionary = host.llm_chats()
	var messages: Array = host.llm_history()
	print("G279_PATH=", String(chats.get("path", "")))
	print("G279_ACTIVE=", String(chats.get("active_id", "")))
	print("G279_TITLE=", String(chats.get("active_title", "")))
	print("G279_CHATS=", Array(chats.get("chats", [])).size())
	print("G279_MESSAGES=", messages.size())
	print("G279_PROJECT_ID=", FileAccess.get_file_as_string("res://.agent/project_id").strip_edges())
	print("G279_RESULT=PASS" if not String(chats.get("active_title", "")).is_empty() else "G279_RESULT=FAIL")


func _wait_for_chat_phase(host, chat_id: String, target: String, frames: int = 600) -> Dictionary:
	var state: Dictionary = {}
	for i in range(frames):
		await get_tree().process_frame
		state = host.llm_state_chat(chat_id)
		if String(state.get("phase", "")) == target:
			return state
	return state


func _wait_for_workbench_tabs(frames: int = 600) -> Control:
	var base := EditorInterface.get_base_control()
	for i in range(frames):
		var page := base.find_child("Chat", true, false) as Control
		if page != null:
			return page
		await get_tree().process_frame
	return null


func _select_tray_chat(list: ItemList, chat_id: String) -> int:
	for i in range(list.get_item_count()):
		if String(list.get_item_metadata(i)) == chat_id:
			list.select(i)
			list.emit_signal("item_selected", i)
			return i
	return -1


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

	if not OS.get_environment("G279_SCENARIO").is_empty():
		await _run_g279(host)
		_finish(0)
		return

	var endpoint := _cmdline_value("--g73-endpoint=")
	var configured: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"api_key": "g73-test-key",
		"model": "g73-mock",
		"max_steps": 4,
		"max_tokens": 512,
		"timeout_sec": 20.0,
		"input_usd_per_mtok": 1.0,
		"output_usd_per_mtok": 2.0,
	})
	_check(bool(configured.get("configured", false)), "configured", configured)

	var phase := OS.get_environment("G73_PHASE")
	if phase == "one":
		await _phase_one(host)
	else:
		await _phase_two(host)
	_finish(0)


func _phase_one(host) -> void:
	var initial: Dictionary = host.llm_chats()
	_check(bool(initial.get("ok", false)), "initial_list", initial)
	_check(Array(initial.get("chats", [])).size() >= 1, "initial_has_chat", initial)

	var created: Dictionary = host.llm_new_chat("")
	_check(bool(created.get("ok", false)) and int(created.get("messages", -1)) == 0, "persist_new_chat", created)
	var persist_id := String(created.get("chat_id", ""))
	_check(not persist_id.is_empty(), "persist_chat_id", created)

	var asked: Dictionary = host.llm_ask("persist me", "")
	_check(bool(asked.get("ok", false)), "persist_ask", asked)
	var done: Dictionary = await _wait_for_phase(host, "done")
	_check(String(done.get("phase", "")) == "done", "persist_done", done)
	_check(String(done.get("chat_title", "")).find("persist me") >= 0, "persist_title", done)
	var trace := Array(done.get("trace", []))
	_check(trace.size() >= 1, "trace_rounds", trace)
	if trace.size() >= 1:
		var round: Dictionary = trace[trace.size() - 1]
		_check(String(round.get("status", "")) == "done", "trace_status", round)
		_check(int(round.get("total_tokens", 0)) == 25, "trace_tokens", round)
	var cost: Dictionary = done.get("cost", {})
	_check(bool(cost.get("priced", false)), "cost_priced", cost)
	_check(absf(float(cost.get("cost_usd", -1.0)) - 0.00003) < 0.000000001, "cost_value", cost)

	var tier: Dictionary = host.set_host_tier("write")
	_check(bool(tier.get("ok", false)), "approval_tier", tier)
	var approval_ask: Dictionary = host.llm_ask("approval persist", "")
	_check(bool(approval_ask.get("ok", false)), "approval_ask", approval_ask)
	var waiting: Dictionary = await _wait_for_phase(host, "waiting_approval")
	_check(String(waiting.get("phase", "")) == "waiting_approval", "approval_waiting", waiting)
	var approved: Dictionary = host.llm_approve(true, "", true, "allow")
	_check(bool(approved.get("ok", false)) and bool(approved.get("approved", false)), "approval_approve", approved)
	var remembered: Dictionary = approved.get("tool_preferences", {})
	_check(String(remembered.get("workspace.apply_patch", "")).to_lower() == "allow", "approval_remember_allow", approved)
	var approval_done: Dictionary = await _wait_for_phase(host, "done")
	var records := Array(approval_done.get("approvals", []))
	_check(records.size() == 1 and bool(records[0].get("approved", false)), "approval_record", records)
	if records.size() == 1:
		_check(String(records[0].get("preference", "")) == "allow", "approval_record_preference", records)
	var approval_again: Dictionary = host.llm_ask("approval again", "")
	_check(bool(approval_again.get("ok", false)), "approval_again_ask", approval_again)
	var approval_again_done: Dictionary = await _wait_for_phase(host, "done")
	_check(String(approval_again_done.get("phase", "")) == "done", "approval_again_done", approval_again_done)

	var deny_chat: Dictionary = host.llm_new_chat("deny chat")
	_check(bool(deny_chat.get("ok", false)), "deny_new_chat", deny_chat)
	host.llm_ask("deny me", "")
	var deny_wait: Dictionary = await _wait_for_phase(host, "waiting_approval")
	_check(String(deny_wait.get("phase", "")) == "waiting_approval", "deny_waiting", deny_wait)
	var denied: Dictionary = host.llm_approve(false, "deny this tool", true, "deny")
	_check(bool(denied.get("ok", false)) and not bool(denied.get("approved", true)), "deny_approve", denied)
	var deny_prefs: Dictionary = denied.get("tool_preferences", {})
	_check(String(deny_prefs.get("workspace.apply_patch", "")).to_lower() == "deny", "deny_remember", denied)
	var deny_done: Dictionary = await _wait_for_phase(host, "done")
	_check(String(deny_done.get("phase", "")) == "done", "deny_done", deny_done)
	var deny_again: Dictionary = host.llm_ask("deny again", "")
	_check(bool(deny_again.get("ok", false)), "deny_again_ask", deny_again)
	var deny_again_done: Dictionary = await _wait_for_phase(host, "done")
	_check(String(deny_again_done.get("phase", "")) == "done", "deny_again_done", deny_again_done)
	_check(_history_text(host).find("rejected_by_preference") >= 0, "deny_again_rejected", _history_text(host))

	var created_second: Dictionary = host.llm_new_chat("")
	_check(bool(created_second.get("ok", false)), "second_new_chat", created_second)
	var second_id := String(created_second.get("chat_id", ""))
	var asked_second: Dictionary = host.llm_ask("second chat", "")
	_check(bool(asked_second.get("ok", false)), "second_ask", asked_second)
	var second_done: Dictionary = await _wait_for_phase(host, "done")
	_check(String(second_done.get("phase", "")) == "done", "second_done", second_done)

	var par_a: Dictionary = host.llm_new_chat("parallel A")
	var par_a_id := String(par_a.get("chat_id", ""))
	_check(bool(par_a.get("ok", false)) and not par_a_id.is_empty(), "parallel_a_new", par_a)
	var ask_a: Dictionary = host.llm_ask("slow chat A", "")
	_check(bool(ask_a.get("ok", false)), "parallel_a_ask", ask_a)
	var par_b: Dictionary = host.llm_new_chat("parallel B")
	var par_b_id := String(par_b.get("chat_id", ""))
	_check(bool(par_b.get("ok", false)) and not par_b_id.is_empty() and par_b_id != par_a_id, "parallel_b_while_busy", par_b)
	var ask_b: Dictionary = host.llm_ask("slow chat B", "")
	_check(bool(ask_b.get("ok", false)), "parallel_b_ask", ask_b)
	var busy_chats: Dictionary = host.llm_chats()
	var busy_count := 0
	for chat in busy_chats.get("chats", []):
		if typeof(chat) == TYPE_DICTIONARY and bool(chat.get("busy", false)):
			busy_count += 1
	_check(busy_count >= 2, "parallel_two_busy", busy_chats)
	var switch_a: Dictionary = host.llm_select_chat(par_a_id)
	_check(bool(switch_a.get("ok", false)) and String(switch_a.get("phase", "")) == "streaming", "parallel_switch_a_busy", switch_a)
	var switch_b: Dictionary = host.llm_select_chat(par_b_id)
	_check(bool(switch_b.get("ok", false)), "parallel_switch_b_busy", switch_b)
	var par_b_done: Dictionary = await _wait_for_phase(host, "done")
	_check(String(par_b_done.get("phase", "")) == "done", "parallel_b_done", par_b_done)
	host.llm_select_chat(par_a_id)
	var par_a_done: Dictionary = await _wait_for_phase(host, "done")
	_check(String(par_a_done.get("phase", "")) == "done", "parallel_a_done", par_a_done)
	_check(_history_text(host).find("slow chat A") >= 0, "parallel_a_history")
	host.llm_select_chat(par_b_id)
	_check(_history_text(host).find("slow chat B") >= 0, "parallel_b_history")
	_check(_history_text(host).find("slow chat A") < 0, "parallel_b_isolated", _history_text(host))

	# G116: two chats wait on approvals at once; one batch call clears both
	# without switching the active chat back and forth.
	var batch_a: Dictionary = host.llm_new_chat("batch A")
	var batch_a_id := String(batch_a.get("chat_id", ""))
	_check(bool(batch_a.get("ok", false)) and not batch_a_id.is_empty(), "batch_a_new", batch_a)
	host.llm_ask("batch A", "")
	var batch_b: Dictionary = host.llm_new_chat("batch B")
	var batch_b_id := String(batch_b.get("chat_id", ""))
	_check(bool(batch_b.get("ok", false)) and not batch_b_id.is_empty(), "batch_b_new", batch_b)
	host.llm_ask("batch B", "")
	await _wait_for_chat_phase(host, batch_a_id, "waiting_approval")
	await _wait_for_chat_phase(host, batch_b_id, "waiting_approval")
	var pending: Array = host.llm_pending_approvals()
	_check(pending.size() >= 2, "batch_pending_two", pending)
	var batch_out: Dictionary = host.llm_approve_all(true, "", false, "")
	_check(bool(batch_out.get("ok", false)) and int(batch_out.get("count", 0)) >= 2 and int(batch_out.get("approved", 0)) == int(batch_out.get("count", 0)), "batch_approve_all", batch_out)
	var batch_a_done: Dictionary = await _wait_for_chat_phase(host, batch_a_id, "done")
	var batch_b_done: Dictionary = await _wait_for_chat_phase(host, batch_b_id, "done")
	_check(String(batch_a_done.get("phase", "")) == "done", "batch_a_done", batch_a_done)
	_check(String(batch_b_done.get("phase", "")) == "done", "batch_b_done", batch_b_done)
	_check(host.llm_pending_approvals().is_empty(), "batch_pending_cleared", host.llm_pending_approvals())

	# G116: batch rejection must report rejected, not approved.
	var reject_a: Dictionary = host.llm_new_chat("reject A")
	var reject_a_id := String(reject_a.get("chat_id", ""))
	_check(bool(reject_a.get("ok", false)) and not reject_a_id.is_empty(), "batch_reject_a_new", reject_a)
	host.llm_ask("batch A", "")
	var reject_b: Dictionary = host.llm_new_chat("reject B")
	var reject_b_id := String(reject_b.get("chat_id", ""))
	_check(bool(reject_b.get("ok", false)) and not reject_b_id.is_empty(), "batch_reject_b_new", reject_b)
	host.llm_ask("batch B", "")
	await _wait_for_chat_phase(host, reject_a_id, "waiting_approval")
	await _wait_for_chat_phase(host, reject_b_id, "waiting_approval")
	var reject_out: Dictionary = host.llm_approve_all(false, "batch reject", false, "")
	_check(bool(reject_out.get("ok", false)) and int(reject_out.get("count", 0)) >= 2
			and int(reject_out.get("approved", -1)) == 0
			and int(reject_out.get("rejected", 0)) == int(reject_out.get("count", 0)), "batch_reject_all", reject_out)
	var reject_a_done: Dictionary = await _wait_for_chat_phase(host, reject_a_id, "done")
	var reject_b_done: Dictionary = await _wait_for_chat_phase(host, reject_b_id, "done")
	_check(String(reject_a_done.get("phase", "")) == "done", "batch_reject_a_done", reject_a_done)
	_check(String(reject_b_done.get("phase", "")) == "done", "batch_reject_b_done", reject_b_done)

	# G120: the cross-chat approvals inbox must list every waiting chat,
	# approve/reject without changing the active chat, and open one on demand.
	var tray_idle: Dictionary = host.llm_new_chat("tray idle")
	var tray_idle_id := String(tray_idle.get("chat_id", ""))
	host.llm_ask("second chat idle", "")
	var tray_allow: Dictionary = host.llm_new_chat("tray allow")
	var tray_allow_id := String(tray_allow.get("chat_id", ""))
	host.llm_ask("tray allow", "")
	var tray_reject: Dictionary = host.llm_new_chat("tray reject")
	var tray_reject_id := String(tray_reject.get("chat_id", ""))
	host.llm_ask("tray reject", "")
	var tray_open: Dictionary = host.llm_new_chat("tray open")
	var tray_open_id := String(tray_open.get("chat_id", ""))
	host.llm_ask("tray open", "")
	await _wait_for_chat_phase(host, tray_allow_id, "waiting_approval")
	await _wait_for_chat_phase(host, tray_reject_id, "waiting_approval")
	await _wait_for_chat_phase(host, tray_open_id, "waiting_approval")
	host.llm_select_chat(tray_idle_id)
	var tray_tabs := await _wait_for_workbench_tabs()
	_check(tray_tabs != null, "tray_tabs")
	if tray_tabs != null:
		var tray_base := EditorInterface.get_base_control()
		var tray_tab := tray_base.find_child("Approvals", true, false) as Control
		var tray_list := tray_base.find_child("ApprovalsList", true, false) as ItemList
		var tray_status := tray_base.find_child("ApprovalsStatus", true, false) as Label
		var tray_allow_button := tray_base.find_child("ApprovalsAllow", true, false) as Button
		var tray_reject_button := tray_base.find_child("ApprovalsReject", true, false) as Button
		var tray_open_button := tray_base.find_child("ApprovalsOpen", true, false) as Button
		_check(tray_tab != null and tray_list != null and tray_status != null
				and tray_allow_button != null and tray_reject_button != null and tray_open_button != null,
				"tray_controls")
		if (tray_tab != null and tray_list != null and tray_status != null
				and tray_allow_button != null and tray_reject_button != null and tray_open_button != null):
			var tray_badge := tray_base.find_child("ChatTeamBadge", true, false) as Button
			if tray_badge != null:
				tray_badge.emit_signal("pressed")
			for i in range(60):
				await get_tree().process_frame
			_check(tray_list.get_item_count() == 3, "tray_list_three", tray_list.get_item_count())
			_check(tray_status.text.find("3 个会话") >= 0, "tray_list_status", tray_status.text)
			var allow_index := _select_tray_chat(tray_list, tray_allow_id)
			_check(allow_index >= 0 and not tray_allow_button.disabled, "tray_allow_selected", allow_index)
			if allow_index >= 0:
				tray_allow_button.emit_signal("pressed")
				var tray_allow_done: Dictionary = await _wait_for_chat_phase(host, tray_allow_id, "done")
				_check(String(tray_allow_done.get("phase", "")) == "done", "tray_allow_done", tray_allow_done)
				_check(String(host.llm_chats().get("active_id", "")) == tray_idle_id, "tray_allow_keeps_active", host.llm_chats())
			for i in range(50):
				await get_tree().process_frame
			_check(tray_list.get_item_count() == 2, "tray_list_two", tray_list.get_item_count())
			var reject_index := _select_tray_chat(tray_list, tray_reject_id)
			_check(reject_index >= 0 and not tray_reject_button.disabled, "tray_reject_selected", reject_index)
			if reject_index >= 0:
				tray_reject_button.emit_signal("pressed")
				var tray_reject_done: Dictionary = await _wait_for_chat_phase(host, tray_reject_id, "done")
				_check(String(tray_reject_done.get("phase", "")) == "done", "tray_reject_done", tray_reject_done)
				_check(String(host.llm_chats().get("active_id", "")) == tray_idle_id, "tray_reject_keeps_active", host.llm_chats())
			for i in range(50):
				await get_tree().process_frame
			var open_index := _select_tray_chat(tray_list, tray_open_id)
			_check(open_index >= 0, "tray_open_selected", open_index)
			if open_index >= 0:
				tray_open_button.emit_signal("pressed")
				for i in range(10):
					await get_tree().process_frame
				_check(String(host.llm_chats().get("active_id", "")) == tray_open_id, "tray_open_switch", host.llm_chats())
				_check(tray_tabs != null and tray_tabs.visible, "tray_open_tab", tray_tabs != null and tray_tabs.visible)
				var chat_allow := tray_base.find_child("ChatApprovalAllow", true, false) as Button
				_check(chat_allow != null and chat_allow.is_visible_in_tree(), "tray_open_approval_row")
				if chat_allow != null and chat_allow.is_visible_in_tree():
					chat_allow.emit_signal("pressed")
					var tray_open_done: Dictionary = await _wait_for_chat_phase(host, tray_open_id, "done")
					_check(String(tray_open_done.get("phase", "")) == "done", "tray_open_approval_done", tray_open_done)

	# G118: approve a background chat by id while another chat stays active.
	var solo: Dictionary = host.llm_new_chat("solo approval")
	var solo_id := String(solo.get("chat_id", ""))
	host.llm_ask("solo approval", "")
	var solo_wait: Dictionary = await _wait_for_chat_phase(host, solo_id, "waiting_approval")
	_check(String(solo_wait.get("phase", "")) == "waiting_approval", "chat_approve_waiting", solo_wait)
	var active_before: String = String(host.llm_chats().get("active_id", ""))
	var approved_bg: Dictionary = host.llm_approve_chat(solo_id, true, "", false, "")
	_check(bool(approved_bg.get("ok", false)), "chat_approve_background", approved_bg)
	var solo_done: Dictionary = await _wait_for_chat_phase(host, solo_id, "done")
	_check(String(solo_done.get("phase", "")) == "done", "chat_approve_done", solo_done)
	_check(String(host.llm_chats().get("active_id", "")) == active_before, "chat_approve_keeps_active", host.llm_chats())

	# G118: cancel a background chat without switching to it, and prove the
	# other chat remains usable.
	var cancel_chat: Dictionary = host.llm_new_chat("cancel chat")
	var cancel_id := String(cancel_chat.get("chat_id", ""))
	host.llm_ask("slow chat cancel", "")
	var cancel_wait: Dictionary = await _wait_for_chat_phase(host, cancel_id, "streaming")
	_check(String(cancel_wait.get("phase", "")) == "streaming", "chat_cancel_streaming", cancel_wait)
	host.llm_select_chat(batch_a_id)
	var cancelled: Dictionary = host.llm_cancel_chat(cancel_id)
	_check(bool(cancelled.get("ok", false)) and bool(cancelled.get("cancelled", false)), "chat_cancel_background", cancelled)
	var cancel_state: Dictionary = host.llm_state_chat(cancel_id)
	for i in range(120):
		await get_tree().process_frame
		cancel_state = host.llm_state_chat(cancel_id)
		if String(cancel_state.get("phase", "")) != "streaming":
			break
	_check(String(cancel_state.get("phase", "")) != "streaming", "chat_cancel_stopped", cancel_state)
	_check(String(host.llm_chats().get("active_id", "")) == batch_a_id, "chat_cancel_keeps_active", host.llm_chats())


	var selected: Dictionary = host.llm_select_chat(persist_id)
	_check(bool(selected.get("ok", false)), "switch_persist", selected)
	_check(_history_text(host).find("persist me") >= 0, "switch_persist_history")
	var switched_records := Array(selected.get("approvals", []))
	_check(switched_records.size() == 1 and bool(switched_records[0].get("approved", false)), "switch_persist_approval", selected)

	selected = host.llm_select_chat(second_id)
	_check(bool(selected.get("ok", false)), "switch_second", selected)
	_check(_history_text(host).find("second chat") >= 0, "switch_second_history")

	var chats: Dictionary = host.llm_chats()
	_check(Array(chats.get("chats", [])).size() >= 3, "chat_count", chats)
	_check(FileAccess.file_exists(String(chats.get("path", ""))), "store_file", chats)

	var renamed: Dictionary = host.llm_rename_chat(second_id, "second chat renamed")
	_check(bool(renamed.get("ok", false)) and String(renamed.get("title", "")) == "second chat renamed", "rename_persist", renamed)
	var created_temp: Dictionary = host.llm_new_chat("temp delete me")
	var temp_id := String(created_temp.get("chat_id", ""))
	_check(bool(created_temp.get("ok", false)) and not temp_id.is_empty(), "temp_new_chat", created_temp)
	var deleted: Dictionary = host.llm_delete_chat(temp_id)
	_check(bool(deleted.get("ok", false)) and _find_chat(host, "temp delete me").is_empty(), "delete_persist", deleted)
	_check(Array(host.llm_chats().get("chats", [])).size() >= 3, "delete_keeps_others", host.llm_chats())


func _phase_two(host) -> void:
	var restored: Dictionary = host.llm_chats()
	_check(bool(restored.get("ok", false)), "restored_list", restored)
	_check(Array(restored.get("chats", [])).size() >= 3, "restored_count", restored)

	var persist_id := _find_chat(host, "persist me")
	var second_id := _find_chat(host, "second chat")
	_check(not persist_id.is_empty(), "restored_persist_id")
	_check(not second_id.is_empty(), "restored_second_id")
	_check(_find_chat(host, "second chat renamed") == second_id, "restored_rename_title")
	_check(_find_chat(host, "temp delete me").is_empty(), "restored_deleted_absent")

	var selected: Dictionary = host.llm_select_chat(persist_id)
	_check(bool(selected.get("ok", false)), "restored_switch_persist", selected)
	_check(_history_text(host).find("persist me") >= 0, "restored_persist_history")
	var restored_records := Array(selected.get("approvals", []))
	_check(restored_records.size() == 1 and bool(restored_records[0].get("approved", false)), "restored_persist_approval", selected)
	var restored_prefs: Dictionary = selected.get("tool_preferences", {})
	_check(String(restored_prefs.get("workspace.apply_patch", "")).to_lower() == "allow", "restored_persist_preferences", selected)

	selected = host.llm_select_chat(second_id)
	_check(bool(selected.get("ok", false)), "restored_switch_second", selected)
	_check(_history_text(host).find("second chat") >= 0, "restored_second_history")

	var base := EditorInterface.get_base_control()
	var select: OptionButton = null
	for i in range(600):
		select = base.find_child("ChatSelect", true, false) as OptionButton
		if select != null and select.get_item_count() >= 3:
			break
		await get_tree().process_frame
	_check(select != null and select.get_item_count() >= 3, "ui_sessions", select.get_item_count() if select != null else -1)
	var ui_text := ""
	if select != null:
		for i in range(select.get_item_count()):
			ui_text += select.get_item_text(i) + "\n"
	_check(ui_text.find("persist me") >= 0, "ui_persist_title", ui_text)
	_check(ui_text.find("second chat") >= 0, "ui_second_title", ui_text)


func _finish(code: int) -> void:
	print("G73_FAILURES=", failures.size())
	print("G73_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(code if failures.is_empty() else 2)
