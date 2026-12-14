@tool
extends EditorPlugin

# G275 acceptance probe: an agent write to project.godot must leave the running
# editor's in-memory ProjectSettings in sync, so the next "files modified outside
# Godot" scan has nothing to report and the modal never appears.
# The write goes through the product path: workspace.write stages, changes.keep
# writes to disk (atomic replace), and the module re-imports the settings.

var failures: Array = []
var checks := 0
var session_id := ""
var chat_id := ""

const PROJECT_FILE := "res://project.godot"


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	checks += 1
	if condition:
		print("G275_PASS=", name)
	else:
		failures.append(name)
		print("G275_FAIL=", name, " ", JSON.stringify(detail))


func _call(host, name: String, args: Dictionary, confirm: bool) -> Dictionary:
	var options := {"dry_run": false, "chat_id": chat_id}
	if confirm:
		var request: Dictionary = host.request_confirmation(session_id, name, args, false)
		if not bool(request.get("ok", false)):
			return {"ok": false, "error": "confirm_request", "data": request}
		var token := String(request.get("data", {}).get("token", ""))
		options["confirm_token"] = token
	var result: Dictionary = host.call_tool_ex(session_id, name, args, options)
	return result


func _finish(code: int) -> void:
	print("G275_CHECKS=", checks)
	print("G275_FAILURES=", failures.size())
	print("G275_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(code)


func _enter_tree() -> void:
	call_deferred("_run")


func _write_settings(host, value: String, label: String) -> void:
	var absolute := ProjectSettings.globalize_path(PROJECT_FILE)
	var text := FileAccess.get_file_as_string(absolute)
	_check(not text.is_empty(), "read_project_file_" + label)
	var content := text
	# Replace whatever this probe wrote last time, then append the new marker.
	var section_start := content.find("[g275]")
	if section_start >= 0:
		content = content.substr(0, section_start)
	if not content.ends_with("\n"):
		content += "\n"
	content += "\n[g275]\n\nprobe_value=\"" + value + "\"\n"

	var staged: Dictionary = _call(host, "workspace.write", {"path": PROJECT_FILE, "content": content, "overwrite": true}, true)
	_check(bool(staged.get("ok", false)), "write_ok_" + label, staged)
	var stage_data: Dictionary = staged.get("data", {}) if typeof(staged.get("data", {})) == TYPE_DICTIONARY else {}
	var reported_staged := bool(stage_data.get("staged", false))
	var reported_written := bool(stage_data.get("written", false))
	# Depending on the session's review mode the write lands immediately or waits
	# in the overlay; both are real product paths, so accept either and only keep
	# when something was actually staged.
	_check(reported_staged or reported_written, "write_landed_" + label, staged)
	if reported_staged:
		var kept: Dictionary = _call(host, "changes.keep", {}, true)
		_check(bool(kept.get("ok", false)), "keep_ok_" + label, kept)

	var on_disk := FileAccess.get_file_as_string(absolute)
	_check(on_disk.contains("probe_value=\"" + value + "\""), "disk_has_value_" + label, {})
	_check(String(ProjectSettings.get_setting("g275/probe_value", "")) == value, "memory_in_sync_" + label, {
		"expected": value,
		"actual": String(ProjectSettings.get_setting("g275/probe_value", "<unset>")),
	})


func _run() -> void:
	var fs = EditorInterface.get_resource_filesystem()
	var waited := 0
	while fs != null and fs.is_scanning() and waited < 600:
		await get_tree().process_frame
		waited += 1
	for i in range(15):
		await get_tree().process_frame

	var host = Engine.get_singleton("AgentHost")
	_check(host != null, "host_present")
	if host == null:
		_finish(2)
		return

	var snapshot: Dictionary = host.get_snapshot()
	session_id = String(snapshot.get("session_id", ""))
	chat_id = String(host.llm_chats().get("active_id", ""))
	_check(not session_id.is_empty() and not chat_id.is_empty(), "session_present", snapshot)
	if session_id.is_empty() or chat_id.is_empty():
		_finish(2)
		return
	host.llm_set_roles(chat_id, ["godot"])

	# Round 1: the settings key must exist right after the write lands.
	_check(not ProjectSettings.has_setting("g275/probe_value"), "value_absent_before_write")
	_write_settings(host, "first", "first")

	# Round 2: a second write must sync again, so this is not a one-shot reload
	# that only worked because ProjectSettings happened to be fresh.
	_write_settings(host, "second", "second")

	_finish(0 if failures.is_empty() else 1)