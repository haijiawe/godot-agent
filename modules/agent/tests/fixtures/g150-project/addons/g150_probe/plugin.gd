@tool
extends EditorPlugin

var failures: Array = []


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G150_PASS=", name)
	else:
		failures.append(name)
		print("G150_FAIL=", name, " ", JSON.stringify(detail))


func _cmdline_value(prefix: String) -> String:
	for arg in OS.get_cmdline_args():
		if arg.begins_with(prefix):
			return arg.substr(prefix.length())
	return ""


func _tool_names(host, session_id: String, roles: Array, read_only: bool = false) -> Array:
	var names: Array = []
	for item in host.list_tools_for_roles(session_id, roles, read_only):
		if typeof(item) == TYPE_DICTIONARY:
			names.append(String(item.get("name", "")))
	return names


func _tool_capabilities(host, session_id: String, roles: Array, read_only: bool) -> Dictionary:
	var caps: Dictionary = {}
	for item in host.list_tools_for_roles(session_id, roles, read_only):
		if typeof(item) == TYPE_DICTIONARY:
			caps[String(item.get("name", ""))] = String(item.get("capability", ""))
	return caps


func _wait_child(host, chat_id: String, child_id: String, frames: int = 1800) -> Dictionary:
	var state: Dictionary = {}
	for frame in range(frames):
		await get_tree().process_frame
		state = host.llm_subagent_wait(chat_id, child_id)
		if bool(state.get("done", false)):
			return state
	return state


func _wait_parent(host, frames: int = 3600) -> Dictionary:
	var state: Dictionary = {}
	for frame in range(frames):
		await get_tree().process_frame
		state = host.llm_state()
		var phase := String(state.get("phase", ""))
		if phase == "done" or phase == "failed":
			return state
	return state


func _find_child(children: Array, child_id: String) -> Dictionary:
	for item in children:
		if typeof(item) == TYPE_DICTIONARY and String(item.get("child_id", "")) == child_id:
			return item
	return {}


func _chat_has_id(chats: Array, wanted: String) -> bool:
	for item in chats:
		if typeof(item) == TYPE_DICTIONARY and String(item.get("id", "")) == wanted:
			return true
	return false


