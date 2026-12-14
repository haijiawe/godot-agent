@tool
extends EditorPlugin

var host
var failures: Array = []

func _enter_tree() -> void:
	if OS.get_cmdline_args().has("--agent-frame-smoke"):
		return
	call_deferred("_run")

func _emit(name: String, value: Variant) -> void:
	print("G1_", name, "=", JSON.stringify(value))

func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G1_PASS=", name)
	else:
		failures.append(name)
		print("G1_FAIL=", name, " ", JSON.stringify(detail))

func _call(session_id: String, tool: String, args: Dictionary = {}, options: Dictionary = {}) -> Dictionary:
	return host.call_tool_ex(session_id, tool, args, options)

func _has_tool(tools: Array, name: String) -> bool:
	for item in tools:
		if String(Dictionary(item).get("name", "")) == name:
			return true
	return false

func _tool_names(tools: Array) -> Array:
	var out: Array = []
	for item in tools:
		out.append(String(Dictionary(item).get("name", "")))
	return out

func _has_capability(session: Dictionary, capability: String) -> bool:
	var caps: Array = session.get("capabilities", [])
	return caps.has(capability)

func _unique_strings(items: Array) -> bool:
	var seen := {}
	for item in items:
		var key := String(item)
		if seen.has(key):
			return false
		seen[key] = true
	return true

func _capability_shaped(items: Array) -> bool:
	for item in items:
		var text := String(item)
		if text.is_empty() or text != text.to_lower() or text.contains(" "):
			return false
	return true

func _caps_subset(subset: Array, superset: Array) -> bool:
	for item in subset:
		if not superset.has(item):
			return false
	return true

func _remove(path: String) -> void:
	var dir := DirAccess.open("res://")
	if dir != null:
		dir.remove(path)

