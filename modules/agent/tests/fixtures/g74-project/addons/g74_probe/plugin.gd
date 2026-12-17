@tool
extends EditorPlugin

var failures: Array = []


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G74_PASS=", name)
	else:
		failures.append(name)
		print("G74_FAIL=", name, " ", JSON.stringify(detail))


func _cmdline_value(prefix: String) -> String:
	for arg in OS.get_cmdline_args():
		if arg.begins_with(prefix):
			return arg.substr(prefix.length())
	return ""


func _wait_phase(host: Object, wanted: String, limit: int = 1200) -> Dictionary:
	var state: Dictionary = {}
	for i in range(limit):
		await get_tree().process_frame
		state = host.llm_state()
		if String(state.get("phase", "")) == wanted:
			return state
	return state


func _enter_tree() -> void:
	call_deferred("_run")


func _finish(code: int) -> void:
	print("G74_FAILURES=", failures.size())
	print("G74_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(code)


func _run() -> void:
	var host = Engine.get_singleton("AgentHost")
	_check(host != null, "host_present")
	if host == null:
		_finish(2)
		return
	var base := EditorInterface.get_base_control()
	var tabs: TabContainer = null
	for i in range(600):
		tabs = base.find_child("WorkbenchTabs", true, false) as TabContainer
		if tabs != null:
			break
		await get_tree().process_frame
	_check(tabs != null, "tabs_present")
	if tabs == null:
		_finish(3)
		return
	_check(tabs.find_child("ContextToggle", true, false) != null, "context_toggle")
	_check(tabs.find_child("ContextStatus", true, false) != null, "context_status")
	_check(tabs.find_child("ContextLog", true, false) != null, "context_log")
	_check(host.has_method("llm_context"), "context_api")

	var endpoint := _cmdline_value("--g74-endpoint=")
	var configured: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"model": "g74-mock",
		"api_key": "test-key",
		"max_steps": 8,
		# The plan phase needs room for the tool schemas (~5.6k tokens) on top of the
		# system prompt (~3.2k). A 4096 window cannot hold them, so the builder
		# compacts the history and the plan flow cannot be measured at all; the tight
		# compaction behaviour is covered separately below with its own config.
		"context_tokens": 16384,
		"plan_auto": true,
		"max_repair_rounds": 2,
	})
	_check(bool(configured.get("configured", false)), "llm_configured", configured)

	var asked: Dictionary = host.llm_ask("g74 plan run", "")
	_check(bool(asked.get("ok", false)), "ask_started", asked)

	var state: Dictionary = {}
	for i in range(1200):
		await get_tree().process_frame
		state = host.llm_state()
		if String(state.get("phase", "")) == "done" or String(state.get("phase", "")) == "failed":
			break
	_check(String(state.get("phase", "")) == "done", "llm_done", state)
	_check(String(state.get("assistant_text", "")).find("G74_PLAN_OK") >= 0, "final_text", state)

	var plan: Dictionary = state.get("plan", {})
	_check(bool(plan.get("plan_done", false)), "plan_done", plan)
	_check(int(plan.get("verify_prompts", 0)) >= 1, "verify_prompt", plan)
	_check(int(plan.get("nudges", 0)) >= 2, "plan_nudges", plan)
	_check(int(plan.get("repair_round", 0)) == 0, "no_repair", plan)
	_check(int(state.get("tool_call_count", 0)) >= 3, "tool_rounds", state)

	var task: Dictionary = host.get_snapshot().get("task", {})
	print("G74_TASK=", JSON.stringify(task))
	print("G74_HISTORY=", JSON.stringify(host.llm_history()))
	_check(String(task.get("state", "")) == "done", "task_done", task)
	_check(int(task.get("step_count", 0)) == 1, "task_steps", task)
	var steps: Array = task.get("steps", [])
	_check(steps.size() == 1 and String(steps[0].get("state", "")) == "done", "step_done", steps)

	var context: Dictionary = host.llm_context()
	_check(bool(context.get("ok", false)), "context_ok", context)
	_check(int(context.get("budget_tokens", 0)) == 16384, "context_budget", context)
	_check(int(context.get("used_tokens", 0)) > 0, "context_used", context)
	_check(int(context.get("dropped_messages", 0)) >= 0, "context_dropped", context)
	var ambient: Dictionary = context.get("ambient", {})
	_check(String(ambient.get("project_root", "")) != "", "ambient_project", ambient)
	var ambient_task: Dictionary = ambient.get("task", {})
	_check(String(ambient_task.get("state", "")) == "done", "ambient_task_done", ambient_task)

	var task_status := base.find_child("WorkbenchTaskCardStatus", true, false) as Label
	var task_ui_text := ""
	for i in range(180):
		await get_tree().process_frame
		task_ui_text = task_status.text if task_status != null else ""
		if task_ui_text.find("done") >= 0 or task_ui_text.find("完成") >= 0:
			break
	# The dock labels are translated, so accept both the raw state and its zh label.
	_check(task_status != null and (task_ui_text.find("done") >= 0 or task_ui_text.find("完成") >= 0), "task_ui_done", task_ui_text)

	# G73b: a tight budget must drop older turns while keeping the newest user
	# request; an oversized newest turn is shortened instead of being omitted.
	var tight: Dictionary = host.llm_configure({"context_tokens": 512})
	_check(int(tight.get("context_tokens", 0)) == 512, "context_tight_config", tight)
	var short_asked: Dictionary = host.llm_ask("g74-context short", "")
	_check(bool(short_asked.get("ok", false)), "context_short_ask", short_asked)
	var short_state: Dictionary = await _wait_phase(host, "done")
	_check(String(short_state.get("phase", "")) == "done", "context_short_done", short_state)
	var tight_context: Dictionary = host.llm_context()
	_check(int(tight_context.get("budget_tokens", 0)) == 512, "context_tight_budget", tight_context)
	_check(int(tight_context.get("dropped_messages", 0)) > 0, "context_dropped_old", tight_context)
	var tight_roles: Array = tight_context.get("message_roles", [])
	_check(tight_roles.size() > 0 and String(tight_roles[tight_roles.size() - 1]) == "user", "context_keeps_user", tight_context)

	var long_prompt := "g74-context " + "上下文".repeat(600)
	var long_asked: Dictionary = host.llm_ask(long_prompt, "")
	_check(bool(long_asked.get("ok", false)), "context_long_ask", long_asked)
	var long_state: Dictionary = await _wait_phase(host, "done")
	_check(String(long_state.get("phase", "")) == "done", "context_long_done", long_state)
	var long_context: Dictionary = host.llm_context()
	_check(bool(long_context.get("truncated", false)), "context_long_truncated", long_context)
	var long_roles: Array = long_context.get("message_roles", [])
	_check(long_roles.size() > 0 and String(long_roles[long_roles.size() - 1]) == "user", "context_long_keeps_user", long_context)

	_finish(0 if failures.is_empty() else 1)
