@tool
extends EditorPlugin

# G332 acceptance probe: a run that inspects the project through `exec.run` must
# be told to use the in-process file tools instead of paying a step and an
# approval per file.
#
# The real g296 run fired 40+ exec.run calls whose command was
# `Get-Content project.godot -Raw` / `type x` / `findstr`; none of it needed a
# shell. The guard refuses the fourth consecutive shell read with the tool to use
# instead, and a real read tool resets it.

var failures: Array = []
var probe_session_id := ""
var probe_chat_id := ""


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G332_PASS=", name)
	else:
		failures.append(name)
		print("G332_FAIL=", name, " ", JSON.stringify(detail))


func _cmdline_value(prefix: String) -> String:
	for arg in OS.get_cmdline_args():
		if arg.begins_with(prefix):
			return arg.substr(prefix.length())
	return ""


func _finish(code: int) -> void:
	print("G332_FAILURES=", failures.size())
	print("G332_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(code if failures.is_empty() else 2)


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

	var snapshot: Dictionary = host.get_snapshot()
	probe_session_id = String(snapshot.get("session_id", ""))
	probe_chat_id = String(host.llm_chats().get("active_id", ""))
	_check(not probe_session_id.is_empty(), "session_present", snapshot)
	_check(not probe_chat_id.is_empty(), "chat_present")
	if probe_session_id.is_empty() or probe_chat_id.is_empty():
		_finish(2)
		return
	# This project ships no team policy, so role selection is not needed here; the
	# read loop is about the tool guard, not about roles.
	# This probe is about the read loop, not about the approval gate: give the turn
	# full access so every exec.run lands on its first attempt.
	var tier: Dictionary = host.set_host_tier("full")
	_check(bool(tier.get("ok", false)), "full_access", tier)

	var endpoint := _cmdline_value("--g332-endpoint=")
	_check(not endpoint.is_empty(), "mock_endpoint", endpoint)
	var config: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"api_key": "g332-test-key",
		"model": "g332-mock",
		"max_steps": 12,
		"max_tokens": 256,
		"timeout_sec": 30.0,
	})
	_check(bool(config.get("configured", false)), "mock_llm_configured", config)

	var asked: Dictionary = host.llm_ask(
			"G332_MAIN 一步一步用 shell 查看工程文件，最后汇报你看到了什么。", probe_session_id)
	_check(bool(asked.get("ok", false)), "ask_ok", asked)

	var finished := false
	var state: Dictionary = {}
	for i in range(2400):
		await get_tree().create_timer(0.05).timeout
		state = host.llm_state_chat(probe_chat_id)
		var pending: Dictionary = state.get("pending_approval", {})
		if not pending.is_empty():
			host.llm_approve_chat(probe_chat_id, true, "g332 probe allows the shell call", true)
			continue
		if not bool(state.get("busy", true)):
			finished = true
			break
	_check(finished, "lead_finished", state)

	var recent: Array = state.get("recent_tool_calls", [])
	print("G332_TOOL_COUNT=", int(state.get("tool_call_count", 0)))
	print("G332_SHELL_STREAK=", int(state.get("shell_read_streak", -1)))
	for i in range(recent.size()):
		var call: Dictionary = Dictionary(recent[i])
		print("G332_CALL[", i, "]=", String(call.get("name", "")), " ok=", bool(call.get("ok", false)),
				" code=", String(call.get("code", "")))
	print("G332_BLOCK_MESSAGE=", String(state.get("recent_tool_calls", [])[3].get("message", "")) if recent.size() > 3 else "")

	_check(recent.size() >= 6, "call_count", {"calls": recent.size()})
	if recent.size() < 6:
		_finish(2)
		return

	# Three shell reads run: they are real commands, not blocked from the start.
	var ran := 0
	for i in range(3):
		var call: Dictionary = Dictionary(recent[i])
		if String(call.get("name", "")) == "exec.run" and bool(call.get("ok", false)):
			ran += 1
	_check(ran == 3, "shell_reads_ran", {"ran": ran})

	# The fourth is refused, and the refusal names the in-process alternative.
	var fourth: Dictionary = Dictionary(recent[3])
	_check(String(fourth.get("name", "")) == "exec.run", "fourth_is_shell", fourth)
	_check(not bool(fourth.get("ok", false)) and String(fourth.get("code", "")) == "precondition_failed",
			"fourth_blocked", fourth)
	_check(String(fourth.get("message", "")).contains("workspace.read"), "block_names_tool", fourth)

	# A real read tool resets the streak, so the guard cannot wedge a run forever.
	var fifth: Dictionary = Dictionary(recent[4])
	_check(String(fifth.get("name", "")) == "workspace.read" and bool(fifth.get("ok", false)),
			"read_tool_ran", fifth)
	var sixth: Dictionary = Dictionary(recent[5])
	_check(String(sixth.get("name", "")) == "exec.run" and bool(sixth.get("ok", false)),
			"shell_allowed_after_reset", sixth)
	_check(int(state.get("shell_read_streak", -1)) == 1, "streak_after_reset", state.get("shell_read_streak", -1))

	_finish(0)


func _enter_tree() -> void:
	call_deferred("_run")