func _finish(code: int) -> void:
	print("G150_FAILURES=", failures.size())
	print("G150_RESULT=", "PASS" if failures.is_empty() else "FAIL")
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

	var snapshot: Dictionary = host.get_snapshot()
	var session_id := String(snapshot.get("session_id", ""))
	var chat_id := String(host.llm_chats().get("active_id", ""))
	_check(not session_id.is_empty(), "session_present", snapshot)
	_check(not chat_id.is_empty(), "chat_present")
	if session_id.is_empty() or chat_id.is_empty():
		_finish(2)
		return

	var set_roles: Dictionary = host.llm_set_roles(chat_id, ["admin"])
	_check(bool(set_roles.get("ok", false)), "admin_roles_set", set_roles)
	_check(host.chat_team_roles(chat_id).has("admin"), "admin_role_visible")

	var admin_tools := _tool_names(host, session_id, ["admin"])
	var viewer_tools := _tool_names(host, session_id, ["viewer"])
	_check(admin_tools.has("agent.spawn"), "spawn_tool_admin_visible", admin_tools)
	_check(not viewer_tools.has("agent.spawn"), "spawn_tool_viewer_hidden", viewer_tools)

	var caps := _tool_capabilities(host, session_id, ["admin"], true)
	var admin_readonly := _tool_names(host, session_id, ["admin"], true)
	print("G150_ADMIN_READONLY_TOOL_NAMES=", JSON.stringify(admin_readonly))
	var all_read_only := true
	for name in caps:
		if not String(caps[name]).ends_with(".read"):
			all_read_only = false
	_check(all_read_only, "readonly_tool_capabilities", caps)
	_check(caps.has("workspace.read"), "readonly_has_workspace_read", caps)
	_check(not caps.has("workspace.apply_patch"), "readonly_hides_patch", caps)
	_check(not caps.has("agent.spawn"), "readonly_hides_spawn", caps)

	var endpoint := _cmdline_value("--g150-endpoint=")
	_check(not endpoint.is_empty(), "llm_endpoint")
	var config: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"api_key": "g150-test-key",
		"model": "g150-mock",
		"max_steps": 4,
		"max_tokens": 512,
		"timeout_sec": 20.0,
		"auto_continue": true,
	})
	_check(bool(config.get("configured", false)), "llm_configured", config)
	host.llm_reset()

	var chats_before: Array = host.llm_chats().get("chats", [])
	var before_count := chats_before.size()

	# 1. Direct spawn: isolated child, inherited roles, read-only final result.
	var read_spawn: Dictionary = host.llm_subagent_spawn(
		chat_id, session_id, "G150_CHILD_READ", ["admin"], 3, 30000
	)
	_check(bool(read_spawn.get("ok", false)), "child_read_spawn_ok", read_spawn)
	_check(String(read_spawn.get("child_id", "")).begins_with("sub-"), "child_id_prefix", read_spawn)
	_check(bool(read_spawn.get("read_only", false)), "child_read_only_flag", read_spawn)
	_check(read_spawn.get("roles", []).has("admin"), "child_roles_inherited", read_spawn)
	var child_read := String(read_spawn.get("child_id", ""))
	var listed := _find_child(host.llm_subagents(chat_id), child_read)
	_check(not listed.is_empty(), "child_listed", listed)
	_check(int(listed.get("max_steps", 0)) == 3, "child_budget_recorded", listed)

	var chats_after: Array = host.llm_chats().get("chats", [])
	_check(chats_after.size() == before_count, "child_not_a_chat", {"before": before_count, "after": chats_after.size()})
	_check(not _chat_has_id(chats_after, child_read), "child_hidden_from_workbench_chats")

	var read_done := await _wait_child(host, chat_id, child_read)
	_check(String(read_done.get("status", "")) == "done", "child_read_done", read_done)
	_check(String(read_done.get("text", "")).find("child_read_ok") >= 0, "child_read_text", read_done)

	# 2. A guessed write tool must be denied by the host even though the child
	#    tool schema never contained it.
	var write_spawn: Dictionary = host.llm_subagent_spawn(
		chat_id, session_id, "G150_CHILD_WRITE", ["admin"], 3, 30000
	)
	_check(bool(write_spawn.get("ok", false)), "child_write_spawn_ok", write_spawn)
	var write_done := await _wait_child(host, chat_id, String(write_spawn.get("child_id", "")))
	_check(String(write_done.get("status", "")) == "done", "child_write_finished", write_done)
	_check(String(write_done.get("text", "")).find("child_write_denied_ok") >= 0, "child_write_denied_text", write_done)

	# 2.1 G152: the parent ledger absorbs every finished child's cumulative usage,
	#     and a parent with an exhausted session budget cannot spawn another child.
	var ledger_children: Array = host.llm_subagents(chat_id)
	var expected_child_tokens := 0
	for item in ledger_children:
		if typeof(item) == TYPE_DICTIONARY:
			expected_child_tokens += int(item.get("session_prompt_tokens", 0))
			expected_child_tokens += int(item.get("session_completion_tokens", 0))
	var parent_usage: Dictionary = host.llm_state()
	var absorbed_tokens := int(parent_usage.get("subagent_total_tokens", 0))
	_check(absorbed_tokens == expected_child_tokens and expected_child_tokens > 0,
			"parent_absorbs_child_tokens", {"absorbed": absorbed_tokens, "expected": expected_child_tokens})
	host.llm_configure({"max_session_tokens": 1})
	var budget_spawn: Dictionary = host.llm_subagent_spawn(
		chat_id, session_id, "G150_CHILD_READ", ["admin"], 2, 30000
	)
	_check(String(budget_spawn.get("code", "")) == "precondition_failed" and
			String(budget_spawn.get("message", "")).find("budget") >= 0,
			"parent_budget_blocks_spawn", budget_spawn)
	host.llm_configure({"max_session_tokens": 0})

	# 2.2 G153: the agent.cancel tool entry (not only the host method) cancels
	#     a running child owned by the active chat.
	var tool_cancel_spawn: Dictionary = host.llm_subagent_spawn(
		chat_id, session_id, "G150_CHILD_HOLD", ["admin"], 2, 30000
	)
	_check(bool(tool_cancel_spawn.get("ok", false)), "agent_cancel_tool_spawn", tool_cancel_spawn)
	var tool_cancel_id := String(tool_cancel_spawn.get("child_id", ""))
	var tool_cancel: Dictionary = host.call_tool_ex(
		session_id,
		"agent.cancel",
		{"child_id": tool_cancel_id, "reason": "g153 tool cancel"},
		{"dry_run": false, "chat_id": chat_id}
	)
	var tool_cancel_data: Dictionary = tool_cancel.get("data", {})
	_check(bool(tool_cancel.get("ok", false)) and
			String(tool_cancel_data.get("status", "")) == "cancelled",
			"agent_cancel_tool_entry", tool_cancel)

	# 2.3 G153: a child whose request never returns reaches status=timeout and
	#     its late response is drained without changing that status.
	var timeout_spawn: Dictionary = host.llm_subagent_spawn(
		chat_id, session_id, "G150_CHILD_TIMEOUT", ["admin"], 1, 5000
	)
	_check(bool(timeout_spawn.get("ok", false)), "child_timeout_spawn", timeout_spawn)
	var timeout_state := await _wait_child(host, chat_id, String(timeout_spawn.get("child_id", "")))
	_check(String(timeout_state.get("status", "")) == "timeout" and
			String(timeout_state.get("error", "")).find("exceeded") >= 0,
			"child_timeout_status", timeout_state)

	# 3. Child roles must be a subset of the parent's roles.
	var subset_denied: Dictionary = host.llm_subagent_spawn(
		chat_id, session_id, "G150_CHILD_READ", ["editor"], 2, 30000
	)
	_check(String(subset_denied.get("code", "")) == "policy_denied", "child_role_subset_denied", subset_denied)
	var unknown_role: Dictionary = host.llm_subagent_spawn(
		chat_id, session_id, "G150_CHILD_READ", ["ghost"], 2, 30000
	)
	_check(String(unknown_role.get("code", "")) == "invalid_params", "child_unknown_role_denied", unknown_role)

	# 4. Per-parent concurrency cap: four hold children, fifth rejected.
	var holds: Array = []
	for i in range(4):
		var hold: Dictionary = host.llm_subagent_spawn(
			chat_id, session_id, "G150_CHILD_HOLD", ["admin"], 2, 30000
		)
		if bool(hold.get("ok", false)):
			holds.append(String(hold.get("child_id", "")))
	_check(holds.size() == 4, "child_concurrency_four_started", holds)
	var fifth: Dictionary = host.llm_subagent_spawn(
		chat_id, session_id, "G150_CHILD_HOLD", ["admin"], 2, 30000
	)
	_check(String(fifth.get("code", "")) == "busy", "child_concurrency_fifth_busy", fifth)
	for child_id in holds:
		host.llm_subagent_cancel(chat_id, child_id, "g150 cleanup")
	for child_id in holds:
		var cancelled: Dictionary = host.llm_subagent_wait(chat_id, child_id)
		_check(String(cancelled.get("status", "")) == "cancelled", "child_cancel_status", cancelled)

	# 5. Cancelling the parent chat propagates to its children.
	var parent_hold: Dictionary = host.llm_subagent_spawn(
		chat_id, session_id, "G150_CHILD_HOLD", ["admin"], 2, 30000
	)
	_check(bool(parent_hold.get("ok", false)), "parent_hold_spawn", parent_hold)
	var parent_hold_id := String(parent_hold.get("child_id", ""))
	host.llm_cancel_chat(chat_id)
	var parent_hold_state: Dictionary = host.llm_subagent_wait(chat_id, parent_hold_id)
	_check(String(parent_hold_state.get("status", "")) == "cancelled", "parent_cancel_propagates", parent_hold_state)

	# 6. Real parent LLM loop uses agent.spawn and agent.wait with the parent
	#    chat id, and gets the child's read-only result back.
	host.llm_reset()
	var ask: Dictionary = host.llm_ask("G150_PARENT_ORCHESTRATE", session_id)
	_check(bool(ask.get("ok", false)), "parent_llm_ask_ok", ask)
	var parent_state := await _wait_parent(host)
	_check(String(parent_state.get("phase", "")) == "done", "parent_llm_done", parent_state)
	_check(String(parent_state.get("assistant_text", "")).find("parent_done_ok") >= 0, "parent_llm_text", parent_state)

	var history_text := JSON.stringify(host.llm_history())
	_check(history_text.find("agent_spawn") >= 0 or history_text.find("agent.spawn") >= 0, "parent_history_spawn", history_text.substr(0, 500))
	_check(history_text.find("agent_wait") >= 0 or history_text.find("agent.wait") >= 0, "parent_history_wait", history_text.substr(0, 500))

	var all_children: Array = host.llm_subagents(chat_id)
	var any_done_text := false
	for item in all_children:
		if typeof(item) == TYPE_DICTIONARY and String(item.get("text", "")).find("child_read_ok") >= 0:
			any_done_text = true
	_check(any_done_text, "parent_child_result_visible", all_children)

	var final_chats: Array = host.llm_chats().get("chats", [])
	_check(final_chats.size() == before_count, "subagents_never_persist_as_chats", {"before": before_count, "final": final_chats.size()})

	# 7. Workbench projection: the Agents tab lists the child and shows its
	#    task/roles/result without turning it into a chat.
	var base := EditorInterface.get_base_control()
	var tabs: TabContainer = null
	for i in range(120):
		tabs = base.find_child("WorkbenchTabs", true, false) as TabContainer
		if tabs != null:
			break
		await get_tree().process_frame
	_check(tabs != null, "workbench_agents_tabs")
	if tabs != null:
		var agents_status := tabs.find_child("AgentsStatus", true, false) as Label
		var agents_list := tabs.find_child("AgentsList", true, false) as ItemList
		var agents_log := tabs.find_child("AgentsLog", true, false) as RichTextLabel
		var agents_cancel := tabs.find_child("AgentsCancel", true, false) as Button
		_check(agents_status != null and agents_list != null and agents_log != null and agents_cancel != null, "workbench_agents_controls")
		if agents_list != null:
			for i in range(120):
				await get_tree().process_frame
				if agents_list.get_item_count() > 0:
					break
			_check(agents_list.get_item_count() > 0, "workbench_agents_listed", agents_list.get_item_count())
			var detail := agents_log.get_parsed_text() if agents_log != null else ""
			_check(detail.find("sub-") >= 0 and detail.find("管理员") >= 0, "workbench_agents_detail", detail.substr(0, 300))
			_check(agents_status != null and (agents_status.text.find("团队成员") >= 0 or agents_status.text.find("已派出") >= 0), "workbench_agents_status", agents_status.text if agents_status != null else "")
		var ui: Dictionary = host.ui_state()
		var ui_subagents: Array = ui.get("subagents", [])
		var ui_has_child := false
		for item in ui_subagents:
			if typeof(item) == TYPE_DICTIONARY and String(item.get("child_id", "")) == "sub-1" \
					and item.has("task") and item.has("elapsed_ms"):
				ui_has_child = true
				break
		_check(ui_has_child, "workbench_agents_ui_state", ui_subagents)

	# 7.1 Path-level argument policy: the role rule only allows workspace.read
	#     on project.godot; a different path is denied before the tool runs.
	var guard_roles: Dictionary = host.llm_set_roles(chat_id, ["path_guard"])
	_check(bool(guard_roles.get("ok", false)), "path_guard_roles", guard_roles)
	var denied_read: Dictionary = host.call_tool_ex(
		session_id,
		"workspace.read",
		{"path": "res://not-allowed.txt"},
		{"dry_run": false, "chat_id": chat_id}
	)
	_check(String(denied_read.get("code", "")) == "policy_denied" and
			String(Dictionary(denied_read.get("data", {})).get("path", "")) == "res://not-allowed.txt",
			"path_rule_denied", denied_read)
	var allowed_read: Dictionary = host.call_tool_ex(
		session_id,
		"workspace.read",
		{"path": "res://project.godot"},
		{"dry_run": false, "chat_id": chat_id}
	)
	_check(bool(allowed_read.get("ok", false)), "path_rule_allowed", allowed_read)

	# 8. Recursive spawn: an orchestrator child may spawn one more read-only
	#    level; the grandchild's tool surface has no agent.spawn and the host
	#    rejects a third level even when called directly.
	var rec_roles: Dictionary = host.llm_set_roles(chat_id, ["orchestrator"])
	_check(bool(rec_roles.get("ok", false)), "recursive_parent_roles", rec_roles)
	var rec_spawn: Dictionary = host.llm_subagent_spawn(
		chat_id, session_id, "G150_REC_CHILD", [], 5, 30000
	)
	_check(bool(rec_spawn.get("ok", false)), "recursive_child_spawn", rec_spawn)
	_check(int(rec_spawn.get("depth", 0)) == 1 and bool(rec_spawn.get("can_spawn", false)),
			"recursive_child_can_spawn", rec_spawn)
	var rec_child_id := String(rec_spawn.get("child_id", ""))
	var rec_done := await _wait_child(host, chat_id, rec_child_id)
	_check(String(rec_done.get("status", "")) == "done" and
			String(rec_done.get("text", "")).find("rec_child_ok") >= 0,
			"recursive_child_done", rec_done)

	var grand_children: Array = host.llm_subagents(rec_child_id)
	var grand: Dictionary = {}
	if not grand_children.is_empty() and typeof(grand_children[0]) == TYPE_DICTIONARY:
		grand = grand_children[0]
	_check(grand_children.size() == 1, "recursive_grandchild_listed", grand_children)
	_check(int(grand.get("depth", 0)) == 2 and not bool(grand.get("can_spawn", true)),
			"recursive_grandchild_depth", grand)
	var grand_id := String(grand.get("child_id", ""))
	var grand_done := await _wait_child(host, rec_child_id, grand_id)
	_check(String(grand_done.get("status", "")) == "done" and
			String(grand_done.get("text", "")).find("rec_grand_depth_denied_ok") >= 0,
			"recursive_depth_denied", grand_done)
	var root_tree: Array = host.llm_subagents(chat_id)
	var root_has_grand := false
	for item in root_tree:
		if typeof(item) == TYPE_DICTIONARY and String(item.get("child_id", "")) == grand_id:
			root_has_grand = true
			break
	_check(root_has_grand, "recursive_root_sees_grandchild", root_tree)
	var root_wait: Dictionary = host.llm_subagent_wait(chat_id, grand_id)
	_check(bool(root_wait.get("ok", false)), "recursive_root_can_wait_grandchild", root_wait)

	var depth_spawn: Dictionary = host.llm_subagent_spawn(
		grand_id, session_id, "G150_REC_DEPTH3", [], 2, 30000
	)
	_check(String(depth_spawn.get("code", "")) == "policy_denied" and
			String(depth_spawn.get("message", "")).find("depth") >= 0,
			"recursive_depth3_rejected", depth_spawn)
	host.llm_subagent_cancel(chat_id, rec_child_id, "g150 recursive cleanup")

	_finish(0)