func _run() -> void:
	var fs = EditorInterface.get_resource_filesystem()
	var waited := 0
	while fs != null and fs.is_scanning() and waited < 600:
		await get_tree().process_frame
		waited += 1
	for i in range(30):
		await get_tree().process_frame

	host = Engine.get_singleton("AgentHost")
	_check(host != null, "singleton_present")
	if host == null:
		print("G1_FAILURES=1")
		get_tree().quit(2)
		return

	var snapshot: Dictionary = host.get_snapshot()
	var default_sid := String(snapshot.get("session_id", ""))
	var default_caps: Array = snapshot.get("capability_names", [])
	var default_tools: Array = snapshot.get("tools", [])
	_check(default_sid != "", "default_session_exists", snapshot)
	_check(String(snapshot.get("tier", "")) == "danger", "default_tier_danger", snapshot)
	# The capability set grows every time a tool is added, so the exact count is not
	# the invariant. What must hold: the list is a well formed set (non-empty,
	# unique, identifier shaped), and the tiers stack monotonically (checked below
	# against the real sessions).
	_check(default_caps.size() > 0 and _unique_strings(default_caps) and _capability_shaped(default_caps), "default_capability_count", default_caps)
	_check(_has_tool(default_tools, "probe.reenter_write") and _has_tool(default_tools, "probe.requires_git"), "contract_probe_tools_registered", _tool_names(default_tools))

	var default_session: Dictionary = host.get_session(default_sid)
	_check(bool(default_session.get("default", false)), "default_flag", default_session)
	_check(int(default_session.get("max_tier", 0)) == 3, "default_max_tier", default_session)
	_check(String(default_session.get("mode", "")) == "headless", "headless_session_mode", default_session)

	var read_session_result: Dictionary = host.create_session("read-only")
	var read_sid := String(read_session_result.get("id", ""))
	var write_session_result: Dictionary = host.create_session("write")
	var write_sid := String(write_session_result.get("id", ""))
	var danger_session_result: Dictionary = host.create_session("danger")
	var danger_sid := String(danger_session_result.get("id", ""))
	var full_session_result: Dictionary = host.create_session("full")
	var full_sid := String(full_session_result.get("id", ""))
	var cancel_session_result: Dictionary = host.create_session("danger")
	var cancel_sid := String(cancel_session_result.get("id", ""))
	var runtime_session_result: Dictionary = host.create_session("danger")
	var runtime_sid := String(runtime_session_result.get("id", ""))

	_check(read_sid != "" and write_sid != "" and danger_sid != "" and full_sid != "", "sessions_created", {
		"read": read_session_result,
		"write": write_session_result,
		"danger": danger_session_result,
		"full": full_session_result,
	})
	_check(bool(full_session_result.get("capped", false)), "full_session_capped_at_host_tier", full_session_result)
	_check(int(full_session_result.get("max_tier", 0)) == 3, "full_session_max_tier_three", full_session_result)
	_check(host.create_session("nope").get("code", "") == "invalid_params", "invalid_session_tier")

	var read_tools: Array = host.list_tools_for_session(read_sid)
	var write_tools: Array = host.list_tools_for_session(write_sid)
	var danger_tools: Array = host.list_tools_for_session(danger_sid)
	_check(read_tools.size() >= 38, "read_only_tool_count", _tool_names(read_tools))
	_check(write_tools.size() > read_tools.size(), "write_tool_count", _tool_names(write_tools))
	_check(danger_tools.size() > write_tools.size() and danger_tools.size() == default_tools.size(), "danger_tool_count", _tool_names(danger_tools))
	_check(_has_tool(read_tools, "scene.open"), "read_only_has_scene_open", _tool_names(read_tools))
	_check(not _has_tool(read_tools, "scene.save"), "read_only_hides_scene_save", _tool_names(read_tools))
	_check(_has_tool(write_tools, "scene.save"), "write_has_scene_save", _tool_names(write_tools))
	_check(_has_tool(danger_tools, "scene.open") and _has_tool(danger_tools, "scene.save"), "danger_has_scene_io", _tool_names(danger_tools))
	_check(not _has_tool(read_tools, "workspace.apply_patch"), "read_only_hides_patch", _tool_names(read_tools))
	_check(not _has_tool(write_tools, "runtime.run"), "write_hides_runtime", _tool_names(write_tools))
	_check(_has_tool(danger_tools, "runtime.run"), "danger_shows_runtime", _tool_names(danger_tools))

	# Capability tiers must stack: read-only is the smallest set, write adds to it,
	# danger adds again. This replaces the old "capability count == 12" literal.
	var read_caps: Array = Array(host.get_session(read_sid).get("capabilities", []))
	var write_caps: Array = Array(host.get_session(write_sid).get("capabilities", []))
	var danger_caps: Array = Array(host.get_session(danger_sid).get("capabilities", []))
	_check(_caps_subset(read_caps, write_caps) and _caps_subset(write_caps, danger_caps) and read_caps.size() < write_caps.size() and write_caps.size() <= danger_caps.size(), "capability_tiers_monotonic", {
		"read": read_caps.size(),
		"write": write_caps.size(),
		"danger": danger_caps.size(),
	})

	var read_result: Dictionary = _call(read_sid, "workspace.read", {"path": "project.godot"}, {"dry_run": false})
	_check(read_result.get("code", "") == "ok", "read_only_can_read", read_result)

	var hidden_patch: Dictionary = _call(read_sid, "workspace.apply_patch", {"patch": "x", "dry_run": false}, {"dry_run": false})
	_check(hidden_patch.get("code", "") == "not_visible", "read_only_patch_not_visible", hidden_patch)
	_check(String(hidden_patch.get("data", {}).get("capability", "")) == "workspace.write", "hidden_patch_reports_capability", hidden_patch)

	var hidden_runtime: Dictionary = _call(write_sid, "runtime.run", {"action": "query"}, {"dry_run": false})
	_check(hidden_runtime.get("code", "") == "not_visible", "write_runtime_not_visible", hidden_runtime)

	# requires[]: probe.requires_git needs workspace.read + git.write. A write
	# session has the main capability but not the extra one, so it must be hidden.
	_check(not _has_tool(write_tools, "probe.requires_git"), "requires_git_hidden_in_write", _tool_names(write_tools))
	_check(_has_tool(danger_tools, "probe.requires_git"), "requires_git_visible_in_danger", _tool_names(danger_tools))
	var requires_hidden: Dictionary = _call(write_sid, "probe.requires_git", {}, {"dry_run": false})
	_check(requires_hidden.get("code", "") == "not_visible", "requires_git_call_not_visible", requires_hidden)
	var requires_ok: Dictionary = _call(danger_sid, "probe.requires_git", {}, {"dry_run": false})
	_check(requires_ok.get("code", "") == "ok", "requires_git_call_ok", requires_ok)

	# Serial write lock: probe.reenter_write holds the lock, then calls itself.
	# The nested call must be rejected with busy, and the outer call must release it.
	var busy_result: Dictionary = _call(write_sid, "probe.reenter_write", {}, {"dry_run": false})
	_check(busy_result.get("code", "") == "busy", "reentrant_write_busy", busy_result)
	_check(String(busy_result.get("data", {}).get("inner_code", "")) == "busy", "reentrant_inner_busy", busy_result)
	var write_session_after_busy: Dictionary = host.get_session(write_sid)
	_check(bool(write_session_after_busy.get("write_active", true)) == false, "write_lock_released", write_session_after_busy)

	# Confirmation gate and dry run.
	_remove("g1_target.txt")
	var patch := FileAccess.get_file_as_string("res://g1_create.patch")
	var args := {"patch": patch, "dry_run": false}
	var dry_result: Dictionary = _call(write_sid, "workspace.apply_patch", {"patch": patch}, {"dry_run": true})
	_check(dry_result.get("code", "") == "ok", "dry_run_ok", dry_result)
	_check(bool(dry_result.get("data", {}).get("applied", true)) == false, "dry_run_not_applied", dry_result)
	_check(not FileAccess.file_exists("res://g1_target.txt"), "dry_run_no_file")

	var no_token: Dictionary = _call(write_sid, "workspace.apply_patch", args, {"dry_run": false})
	_check(no_token.get("code", "") == "confirmation_required", "confirmation_required_without_token", no_token)
	_check(not FileAccess.file_exists("res://g1_target.txt"), "no_token_no_write")

	var confirm_request: Dictionary = host.request_confirmation(write_sid, "workspace.apply_patch", args, false)
	var token := String(confirm_request.get("data", {}).get("token", ""))
	_check(confirm_request.get("code", "") == "ok" and token.begins_with("cfm-"), "confirmation_token_issued", confirm_request)
	_check(int(confirm_request.get("data", {}).get("expires_in_ms", 0)) == 60000, "confirmation_ttl", confirm_request)
	_check(String(confirm_request.get("data", {}).get("args_sha256", "")).length() == 64, "confirmation_digest", confirm_request)

	var wrong_args := {"patch": patch + "\n# tampered\n", "dry_run": false}
	var mismatch: Dictionary = _call(write_sid, "workspace.apply_patch", wrong_args, {"dry_run": false, "confirm_token": token})
	_check(mismatch.get("code", "") == "unknown_token", "confirmation_args_mismatch", mismatch)
	_check(not FileAccess.file_exists("res://g1_target.txt"), "mismatch_no_write")

	var applied: Dictionary = _call(write_sid, "workspace.apply_patch", args, {"dry_run": false, "confirm_token": token})
	_check(applied.get("code", "") == "ok" and bool(applied.get("data", {}).get("applied", false)), "confirmation_applies", applied)
	_check(FileAccess.file_exists("res://g1_target.txt"), "confirmation_wrote_file")
	var sha_after_apply := FileAccess.get_sha256("res://g1_target.txt")

	var reused: Dictionary = _call(write_sid, "workspace.apply_patch", args, {"dry_run": false, "confirm_token": token})
	_check(reused.get("code", "") == "unknown_token", "token_single_use", reused)
	_check(FileAccess.get_sha256("res://g1_target.txt") == sha_after_apply, "token_reuse_no_write")

	var dry_confirm: Dictionary = host.request_confirmation(write_sid, "workspace.apply_patch", args, true)
	_check(dry_confirm.get("code", "") == "precondition_failed", "confirmation_not_for_dry_run", dry_confirm)

	# Token is bound to one session. A wrong-session attempt must not consume it.
	_remove("g1_bind.txt")
	var bind_patch := "diff --git a/g1_bind.txt b/g1_bind.txt\nnew file mode 100644\n--- /dev/null\n+++ b/g1_bind.txt\n@@ -0,0 +1,1 @@\n+bind\n"
	var bind_args := {"patch": bind_patch, "dry_run": false}
	var bind_request: Dictionary = host.request_confirmation(write_sid, "workspace.apply_patch", bind_args, false)
	var bind_token := String(bind_request.get("data", {}).get("token", ""))
	var wrong_session: Dictionary = _call(danger_sid, "workspace.apply_patch", bind_args, {"dry_run": false, "confirm_token": bind_token})
	_check(wrong_session.get("code", "") == "unknown_token", "token_bound_to_session", wrong_session)
	var bind_applied: Dictionary = _call(write_sid, "workspace.apply_patch", bind_args, {"dry_run": false, "confirm_token": bind_token})
	_check(bind_applied.get("code", "") == "ok" and bool(bind_applied.get("data", {}).get("applied", false)), "token_survives_wrong_session", bind_applied)
	_remove("g1_bind.txt")

	# Parameter errors carry expected/got.
	var unknown_arg: Dictionary = _call(read_sid, "workspace.read", {"path": "project.godot", "bogus": true}, {"dry_run": false})
	_check(unknown_arg.get("code", "") == "invalid_params", "unknown_arg_invalid_params", unknown_arg)
	_check(String(unknown_arg.get("data", {}).get("param", "")) == "bogus", "unknown_arg_param", unknown_arg)
	_check(String(unknown_arg.get("data", {}).get("expected", "")) == "known argument", "unknown_arg_expected", unknown_arg)
	_check(String(unknown_arg.get("data", {}).get("got", "")) == "bogus", "unknown_arg_got", unknown_arg)

	var bad_type: Dictionary = _call(read_sid, "workspace.read", {"path": 123}, {"dry_run": false})
	_check(bad_type.get("code", "") == "invalid_params", "bad_type_invalid_params", bad_type)
	_check(String(bad_type.get("data", {}).get("param", "")) == "path", "bad_type_param", bad_type)
	_check(String(bad_type.get("data", {}).get("expected", "")) == "string", "bad_type_expected", bad_type)
	_check(String(bad_type.get("data", {}).get("got", "")) == "int", "bad_type_got", bad_type)

	# Soft timeout: a 1 MB patch started before the deadline, finishes after it.
	var big_lines := 20000
	var big_chunks := PackedStringArray()
	big_chunks.append("diff --git a/g1_big.txt b/g1_big.txt\nnew file mode 100644\n--- /dev/null\n+++ b/g1_big.txt\n@@ -0,0 +1,%d @@" % big_lines)
	for i in range(big_lines):
		big_chunks.append("+" + "y".repeat(50))
	var big_patch := "\n".join(big_chunks) + "\n"
	_remove("g1_big.txt")
	var big_args := {"patch": big_patch, "dry_run": false}
	var big_request: Dictionary = host.request_confirmation(write_sid, "workspace.apply_patch", big_args, false)
	var big_token := String(big_request.get("data", {}).get("token", ""))
	var timed: Dictionary = _call(write_sid, "workspace.apply_patch", big_args, {"dry_run": false, "confirm_token": big_token, "timeout_ms": 1})
	_check(timed.get("code", "") == "timeout", "soft_timeout_code", {"code": timed.get("code"), "data_keys": timed.get("data", {}).keys()})
	_check(bool(timed.get("data", {}).get("completed", false)), "soft_timeout_completed", timed)
	_check(bool(timed.get("data", {}).get("result", {}).get("ok", false)), "soft_timeout_keeps_result", timed)
	_check(FileAccess.file_exists("res://g1_big.txt"), "soft_timeout_side_effect_reported")
	_remove("g1_big.txt")

	# Audit ring entry is addressable by call_id.
	var applied_call_id := String(applied.get("call_id", ""))
	var audit: Dictionary = host.get_call(applied_call_id)
	_check(audit.get("code", "") == "ok", "audit_found", audit)
	var audit_data: Dictionary = audit.get("data", {})
	_check(String(audit_data.get("tool", "")) == "workspace.apply_patch", "audit_tool", audit_data)
	_check(String(audit_data.get("session_id", "")) == write_sid, "audit_session", audit_data)
	_check(String(audit_data.get("args_sha256", "")).length() == 64, "audit_digest", audit_data)
	_check(audit_data.has("ok") and audit_data.has("code") and audit_data.has("elapsed_ms") and audit_data.has("undo_seq") and audit_data.has("at_ms"), "audit_fields", audit_data)
	_check(host.get_call("call-does-not-exist").get("code", "") == "not_found", "audit_unknown")

	# Session close and default protection.
	_check(host.close_session(full_sid).get("code", "") == "ok", "close_session")
	_check(host.get_session(full_sid).get("code", "") == "not_found", "closed_session_gone")
	_check(host.close_session(default_sid).get("code", "") == "precondition_failed", "cannot_close_default")

	# Cancellation: no new tool starts, and runtime runs owned by the session stop.
	var cancel_ack: Dictionary = host.cancel_session(cancel_sid, "probe cancel")
	_check(cancel_ack.get("code", "") == "ok", "cancel_ack", cancel_ack)
	_check(bool(host.get_session(cancel_sid).get("cancelled", false)), "session_cancelled")
	var calls_before_cancel := int(host.get_snapshot().get("call_count", 0))
	var cancelled_call: Dictionary = _call(cancel_sid, "workspace.read", {"path": "project.godot"}, {"dry_run": false})
	_check(cancelled_call.get("code", "") == "cancelled", "cancelled_call_code", cancelled_call)
	_check(bool(cancelled_call.get("data", {}).get("started", true)) == false, "cancelled_before_start", cancelled_call)
	_check(int(host.get_snapshot().get("call_count", -1)) == calls_before_cancel, "cancelled_no_call_slot")

	var run_start: Dictionary = _call(runtime_sid, "runtime.run", {"action": "start", "scene": "res://game.tscn", "ready_marker": "g1_ready", "timeout_ms": 15000}, {"dry_run": false})
	var run_id := String(run_start.get("data", {}).get("run_id", ""))
	var run_pid := int(run_start.get("data", {}).get("pid", 0))
	_emit("RUN_PID", run_pid)
	_check(run_start.get("code", "") == "ok" and run_id != "", "runtime_start", run_start)
	var ready_seen := false
	for i in range(60):
		if run_id == "":
			break
		await get_tree().process_frame
		var query: Dictionary = _call(runtime_sid, "runtime.run", {"action": "query", "run_id": run_id}, {"dry_run": false})
		var status := String(query.get("data", {}).get("status", ""))
		if status == "ready":
			ready_seen = true
			break
		if status == "exited" or status == "timeout":
			break
	_check(ready_seen, "runtime_ready_before_cancel", {"run_id": run_id, "pid": run_pid, "snapshot": host.get_snapshot().get("runtime", {})})

	var runtime_cancel: Dictionary = host.cancel_session(runtime_sid, "probe runtime cancel")
	_check(runtime_cancel.get("code", "") == "ok", "runtime_session_cancel_ack", runtime_cancel)
	var stopped := false
	for i in range(60):
		if run_id == "":
			break
		await get_tree().process_frame
		var query: Dictionary = _call(default_sid, "runtime.run", {"action": "query", "run_id": run_id}, {"dry_run": false})
		var status := String(query.get("data", {}).get("status", ""))
		if status == "stopped" or status == "exited":
			stopped = true
			break
	_check(stopped, "runtime_stopped_by_session_cancel", {"run_id": run_id, "snapshot": host.get_snapshot().get("runtime", {})})
	if run_pid > 0:
		var alive := true
		for i in range(30):
			alive = OS.is_process_running(run_pid)
			if not alive:
				break
			await get_tree().process_frame
		_check(not alive, "runtime_pid_gone_after_cancel", {"pid": run_pid})

	_check(bool(host.get_session(runtime_sid).get("cancelled", false)), "runtime_session_cancelled")
	_check(bool(host.get_session(runtime_sid).get("write_active", true)) == false, "runtime_session_no_write_lock")

	print("G1_FAILURES=", failures.size(), " ", JSON.stringify(failures))
	get_tree().quit(0 if failures.is_empty() else 1)
