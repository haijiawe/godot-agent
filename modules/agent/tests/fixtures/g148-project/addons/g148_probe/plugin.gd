@tool
extends EditorPlugin

const DENY_PATCH := (
	"diff --git a/g148_denied.txt b/g148_denied.txt\n"
	+ "new file mode 100644\n"
	+ "--- /dev/null\n"
	+ "+++ b/g148_denied.txt\n"
	+ "@@ -0,0 +1,1 @@\n"
	+ "+G148_DENIED\n"
)

var failures: Array = []


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G148_PASS=", name)
	else:
		failures.append(name)
		print("G148_FAIL=", name, " ", JSON.stringify(detail))


func _tool_names(host, session_id: String, role: String) -> Array:
	var names: Array = []
	for item in host.list_tools_for_role(session_id, role):
		if typeof(item) == TYPE_DICTIONARY:
			names.append(String(item.get("name", "")))
	return names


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


func _find_role_index(select: OptionButton, role: String) -> int:
	for i in range(select.get_item_count()):
		if String(select.get_item_metadata(i)) == role:
			return i
	return -1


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
	_check(String(policy.get("default_role", "")) == "viewer", "policy_default_viewer", policy)
	_check(int(policy.get("role_count", 0)) == 3, "policy_role_count", policy)
	_check(String(policy.get("path", "")).ends_with(".agent/team_policy.json"), "policy_path", policy)

	var snapshot: Dictionary = host.get_snapshot()
	var session_id := String(snapshot.get("session_id", ""))
	_check(not session_id.is_empty(), "session_present", snapshot)
	var chats: Dictionary = host.llm_chats()
	_check(not String(chats.get("active_id", "")).is_empty(), "chat_present", chats)
	var base_chat: Dictionary = host.llm_new_chat("g148 base")
	_check(bool(base_chat.get("ok", false)), "new_chat_uses_default_role", base_chat)
	var original_chat := String(base_chat.get("chat_id", ""))
	_check(not original_chat.is_empty(), "chat_present", base_chat)
	_check(String(base_chat.get("team_role", "")) == "viewer", "new_chat_uses_default_role", base_chat)
	var state: Dictionary = host.llm_state()
	_check(String(state.get("team_role", "")) == "viewer", "llm_state_role", state)
	_check(bool(state.get("team_policy_loaded", false)), "llm_state_policy_loaded", state)

	_check(host.team_policy_allows("viewer", "scene.query"), "viewer_allows_read")
	_check(not host.team_policy_allows("viewer", "workspace.apply_patch"), "viewer_denies_write")
	_check(not host.team_policy_allows("editor", "workspace.apply_patch"), "deny_beats_allow")
	_check(host.team_policy_allows("editor", "workspace.batch"), "editor_allows_other_write")
	_check(host.team_policy_allows("admin", "workspace.apply_patch"), "admin_allows_write")
	_check(not host.team_policy_allows("missing-role", "workspace.apply_patch"), "unknown_role_falls_back_to_default")

	var viewer_tools := _tool_names(host, session_id, "viewer")
	var admin_tools := _tool_names(host, session_id, "admin")
	var editor_tools := _tool_names(host, session_id, "editor")
	_check(viewer_tools.has("scene.query"), "viewer_tool_list_has_read")
	_check(not viewer_tools.has("workspace.apply_patch"), "viewer_tool_list_hides_write")
	_check(admin_tools.has("workspace.apply_patch"), "admin_tool_list_has_write")
	_check(not editor_tools.has("workspace.apply_patch"), "editor_tool_list_respects_deny")
	_check(editor_tools.has("workspace.batch"), "editor_tool_list_has_other_write")
	_check(admin_tools.size() > viewer_tools.size(), "admin_has_more_tools", {
		"admin": admin_tools.size(),
		"viewer": viewer_tools.size(),
	})

	var endpoint := _cmdline_value("--g148-endpoint=")
	_check(not endpoint.is_empty(), "llm_endpoint")
	var config: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"api_key": "g148-test-key",
		"model": "g148-mock",
		"max_steps": 4,
		"max_tokens": 512,
		"timeout_sec": 20.0,
		"auto_continue": true,
	})
	_check(bool(config.get("configured", false)), "llm_configured", config)
	host.llm_reset()
	host.llm_set_role(original_chat, "viewer")
	var ask: Dictionary = host.llm_ask("policy write", "")
	_check(bool(ask.get("ok", false)), "llm_ask_ok", ask)
	var done: Dictionary = await _wait_for_phase(host, "done")
	_check(String(done.get("phase", "")) == "done", "llm_policy_done", done)
	_check(String(done.get("assistant_text", "")).find("policy_denied_ok") >= 0, "llm_policy_text", done)
	_check(not FileAccess.file_exists("res://g148_policy.txt"), "llm_policy_no_file")
	var policy_tool := false
	for message in host.llm_history():
		if typeof(message) == TYPE_DICTIONARY and String(message.get("role", "")) == "tool" \
				and String(message.get("content", "")).find("policy_denied") >= 0:
			policy_tool = true
	_check(policy_tool, "llm_policy_tool_closed")

	var denied: Dictionary = host.call_tool_ex(session_id, "workspace.apply_patch", { "patch": DENY_PATCH }, {
		"dry_run": false,
		"chat_id": original_chat,
	})
	_check(String(denied.get("code", "")) == "policy_denied", "viewer_call_denied", denied)
	_check(not FileAccess.file_exists("res://g148_denied.txt"), "viewer_call_no_file")

	var role_editor: Dictionary = host.llm_set_role(original_chat, "editor")
	_check(bool(role_editor.get("ok", false)), "set_editor_ok", role_editor)
	_check(host.chat_team_role(original_chat) == "editor", "set_editor_role")
	var denied_by_deny: Dictionary = host.call_tool_ex(session_id, "workspace.apply_patch", { "patch": DENY_PATCH }, {
		"dry_run": false,
		"chat_id": original_chat,
	})
	_check(String(denied_by_deny.get("code", "")) == "policy_denied", "editor_deny_call", denied_by_deny)

	var role_admin: Dictionary = host.llm_set_role(original_chat, "admin")
	_check(bool(role_admin.get("ok", false)), "set_admin_ok", role_admin)
	var needs_confirm: Dictionary = host.call_tool_ex(session_id, "workspace.apply_patch", { "patch": DENY_PATCH }, {
		"dry_run": false,
		"chat_id": original_chat,
	})
	_check(String(needs_confirm.get("code", "")) == "confirmation_required", "admin_call_reaches_confirmation", needs_confirm)
	_check(not FileAccess.file_exists("res://g148_denied.txt"), "admin_no_confirmation_no_file")

	var invalid_role: Dictionary = host.llm_set_role(original_chat, "does-not-exist")
	_check(not bool(invalid_role.get("ok", true)), "invalid_role_rejected", invalid_role)

	var new_chat: Dictionary = host.llm_new_chat("g148 policy default")
	_check(bool(new_chat.get("ok", false)), "new_chat_ok", new_chat)
	var new_chat_id := String(new_chat.get("chat_id", ""))
	_check(String(new_chat.get("team_role", "")) == "viewer", "new_chat_state_role", new_chat)
	_check(host.chat_team_role(new_chat_id) == "viewer", "new_chat_default_role")
	host.llm_set_role(new_chat_id, "admin")
	host.llm_select_chat(original_chat)
	host.llm_select_chat(new_chat_id)
	_check(host.chat_team_role(new_chat_id) == "admin", "chat_role_persists")
	var new_state: Dictionary = host.llm_state()
	_check(String(new_state.get("team_role", "")) == "admin", "selected_chat_state_role", new_state)

	_check(not host.is_tool_visible_default("workspace.apply_patch"), "default_role_hides_write_fast_path")
	_check(host.is_tool_visible_default("scene.query"), "default_role_keeps_read_fast_path")
	# Team policy scopes agent chats, not the human operator: a bridge call with no
	# chat_id deliberately bypasses it (G296, so an external audit is not blocked by
	# a shipped preset). The denial path therefore has to be probed with a real chat
	# whose role set is still the default viewer.
	var viewer_chat: Dictionary = host.llm_new_chat("g148 viewer chat")
	_check(bool(viewer_chat.get("ok", false)), "viewer_chat_ok", viewer_chat)
	var viewer_chat_id := String(viewer_chat.get("chat_id", ""))
	var default_denied: Dictionary = host.call_tool_ex("", "workspace.apply_patch", { "patch": DENY_PATCH }, {
		"dry_run": false,
		"chat_id": viewer_chat_id,
	})
	_check(String(default_denied.get("code", "")) == "policy_denied", "default_session_denied", default_denied)

	var valid_text := FileAccess.get_file_as_string("res://.agent/team_policy.json")
	var file := FileAccess.open("res://.agent/team_policy.json", FileAccess.WRITE)
	_check(file != null, "policy_file_writable")
	if file != null:
		file.store_string("{ this is not json")
		file.close()
	var invalid_reload: Dictionary = host.team_policy_reload()
	_check(not bool(invalid_reload.get("ok", true)), "invalid_policy_reload_not_ok", invalid_reload)
	_check(String(invalid_reload.get("code", "")) == "invalid_policy", "invalid_policy_code", invalid_reload)
	_check(not bool(invalid_reload.get("valid", true)), "invalid_policy_not_valid", invalid_reload)
	_check(not host.team_policy_allows("admin", "scene.query"), "invalid_policy_fails_closed")
	var blocked_read: Dictionary = host.call_tool_ex(session_id, "scene.query", {}, {
		"dry_run": true,
		"chat_id": new_chat_id,
	})
	_check(String(blocked_read.get("code", "")) == "policy_denied", "invalid_policy_blocks_read", blocked_read)

	file = FileAccess.open("res://.agent/team_policy.json", FileAccess.WRITE)
	if file != null:
		file.store_string(valid_text)
		file.close()
	var restored: Dictionary = host.team_policy_reload()
	_check(bool(restored.get("ok", false)), "policy_restore_ok", restored)
	_check(bool(restored.get("valid", false)), "policy_restore_valid", restored)
	_check(host.team_policy_allows("viewer", "scene.query"), "policy_restore_allows_read")

	var ui_reload: Dictionary = host.ui_command({ "action": "reload_team_policy" })
	_check(bool(ui_reload.get("ok", false)), "ui_reload_ok", ui_reload)
	_check(String(ui_reload.get("code", "")) == "ok", "ui_reload_code", ui_reload)

	host.llm_select_chat(original_chat)
	host.llm_set_role(original_chat, "viewer")
	for i in range(10):
		await get_tree().process_frame
	var role_select := _find_control(EditorInterface.get_base_control(), "ChatRoleSelect") as OptionButton
	_check(role_select != null, "workbench_role_select_present")
	if role_select != null:
		_check(role_select.get_item_count() == 3, "workbench_role_select_count", role_select.get_item_count())
		var viewer_index := _find_role_index(role_select, "viewer")
		var editor_index := _find_role_index(role_select, "editor")
		_check(viewer_index >= 0, "workbench_role_viewer_item")
		_check(editor_index >= 0, "workbench_role_editor_item")
		_check(role_select.get_selected() == viewer_index, "workbench_role_selected_active", role_select.get_selected())
		if editor_index >= 0:
			role_select.select(editor_index)
			role_select.emit_signal("item_selected", editor_index)
			for i in range(5):
				await get_tree().process_frame
			_check(host.chat_team_role(original_chat) == "editor", "workbench_role_switch")
			host.llm_set_role(original_chat, "viewer")
		var role_status := _find_control(EditorInterface.get_base_control(), "ChatRoleStatus") as Label
		_check(role_status != null, "workbench_role_status_present")

	_finish(0)


func _finish(code: int) -> void:
	print("G148_FAILURES=", failures.size())
	print("G148_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(code if failures.is_empty() else 2)
