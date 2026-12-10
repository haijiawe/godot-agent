@tool
extends EditorPlugin

const DENY_PATCH := (
	"diff --git a/g149_denied.txt b/g149_denied.txt\n"
	+ "new file mode 100644\n"
	+ "--- /dev/null\n"
	+ "+++ b/g149_denied.txt\n"
	+ "@@ -0,0 +1,1 @@\n"
	+ "+G149_DENIED\n"
)

var failures: Array = []


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G149_PASS=", name)
	else:
		failures.append(name)
		print("G149_FAIL=", name, " ", JSON.stringify(detail))


func _tool_names_roles(host, session_id: String, roles: Array) -> Array:
	var names: Array = []
	for item in host.list_tools_for_roles(session_id, roles):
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


func _find_menu_index(popup: PopupMenu, role: String) -> int:
	for i in range(popup.get_item_count()):
		if String(popup.get_item_metadata(i)) == role:
			return i
	return -1


func _joined(roles: Array) -> String:
	var out := ""
	for role in roles:
		if not out.is_empty():
			out += " + "
		out += String(role)
	return out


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


func _wait_frames(count: int) -> void:
	for i in range(count):
		await get_tree().process_frame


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
	_check(int(policy.get("role_count", 0)) == 3, "policy_role_count", policy)

	var snapshot: Dictionary = host.get_snapshot()
	var session_id := String(snapshot.get("session_id", ""))
	_check(not session_id.is_empty(), "session_present", snapshot)

	var viewer_editor: Array = ["viewer", "editor"]
	_check(host.team_policy_allows_roles(viewer_editor, "scene.query"), "union_allows_read")
	_check(host.team_policy_allows_roles(viewer_editor, "workspace.batch"), "union_allows_editor_write")
	_check(not host.team_policy_allows_roles(viewer_editor, "workspace.apply_patch"), "union_deny_beats_allow")
	var viewer_admin: Array = ["viewer", "admin"]
	_check(host.team_policy_allows_roles(viewer_admin, "workspace.apply_patch"), "union_two_roles_can_unlock")
	var viewer_missing: Array = ["viewer", "missing-role"]
	_check(host.team_policy_allows_roles(viewer_missing, "scene.query"), "unknown_role_ignored")
	_check(not host.team_policy_allows_roles(viewer_missing, "workspace.apply_patch"), "unknown_role_keeps_deny")
	_check(host.team_policy_allows_roles([], "scene.query"), "empty_roles_fall_back_to_default_read")
	_check(not host.team_policy_allows_roles([], "workspace.apply_patch"), "empty_roles_fall_back_to_default_write")

	var union_tools := _tool_names_roles(host, session_id, viewer_editor)
	var admin_tools := _tool_names_roles(host, session_id, viewer_admin)
	_check(union_tools.has("scene.query"), "union_tool_list_has_read")
	_check(union_tools.has("workspace.batch"), "union_tool_list_has_editor_write")
	_check(not union_tools.has("workspace.apply_patch"), "union_tool_list_respects_deny")
	_check(admin_tools.has("workspace.apply_patch"), "admin_union_tool_list_has_patch")
	_check(admin_tools.size() > union_tools.size(), "admin_union_has_more_tools", {
		"admin": admin_tools.size(),
		"union": union_tools.size(),
	})

	var base_chat: Dictionary = host.llm_new_chat("g149 base")
	_check(bool(base_chat.get("ok", false)), "new_chat_ok", base_chat)
	var original_chat := String(base_chat.get("chat_id", ""))
	var default_roles: Array = base_chat.get("team_roles", [])
	_check(default_roles.size() == 1 and String(default_roles[0]) == "viewer", "new_chat_default_roles", base_chat)
	_check(String(base_chat.get("team_role", "")) == "viewer", "new_chat_legacy_role", base_chat)

	var empty_rejected: Dictionary = host.llm_set_roles(original_chat, [])
	_check(not bool(empty_rejected.get("ok", true)), "empty_roles_rejected", empty_rejected)
	var unknown_rejected: Dictionary = host.llm_set_roles(original_chat, ["viewer", "nope"])
	_check(not bool(unknown_rejected.get("ok", true)), "unknown_role_rejected", unknown_rejected)
	var numeric_rejected: Dictionary = host.llm_set_roles(original_chat, [1])
	_check(not bool(numeric_rejected.get("ok", true)), "non_string_role_rejected", numeric_rejected)
	var too_many: Array = ["viewer", "editor", "admin", "viewer", "editor", "admin", "viewer", "editor", "admin"]
	var too_many_result: Dictionary = host.llm_set_roles(original_chat, too_many)
	_check(not bool(too_many_result.get("ok", true)), "too_many_roles_rejected", too_many_result)

	var set_union: Dictionary = host.llm_set_roles(original_chat, ["viewer", "editor", "viewer"])
	_check(bool(set_union.get("ok", false)), "set_union_ok", set_union)
	var set_roles: Array = set_union.get("team_roles", [])
	_check(set_roles.size() == 2 and _joined(set_roles) == "viewer + editor", "set_union_dedup_order", set_union)
	var active_meta: Dictionary = host.llm_chats()
	var meta_chat: Dictionary = {}
	for chat in active_meta.get("chats", []):
		if String(chat.get("id", "")) == original_chat:
			meta_chat = chat
	var meta_roles: Array = meta_chat.get("roles", [])
	_check(meta_roles.size() == 2, "chat_meta_has_roles", meta_chat)
	_check(host.chat_team_roles(original_chat).size() == 2, "chat_team_roles_size")
	_check(host.chat_team_role(original_chat) == "viewer", "chat_team_role_is_first")

	var state: Dictionary = host.llm_state()
	var state_roles: Array = state.get("team_roles", [])
	_check(state_roles.size() == 2, "llm_state_team_roles", state)
	_check(String(state.get("team_role", "")) == "viewer", "llm_state_legacy_role", state)

	var reordered: Dictionary = host.llm_set_roles(original_chat, ["editor", "viewer"])
	_check(bool(reordered.get("ok", false)), "reorder_roles_ok", reordered)
	_check(host.chat_team_role(original_chat) == "editor", "reorder_first_role")
	host.llm_set_roles(original_chat, viewer_editor)

	var new_chat: Dictionary = host.llm_new_chat("g149 persist")
	var new_chat_id := String(new_chat.get("chat_id", ""))
	host.llm_set_roles(new_chat_id, ["admin", "viewer"])
	host.llm_select_chat(original_chat)
	host.llm_select_chat(new_chat_id)
	var persisted: Array = host.chat_team_roles(new_chat_id)
	_check(persisted.size() == 2 and _joined(persisted) == "admin + viewer", "roles_persist_across_select", persisted)
	host.llm_set_role(new_chat_id, "admin")
	_check(host.chat_team_roles(new_chat_id).size() == 1 \
			and String(host.chat_team_roles(new_chat_id)[0]) == "admin", "set_role_resets_to_single")

	var denied: Dictionary = host.call_tool_ex(session_id, "workspace.apply_patch", { "patch": DENY_PATCH }, {
		"dry_run": false,
		"chat_id": original_chat,
	})
	_check(String(denied.get("code", "")) == "policy_denied", "union_call_denied", denied)
	var denied_data: Dictionary = denied.get("data", {})
	var denied_roles: Array = denied_data.get("roles", [])
	_check(denied_roles.size() == 2, "deny_response_has_roles", denied)
	_check(not FileAccess.file_exists("res://g149_denied.txt"), "union_call_no_file")

	host.llm_set_roles(original_chat, ["viewer", "admin"])
	var needs_confirm: Dictionary = host.call_tool_ex(session_id, "workspace.apply_patch", { "patch": DENY_PATCH }, {
		"dry_run": false,
		"chat_id": original_chat,
	})
	_check(String(needs_confirm.get("code", "")) == "confirmation_required", "admin_union_reaches_confirmation", needs_confirm)

	var endpoint := _cmdline_value("--g149-endpoint=")
	_check(not endpoint.is_empty(), "llm_endpoint")
	var config: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"api_key": "g149-test-key",
		"model": "g149-mock",
		"max_steps": 4,
		"max_tokens": 512,
		"timeout_sec": 20.0,
		"auto_continue": true,
	})
	_check(bool(config.get("configured", false)), "llm_configured", config)
	host.llm_select_chat(original_chat)
	host.llm_reset()
	host.llm_set_roles(original_chat, ["viewer", "editor"])
	var ask: Dictionary = host.llm_ask("union policy write", "")
	_check(bool(ask.get("ok", false)), "llm_ask_ok", ask)
	var done: Dictionary = await _wait_for_phase(host, "done")
	_check(String(done.get("phase", "")) == "done", "llm_union_done", done)
	_check(String(done.get("assistant_text", "")).find("policy_denied_ok") >= 0, "llm_union_text", done)
	_check(not FileAccess.file_exists("res://g149_denied.txt"), "llm_union_no_file")
	var policy_tool := false
	for message in host.llm_history():
		if typeof(message) == TYPE_DICTIONARY and String(message.get("role", "")) == "tool" \
				and String(message.get("content", "")).find("policy_denied") >= 0:
			policy_tool = true
	_check(policy_tool, "llm_union_tool_closed")

	host.llm_select_chat(original_chat)
	host.llm_set_roles(original_chat, ["viewer"])
	await _wait_frames(10)
	var role_select := _find_control(EditorInterface.get_base_control(), "ChatRoleSelect") as OptionButton
	var roles_menu := _find_control(EditorInterface.get_base_control(), "ChatRolesMenu") as MenuButton
	var role_status := _find_control(EditorInterface.get_base_control(), "ChatRoleStatus") as Label
	_check(role_select != null, "workbench_role_select_present")
	_check(roles_menu != null, "workbench_roles_menu_present")
	_check(role_status != null, "workbench_role_status_present")
	if role_select == null or roles_menu == null or role_status == null:
		_finish(2)
		return
	_check(role_select.get_item_count() == 3, "workbench_role_select_count", role_select.get_item_count())
	_check(role_select.get_selected() == _find_role_index(role_select, "viewer"), "workbench_role_select_default")
	_check(roles_menu.get_popup().get_item_count() == 3, "workbench_roles_menu_count",
			roles_menu.get_popup().get_item_count())
	var viewer_menu := _find_menu_index(roles_menu.get_popup(), "viewer")
	var editor_menu := _find_menu_index(roles_menu.get_popup(), "editor")
	_check(viewer_menu >= 0, "workbench_roles_menu_viewer")
	_check(editor_menu >= 0, "workbench_roles_menu_editor")
	if viewer_menu >= 0:
		_check(roles_menu.get_popup().is_item_checked(viewer_menu), "workbench_roles_menu_checks_active")
	if editor_menu >= 0:
		roles_menu.get_popup().emit_signal("index_pressed", editor_menu)
		await _wait_frames(8)
		var after_add: Array = host.chat_team_roles(original_chat)
		_check(_joined(after_add) == "viewer + editor", "workbench_menu_add_role", after_add)
		_check(role_status.text.find("巡检员 + 编辑") >= 0, "workbench_status_union", role_status.text)
		_check(roles_menu.text.find("2") >= 0, "workbench_menu_shows_count", roles_menu.text)
		_check(roles_menu.get_popup().is_item_checked(editor_menu), "workbench_menu_editor_checked")
		if viewer_menu >= 0:
			roles_menu.get_popup().emit_signal("index_pressed", viewer_menu)
			await _wait_frames(8)
			var after_remove: Array = host.chat_team_roles(original_chat)
			_check(_joined(after_remove) == "editor", "workbench_menu_remove_role", after_remove)
			_check(roles_menu.get_popup().is_item_checked(editor_menu), "workbench_keep_last_checked")
			roles_menu.get_popup().emit_signal("index_pressed", editor_menu)
			await _wait_frames(8)
			var kept: Array = host.chat_team_roles(original_chat)
			_check(_joined(kept) == "editor", "workbench_keep_last_role", kept)
			_check(role_status.text.find("至少保留一个角色") >= 0, "workbench_keep_last_status", role_status.text)
		var editor_option := _find_role_index(role_select, "editor")
		if editor_option >= 0:
			role_select.select(editor_option)
			role_select.emit_signal("item_selected", editor_option)
			await _wait_frames(8)
			_check(host.chat_team_role(original_chat) == "editor", "workbench_single_select_resets")
			_check(host.chat_team_roles(original_chat).size() == 1, "workbench_single_select_size")

	var valid_text := FileAccess.get_file_as_string("res://.agent/team_policy.json")
	var file := FileAccess.open("res://.agent/team_policy.json", FileAccess.WRITE)
	_check(file != null, "policy_file_writable")
	if file != null:
		file.store_string("{ this is not json")
		file.close()
	var invalid_reload: Dictionary = host.team_policy_reload()
	_check(not bool(invalid_reload.get("ok", true)), "invalid_policy_reload_not_ok", invalid_reload)
	await _wait_frames(8)
	_check(roles_menu.disabled, "workbench_roles_menu_disabled_on_invalid")
	_check(role_status.text.find("全部拒绝") >= 0, "workbench_status_fail_closed", role_status.text)
	file = FileAccess.open("res://.agent/team_policy.json", FileAccess.WRITE)
	if file != null:
		file.store_string(valid_text)
		file.close()
	var restored: Dictionary = host.team_policy_reload()
	_check(bool(restored.get("ok", false)), "policy_restore_ok", restored)
	await _wait_frames(8)
	_check(not roles_menu.disabled, "workbench_roles_menu_reenabled")

	_finish(0)


func _finish(code: int) -> void:
	print("G149_FAILURES=", failures.size())
	print("G149_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(code if failures.is_empty() else 2)
