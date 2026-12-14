@tool
extends EditorPlugin

# G407 acceptance probe: the goal loop. A goal is journal state, and the turn
# loop is what opens the next round, so this probe drives real turns against a
# mock provider and then reads the state back from the log.

var failures: Array = []
var session_id := ""
var chat_id := ""
var host: Object = null
var phase := "main"


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G407_PASS=", name)
	else:
		failures.append(name)
		print("G407_FAIL=", name, " ", JSON.stringify(detail))


func _cmdline_value(prefix: String) -> String:
	for arg in OS.get_cmdline_args():
		if arg.begins_with(prefix):
			return arg.substr(prefix.length())
	return ""


func _call(tool: String, args: Dictionary) -> Dictionary:
	var options := {"chat_id": chat_id}
	return host.call_tool_ex(session_id, tool, args, options)


func _goal(status: Dictionary) -> Dictionary:
	var data: Dictionary = status.get("data", {})
	if data.has("goal"):
		return data.get("goal", {})
	return data


func _wait_idle(max_ticks: int = 1200) -> void:
	# Two things must settle: the request in flight and any round the driver
	# opened right after it. Reading state while the loop is mid-round would
	# measure a half-written log.
	var stable := 0
	for i in range(max_ticks):
		await get_tree().create_timer(0.05).timeout
		var state: Dictionary = host.llm_state()
		if bool(state.get("busy", true)):
			stable = 0
			continue
		stable += 1
		if stable >= 8:
			return


func _finish(code: int) -> void:
	print("G407_FAILURES=", failures.size())
	print("G407_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(code if failures.is_empty() else 2)


func _enter_tree() -> void:
	phase = _cmdline_value("--g407-phase=")
	if phase.is_empty():
		phase = "main"
	call_deferred("_run")


func _run() -> void:
	var fs = EditorInterface.get_resource_filesystem()
	var waited := 0
	while fs != null and fs.is_scanning() and waited < 600:
		await get_tree().process_frame
		waited += 1
	for i in range(20):
		await get_tree().process_frame

	host = Engine.get_singleton("AgentHost")
	_check(host != null, "host_present")
	if host == null:
		_finish(2)
		return
	var snapshot: Dictionary = host.get_snapshot()
	session_id = String(snapshot.get("session_id", ""))
	chat_id = String(host.llm_chats().get("active_id", ""))
	_check(not session_id.is_empty(), "session_present")
	_check(not chat_id.is_empty(), "chat_present")

	if phase == "resume":
		await _resume()
		return
	await _main()


func _resume() -> void:
	# Nothing is configured and no turn runs: whatever this reports was folded
	# from the journal on disk, which is the whole point of keeping the goal in
	# the log instead of in a member.
	var status := _call("goal.status", {})
	var goal := _goal(status)
	_check(String(goal.get("status", "")) == "blocked", "resume_status_blocked", goal)
	_check(String(goal.get("text", "")) == "second goal", "resume_text", goal)
	_check(int(goal.get("revision", -1)) >= 0, "resume_revision", goal)
	_check(bool(goal.get("present", false)), "resume_present", goal)
	_finish(0)


func _main() -> void:
	var before := _call("goal.status", {})
	_check(bool(before.get("ok", false)), "status_call_ok", before)
	_check(not bool(_goal(before).get("present", true)), "no_goal_initially", _goal(before))

	var empty := _call("goal.start", {"text": "   "})
	_check(not bool(empty.get("ok", true)) and String(empty.get("code", "")) == "bad_args", "empty_text_refused", empty)

	var zero := _call("goal.start", {"text": "x", "max_rounds": 0})
	_check(not bool(zero.get("ok", true)), "zero_budget_refused", zero)

	var started := _call("goal.start", {"text": "keep the build green", "max_rounds": 3})
	_check(bool(started.get("ok", false)), "goal_started", started)
	var goal := _goal(started)
	_check(String(goal.get("text", "")) == "keep the build green", "goal_text", goal)
	_check(String(goal.get("status", "")) == "active", "goal_active", goal)
	_check(int(goal.get("rounds", -1)) == 0, "goal_zero_rounds", goal)
	_check(int(goal.get("revision", -1)) == 0, "goal_zero_revision", goal)
	_check(int(goal.get("next_round", -1)) == 1, "goal_next_round_one", goal)
	_check(String(goal.get("prompt", "")).contains("keep the build green"), "goal_prompt_carries_text", goal)

	var reread := _goal(_call("goal.status", {}))
	_check(int(reread.get("revision", -1)) == 0, "status_reads_log", reread)
	_check(bool(reread.get("present", false)), "status_present", reread)

	var endpoint := _cmdline_value("--g407-endpoint=")
	_check(not endpoint.is_empty(), "mock_endpoint", endpoint)
	var config: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"api_key": "g407-test-key",
		"model": "g407-mock",
		"max_steps": 2,
		"max_tokens": 128,
		"timeout_sec": 20.0,
	})
	_check(bool(config.get("configured", false)), "mock_llm_configured", config)

	var asked: Dictionary = host.llm_ask("G407_TURN1", session_id)
	_check(bool(asked.get("ok", true)), "first_turn_started", asked)
	await _wait_idle()

	var final := _goal(_call("goal.status", {}))
	_check(String(final.get("status", "")) == "exhausted", "budget_exhausted", final)
	_check(int(final.get("rounds", -1)) == 2, "two_rounds_opened", final)
	_check(int(final.get("turns_used", -1)) == 3, "three_turns_used", final)
	_check(String(final.get("stop_reason", "")) == "exhausted", "decision_exhausted", final)

	var events: Array = host.llm_journal(400, chat_id)
	var created := 0
	var continued := 0
	var ended_reason := ""
	for item in events:
		if typeof(item) != TYPE_DICTIONARY:
			continue
		var type := String(item.get("type", ""))
		if type == "goal/created":
			created += 1
		elif type == "goal/continued":
			continued += 1
		elif type == "goal/ended":
			var payload: Dictionary = item.get("data", {})
			ended_reason = String(payload.get("reason", ""))
	_check(created == 1, "log_one_created", created)
	_check(continued == 2, "log_two_continued", continued)
	_check(ended_reason == "exhausted", "log_ended_exhausted", ended_reason)

	var second := _call("goal.start", {"text": "second goal", "max_rounds": 2})
	_check(bool(second.get("ok", false)), "second_started", second)
	var second_goal := _goal(second)
	_check(String(second_goal.get("text", "")) == "second goal", "second_text", second_goal)
	_check(int(second_goal.get("rounds", -1)) == 0, "second_fresh_rounds", second_goal)

	var bad_reason := _call("goal.end", {"reason": "exhausted"})
	_check(not bool(bad_reason.get("ok", true)) and String(bad_reason.get("code", "")) == "bad_args", "exhausted_not_callable", bad_reason)

	var ended := _call("goal.end", {"reason": "blocked", "note": "no asset"})
	_check(bool(ended.get("ok", false)), "goal_ended", ended)
	_check(String(_goal(ended).get("status", "")) == "blocked", "status_blocked", _goal(ended))

	# A goal that is no longer active must not open another round.
	var still := _goal(_call("goal.status", {}))
	_check(String(still.get("stop_reason", "")) == "blocked", "blocked_stops_loop", still)
	_finish(0)