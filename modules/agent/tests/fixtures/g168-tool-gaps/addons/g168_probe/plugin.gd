@tool
extends EditorPlugin

# G168 acceptance probe: project.setting, shader.* and per-role tool scopes.
# Every call goes through AgentHost.call_tool_ex; write tools go through the
# real confirmation token exactly like the product path.

var failures: Array = []
var checks := 0
var probe_session_id := ""
var probe_chat_id := ""


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	checks += 1
	if condition:
		print("G168_PASS=", name)
	else:
		failures.append(name)
		print("G168_FAIL=", name, " ", JSON.stringify(detail))


func _cmdline_value(prefix: String) -> String:
	for arg in OS.get_cmdline_args():
		if arg.begins_with(prefix):
			return arg.substr(prefix.length())
	return ""


func _tool_names(host, session_id: String, roles: Array) -> Array:
	var names: Array = []
	for item in host.list_tools_for_roles(session_id, roles):
		if typeof(item) == TYPE_DICTIONARY:
			names.append(String(item.get("name", "")))
	return names


func _matches(tool: String, pattern: String) -> bool:
	if pattern == "*":
		return true
	if pattern.ends_with("*"):
		return tool.begins_with(pattern.substr(0, pattern.length() - 1))
	return tool == pattern


func _allowed(role: Dictionary, tool: String) -> bool:
	for pattern in role.get("deny", []):
		if _matches(tool, String(pattern)):
			return false
	for pattern in role.get("allow", []):
		if _matches(tool, String(pattern)):
			return true
	return false


func _find_role(policy: Dictionary, name: String) -> Dictionary:
	for role in policy.get("roles", []):
		if typeof(role) == TYPE_DICTIONARY and String(role.get("name", "")) == name:
			return role
	return {}


func _expect_tools(host, role: String, present: Array, absent: Array) -> void:
	var names := _tool_names(host, probe_session_id, [role])
	_check(names.size() > 0, role + "_nonempty", names.size())
	for name in present:
		_check(names.has(name), role + "_has_" + String(name), names)
	for name in absent:
		_check(not names.has(name), role + "_hides_" + String(name), names)


func _call(host, name: String, args: Dictionary, dry_run: bool, confirm: bool) -> Dictionary:
	var options := {"dry_run": dry_run, "chat_id": probe_chat_id}
	if confirm:
		var request: Dictionary = host.request_confirmation(probe_session_id, name, args, false)
		if not bool(request.get("ok", false)):
			_check(false, "confirm_request_" + name, request)
			return request
		var token := String(request.get("data", {}).get("token", ""))
		if token.is_empty():
			_check(false, "confirm_token_" + name, request)
			return request
		options["confirm_token"] = token
	var result: Dictionary = host.call_tool_ex(probe_session_id, name, args, options)
	return result


