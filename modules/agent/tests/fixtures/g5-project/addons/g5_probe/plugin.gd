@tool
extends EditorPlugin

var failures: Array = []


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G5_PASS=", name)
	else:
		failures.append(name)
		print("G5_FAIL=", name, " ", JSON.stringify(detail))


func _cmdline_value(prefix: String) -> String:
	for arg in OS.get_cmdline_args():
		if arg.begins_with(prefix):
			return arg.substr(prefix.length())
	return ""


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

	var endpoint := _cmdline_value("--g5-endpoint=")
	var config: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"api_key": "g5-test-key",
		"model": "g5-mock",
		"max_steps": 6,
		"max_tokens": 512,
		"timeout_sec": 20.0,
		"auto_continue": true,
	})
	_check(bool(config.get("configured", false)), "configured", config)

	var prompts := [
		"Read project.godot and tell me the project name.",
		"List the tools you can use and count them.",
		"Query the current scene tree at depth 1.",
		"Diagnose g5_bad.gd.",
		"Search for G5_NEEDLE_42 in the project.",
		"List symbols in g5_symbols.gd.",
		"Read project.godot, then search for G5_NEEDLE_42.",
		"Call a tool that does not exist, then recover.",
		"Do not call any tool; answer 2+2.",
		"Read g5_bad.gd and report what you see.",
	]
	var markers := [
		"project_read_ok",
		"tool_count_ok",
		"scene_ok",
		"diagnostics_ok",
		"search_ok",
		"symbols_ok",
		"multi_ok",
		"recovered_ok",
		"four",
		"report_ok",
	]
	var expected_calls := [1, 0, 1, 1, 1, 1, 2, 0, 0, 1]

	for index in range(prompts.size()):
		host.llm_reset()
		var asked: Dictionary = host.llm_ask(prompts[index], "")
		_check(bool(asked.get("ok", false)), "task_%d_ask" % index, asked)
		if not bool(asked.get("ok", false)):
			continue
		var state: Dictionary = {}
		var done := false
		for frame in range(2400):
			await get_tree().process_frame
			state = host.llm_state()
			var phase := String(state.get("phase", ""))
			if phase == "done" or phase == "failed":
				done = true
				break
		_check(done, "task_%d_finished" % index, state)
		_check(String(state.get("phase", "")) == "done", "task_%d_done" % index, state)
		_check(int(state.get("tool_call_count", 0)) == expected_calls[index], "task_%d_tools" % index, state)
		var text := String(state.get("assistant_text", ""))
		_check(text.find(markers[index]) >= 0, "task_%d_text" % index, {"text": text, "state": state})

	host.llm_reset()
	var retry_ask: Dictionary = host.llm_ask("retry once and answer retry_ok", "")
	_check(bool(retry_ask.get("ok", false)), "retry_ask", retry_ask)
	var retry_state: Dictionary = {}
	for frame in range(2400):
		await get_tree().process_frame
		retry_state = host.llm_state()
		if String(retry_state.get("phase", "")) == "done" or String(retry_state.get("phase", "")) == "failed":
			break
	_check(String(retry_state.get("phase", "")) == "done" and int(retry_state.get("retry_count", 0)) == 1, "transient_retry", retry_state)

	_finish(0)


func _finish(code: int) -> void:
	print("G5_FAILURES=", failures.size())
	print("G5_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(code if failures.is_empty() else 2)
