@tool
extends EditorPlugin

# G329 acceptance probe: waiting for a child agent is not progress.
#
# The real g296 team run spent 10 of its 64 tool rounds on `agent.wait` while a
# member was still working, because each snapshot cost a step. The budget now
# only pays for rounds that changed something: a wait that answers "still
# running" is free, bounded so a child that never finishes cannot hang the turn.
#
# This probe drives the same shape with a mock model: the lead spawns one member,
# then calls agent.wait six times with timeout_ms=0 while the member is still
# running, then answers. It asserts the lead's step budget barely moved.

var failures: Array = []
var probe_session_id := ""
var probe_chat_id := ""

const WAIT_ROUNDS := 6


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G329_PASS=", name)
	else:
		failures.append(name)
		print("G329_FAIL=", name, " ", JSON.stringify(detail))


func _cmdline_value(prefix: String) -> String:
	for arg in OS.get_cmdline_args():
		if arg.begins_with(prefix):
			return arg.substr(prefix.length())
	return ""


func _finish(code: int) -> void:
	print("G329_FAILURES=", failures.size())
	print("G329_RESULT=", "PASS" if failures.is_empty() else "FAIL")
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
	_check(bool(host.llm_set_roles(probe_chat_id, ["orchestrator"]).get("ok", false)), "set_orchestrator")

	var endpoint := _cmdline_value("--g329-endpoint=")
	_check(not endpoint.is_empty(), "mock_endpoint", endpoint)
	var config: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"api_key": "g329-test-key",
		"model": "g329-mock",
		"max_steps": 12,
		"max_tokens": 256,
		"timeout_sec": 30.0,
	})
	_check(bool(config.get("configured", false)), "mock_llm_configured", config)

	var max_steps := int(config.get("max_steps", 12))
	var asked: Dictionary = host.llm_ask(
			"G329_MAIN 派一个只读成员去勘察工程，然后一直盯着它，结束时汇报。", probe_session_id)
	_check(bool(asked.get("ok", false)), "ask_ok", asked)

	var finished := false
	var state: Dictionary = {}
	for i in range(1400):
		await get_tree().create_timer(0.05).timeout
		state = host.llm_state_chat(probe_chat_id)
		if not bool(state.get("busy", true)):
			finished = true
			break
	_check(finished, "lead_finished", state)

	var used := max_steps - int(state.get("steps_left", max_steps))
	print("G329_MAIN_MAX_STEPS=", max_steps)
	print("G329_MAIN_USED=", used)
	print("G329_WAIT_ROUNDS=", WAIT_ROUNDS)
	print("G329_MAIN_STATUS=", String(state.get("status", "")))

	# Six waits on a member that is still running must not cost six steps: the
	# spawn is the only round that changed anything.
	_check(used <= 3, "wait_does_not_burn_budget", {"used": used, "waits": WAIT_ROUNDS})
	_check(used >= 1, "spawn_round_counted", {"used": used})

	var children: Array = host.llm_subagents(probe_chat_id)
	_check(children.size() >= 1, "child_spawned", children.size())
	if not children.is_empty():
		var child: Dictionary = children[0]
		print("G329_CHILD_STATUS=", String(child.get("status", "")))
		print("G329_CHILD_STEPS=", int(child.get("steps", 0)))
		print("G329_CHILD_TOOLS=", int(child.get("tool_call_count", 0)))
		_check(int(child.get("steps", 0)) >= 1, "child_did_work", child)
		# The member asks for two read-only calls per round, which runs as a parallel
		# batch. Those calls must be counted like serial ones: otherwise a report says
		# "30 steps, 4 tools" for a member that opened 60 files.
		_check(int(child.get("tool_call_count", 0)) == int(child.get("steps", -1)) * 2,
				"parallel_calls_counted", child)
		# A count nobody can see is half a fix: the same parallel rounds must show up
		# in the report surface the dock and agent.team status read.
		var recent: Array = child.get("recent_tools", [])
		print("G329_CHILD_RECENT=", recent.size())
		_check(not recent.is_empty(), "parallel_calls_reported", child)
		if not recent.is_empty():
			var entry: Variant = recent[0]
			var entry_name := String(entry.get("name", "")) if entry is Dictionary else ""
			_check(entry_name.contains("read"), "parallel_recent_is_read", entry)

	var reply := String(state.get("assistant_text", ""))
	print("G329_REPLY_LEN=", reply.length())
	_check(reply.contains("G329_MAIN_REPORT"), "lead_replied", reply.substr(0, 400))

	_finish(0)


func _enter_tree() -> void:
	call_deferred("_run")