func _data(result: Dictionary) -> Dictionary:
	var data = result.get("data", {})
	return data if typeof(data) == TYPE_DICTIONARY else {}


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
	_check(bool(policy.get("valid", false)), "policy_valid", policy)
	_check(int(policy.get("role_count", 0)) == 25, "policy_role_count", policy)

	# Layered policy metadata: shared baseline, bundle refs and exclusive owner
	# tools must survive into team.roles, not only into the static C++ table.
	# Counts follow the live role table: the shared baseline, bundles and
	# allow-list grew after this probe was first written (asset lifecycle
	# bundles, workspace.diagnostics, resource relocation).
	# The numbers below used to be literals from the first policy shape (10 shared,
	# 24 bundles, 50 tools) and drifted every time the baseline or a bundle grew.
	# What the layered table must guarantee at any size is consistency: the counts
	# describe the lists they ship with, every shared tool is reachable through the
	# allow-list, and the build-up parts add up to the total.
	var art_role := _find_role(policy, "art")
	var art_shared: Array = Array(art_role.get("shared", []))
	var art_bundles: Array = Array(art_role.get("bundles", []))
	var art_allow: Array = Array(art_role.get("allow", []))
	var art_allow_count := int(art_role.get("allow_count", -1))
	_check(int(art_role.get("shared_count", -1)) == art_shared.size() and art_shared.size() > 0, "art_shared_count", art_role)
	var shared_reachable := true
	for shared_tool in art_shared:
		if not art_allow.has(shared_tool):
			shared_reachable = false
	_check(art_shared.size() > 0 and shared_reachable, "art_shared_list", art_role)
	_check(int(art_role.get("bundle_count", 0)) == art_bundles.size() and art_bundles.size() > 0, "art_bundle_count", art_role)
	_check(int(art_role.get("tool_count", 0)) == art_allow_count and art_allow_count == art_allow.size() and art_allow_count > art_shared.size(), "art_tool_count", art_role)
	_check(int(art_role.get("exclusive_count", 0)) == Array(art_role.get("exclusive", [])).size(), "art_exclusive_count", art_role)
	var orch_role := _find_role(policy, "orchestrator")
	_check(Array(orch_role.get("exclusive", [])).has("agent.spawn"), "orchestrator_exclusive_agent", orch_role)
	_check(int(orch_role.get("exclusive_count", 0)) == Array(orch_role.get("exclusive", [])).size() and Array(orch_role.get("exclusive", [])).size() > 0, "orchestrator_exclusive_count", orch_role)

	var snapshot: Dictionary = host.get_snapshot()
	probe_session_id = String(snapshot.get("session_id", ""))
	probe_chat_id = String(host.llm_chats().get("active_id", ""))
	_check(not probe_session_id.is_empty(), "session_present", snapshot)
	_check(not probe_chat_id.is_empty(), "chat_present")
	if probe_session_id.is_empty() or probe_chat_id.is_empty():
		_finish(2)
		return
	var set_roles: Dictionary = host.llm_set_roles(probe_chat_id, ["godot"])
	_check(bool(set_roles.get("ok", false)), "godot_roles_ok", set_roles)

	# 1. The new tools are in the job scopes that need them.
	_expect_tools(host, "art", ["shader.query", "shader.validate", "shader.mutate"], [])
	_expect_tools(host, "vfx", ["shader.query", "shader.validate", "shader.mutate"], [])
	_expect_tools(host, "tech-art", ["shader.query", "shader.validate", "shader.mutate"], [])
	_expect_tools(host, "ui", ["project.setting"], [])
	_expect_tools(host, "godot", [
		"scene.query", "scene.mutate", "scene.create", "scene.save", "scene.open",
	], [])
	_expect_tools(host, "animation", [
		"scene.mutate", "resource.mutate", "resource.save", "skeleton.mutate",
	], [])

	# 2. Every visible tool is inside that job's allow/deny scope. This is the
	# quota-saving contract: children never receive the full 128-tool surface.
	var all_names: Array = []
	for item in host.list_tools():
		if typeof(item) == TYPE_DICTIONARY:
			all_names.append(String(item.get("name", "")))
	_check(all_names.size() >= 120, "all_tools_present", all_names.size())
	var scope_ok := true
	var scope_smaller := true
	var role_counts := {}
	for role in policy.get("roles", []):
		if typeof(role) != TYPE_DICTIONARY:
			scope_ok = false
			continue
		var role_name := String(role.get("name", ""))
		if role_name == "admin" or role_name == "orchestrator":
			continue
		var visible := _tool_names(host, probe_session_id, [role_name])
		role_counts[role_name] = visible.size()
		if visible.size() <= 0 or visible.size() >= all_names.size():
			scope_smaller = false
		for tool_name in visible:
			if not _allowed(role, String(tool_name)):
				scope_ok = false
				print("G168_SCOPE_EXTRA=", role_name, ":", tool_name)
	print("G168_ROLE_COUNTS=", JSON.stringify(role_counts))
	_check(scope_ok, "role_scope_subset", scope_ok)
	_check(scope_smaller, "role_scope_smaller_than_all", scope_smaller)

	# 3. project.setting: dry-run, confirmation, persistence and read-back.
	var setting_name := "application/config/description"
	var setting_value := "G168 tool-gap acceptance"
	var setting_args := {
		"setting": setting_name,
		"value": {"type": "string", "value": setting_value},
		"save": true,
	}
	var setting_dry := _call(host, "project.setting", setting_args, true, false)
	_check(bool(setting_dry.get("ok", false)), "project_setting_dry_ok", setting_dry)
	_check(bool(_data(setting_dry).get("would_set", false)), "project_setting_dry_would_set", _data(setting_dry))

	var setting_write := _call(host, "project.setting", setting_args, false, true)
	_check(bool(setting_write.get("ok", false)), "project_setting_write_ok", setting_write)
	_check(bool(_data(setting_write).get("saved", false)), "project_setting_saved", _data(setting_write))
	_check(String(_data(setting_write).get("after", "")) == setting_value, "project_setting_after", _data(setting_write))

	var setting_query := _call(host, "project.query", {
		"include_settings": true,
		"setting_prefix": setting_name,
		"setting_limit": 8,
	}, true, false)
	_check(bool(setting_query.get("ok", false)), "project_query_settings_ok", setting_query)
	var found_setting := false
	for item in _data(setting_query).get("settings", []):
		if typeof(item) == TYPE_DICTIONARY and String(item.get("name", "")) == setting_name and String(item.get("value", "")) == setting_value:
			found_setting = true
	_check(found_setting, "project_query_settings_readback", _data(setting_query))

	var forbidden := _call(host, "project.setting", {
		"setting": "autoload/G168Forbidden",
		"value": {"type": "string", "value": "res://main.tscn"},
	}, true, false)
	_check(not bool(forbidden.get("ok", false)), "project_setting_rejects_autoload", forbidden)
	_check(String(forbidden.get("code", "")) == "invalid_params", "project_setting_rejects_autoload_code", forbidden)

	var project_text := FileAccess.get_file_as_string("res://project.godot")
	_check(project_text.contains("config/description=") and project_text.contains(setting_value), "project_godot_persisted", project_text)

	# 4. shader.validate: valid code, front-end error, and include mode.
	var art_roles: Dictionary = host.llm_set_roles(probe_chat_id, ["art"])
	_check(bool(art_roles.get("ok", false)), "art_roles_ok", art_roles)
	var shader_code := "shader_type canvas_item;\nuniform vec4 tint : source_color;\nvoid fragment() { COLOR = tint; }\n"
	var valid_result := _call(host, "shader.validate", {"code": shader_code}, true, false)
	_check(bool(valid_result.get("ok", false)), "shader_validate_valid_ok", valid_result)
	_check(bool(_data(valid_result).get("valid", false)), "shader_validate_valid_flag", _data(valid_result))
	_check(String(_data(valid_result).get("shader_type", "")) == "canvas_item", "shader_validate_type", _data(valid_result))

	var invalid_code := "shader_type canvas_item;\nvoid fragment() { COLOR = missing_symbol; }\n"
	var invalid_result := _call(host, "shader.validate", {"code": invalid_code}, true, false)
	_check(not bool(invalid_result.get("ok", false)), "shader_validate_invalid_rejected", invalid_result)
	_check(String(invalid_result.get("code", "")) == "invalid_shader", "shader_validate_invalid_code", invalid_result)
	_check(int(_data(invalid_result).get("error_line", 0)) > 0, "shader_validate_error_line", _data(invalid_result))

	var include_code := "float wave(vec2 uv) { return sin(uv.x); }\n"
	var include_valid := _call(host, "shader.validate", {"code": include_code, "is_include": true}, true, false)
	_check(bool(include_valid.get("ok", false)), "shader_validate_include_ok", include_valid)

	# 5. shader.mutate: dry-run, confirmation, persistence, query and overwrite guard.
	var shader_path := "res://g168_out/tint.gdshader"
	var create_args := {"action": "create", "path": shader_path, "code": shader_code, "validate": true}
	var create_dry := _call(host, "shader.mutate", create_args, true, false)
	_check(bool(create_dry.get("ok", false)), "shader_create_dry_ok", create_dry)
	_check(bool(_data(create_dry).get("would_write", false)), "shader_create_dry_would_write", _data(create_dry))

	var create_write := _call(host, "shader.mutate", create_args, false, true)
	_check(bool(create_write.get("ok", false)), "shader_create_write_ok", create_write)
	_check(bool(_data(create_write).get("saved", false)), "shader_create_saved", _data(create_write))
	_check(bool(_data(create_write).get("read_back_matches", false)), "shader_create_readback", _data(create_write))
	_check(FileAccess.file_exists(shader_path), "shader_file_exists", shader_path)

	var duplicate := _call(host, "shader.mutate", create_args, true, false)
	_check(not bool(duplicate.get("ok", false)), "shader_create_no_overwrite", duplicate)
	_check(String(duplicate.get("code", "")) == "precondition_failed", "shader_create_no_overwrite_code", duplicate)

	var query_shader := _call(host, "shader.query", {
		"path": shader_path, "include_code": true, "include_uniforms": true,
	}, true, false)
	_check(bool(query_shader.get("ok", false)), "shader_query_ok", query_shader)
	_check(String(_data(query_shader).get("shader_type", "")) == "canvas_item", "shader_query_type", _data(query_shader))
	_check(int(_data(query_shader).get("uniform_count", 0)) >= 1, "shader_query_uniforms", _data(query_shader))
	_check(String(_data(query_shader).get("code", "")) == shader_code, "shader_query_code", _data(query_shader))

	var shader_code_v2 := "shader_type canvas_item;\nuniform vec4 tint : source_color;\nuniform float strength = 1.0;\nvoid fragment() { COLOR = tint * strength; }\n"
	var save_args := {"action": "save", "path": shader_path, "code": shader_code_v2, "validate": true}
	var save_write := _call(host, "shader.mutate", save_args, false, true)
	_check(bool(save_write.get("ok", false)), "shader_save_write_ok", save_write)
	var query_v2 := _call(host, "shader.query", {"path": shader_path}, true, false)
	_check(int(_data(query_v2).get("uniform_count", 0)) >= 2, "shader_save_uniform_added", _data(query_v2))

	var bad_mutate := _call(host, "shader.mutate", {
		"action": "save", "path": shader_path, "code": invalid_code, "validate": true,
	}, true, false)
	_check(not bool(bad_mutate.get("ok", false)), "shader_mutate_invalid_rejected", bad_mutate)
	_check(String(bad_mutate.get("code", "")) == "invalid_shader", "shader_mutate_invalid_code", bad_mutate)

	# 6. Shader includes are separate resources and validate in include mode.
	var include_path := "res://g168_out/wave.gdshaderinc"
	var include_args := {"action": "create", "path": include_path, "code": include_code, "validate": true}
	var include_write := _call(host, "shader.mutate", include_args, false, true)
	_check(bool(include_write.get("ok", false)), "shader_include_write_ok", include_write)
	var include_query := _call(host, "shader.query", {"path": include_path, "include_code": true}, true, false)
	_check(bool(include_query.get("ok", false)), "shader_include_query_ok", include_query)
	_check(bool(_data(include_query).get("include", false)), "shader_include_flag", _data(include_query))

	_finish(0 if failures.is_empty() else 2)


func _finish(code: int) -> void:
	print("G168_CHECKS=", checks)
	print("G168_FAILURES=", failures.size())
	print("G168_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(code)
