@tool
extends EditorPlugin

var failures: Array = []


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G145_PASS=", name)
	else:
		failures.append(name)
		print("G145_FAIL=", name, " ", JSON.stringify(detail))


func _cmdline_value(prefix: String) -> String:
	for arg in OS.get_cmdline_args():
		if arg.begins_with(prefix):
			return arg.substr(prefix.length())
	return ""


func _cache_stats(state: Dictionary) -> Dictionary:
	return Dictionary(state.get("cache", {}))


func _ask(host: Object, prompt: String) -> Dictionary:
	host.llm_reset()
	var asked: Dictionary = host.llm_ask(prompt, "")
	if not bool(asked.get("ok", false)):
		return {"phase": "failed", "ask": asked}
	var state: Dictionary = {}
	for frame in range(2400):
		await get_tree().process_frame
		state = host.llm_state()
		var phase := String(state.get("phase", ""))
		if phase == "done" or phase == "failed":
			break
	state["ask"] = asked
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

	var endpoint := _cmdline_value("--g145-endpoint=")
	var config: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"api_key": "g145-test-key",
		"model": "g145-mock",
		"max_steps": 4,
		"max_tokens": 256,
		"timeout_sec": 20.0,
		"auto_continue": true,
		"input_usd_per_mtok": 1.0,
		"output_usd_per_mtok": 2.0,
		"cache_enabled": true,
		"cache_ttl_sec": 300,
		"cache_max_entries": 8,
	})
	_check(bool(config.get("configured", false)), "configured", config)
	_check(bool(config.get("cache_enabled", false)), "cache_configured", config)

	var first: Dictionary = await _ask(host, "cache probe alpha")
	_check(String(first.get("phase", "")) == "done", "first_done", first)
	var first_text := String(first.get("assistant_text", ""))
	_check(first_text.begins_with("cache_alpha_"), "first_text", {"text": first_text})
	_check(not bool(first.get("cache_hit_last", false)), "first_not_hit", first)
	_check(int(_cache_stats(first).get("stores", 0)) == 1, "first_store", _cache_stats(first))
	_check(float(Dictionary(first.get("cost", {})).get("cost_usd", 0.0)) > 0.0, "first_cost", first.get("cost", {}))

	var second: Dictionary = await _ask(host, "cache probe alpha")
	_check(String(second.get("phase", "")) == "done", "second_done", second)
	_check(String(second.get("assistant_text", "")) == first_text, "second_same_text",
			{"first": first_text, "second": second.get("assistant_text", "")})
	_check(bool(second.get("cache_hit_last", false)), "second_hit", second)
	_check(bool(Dictionary(second.get("ask", {})).get("cached", false)), "ask_reports_cached", second.get("ask", {}))
	_check(int(_cache_stats(second).get("hits", 0)) >= 1, "hit_counter", _cache_stats(second))
	var trace: Array = second.get("trace", [])
	var last_trace: Dictionary = trace[trace.size() - 1] if not trace.is_empty() else {}
	_check(String(last_trace.get("status", "")) == "cache_hit", "trace_status", last_trace)
	_check(bool(last_trace.get("cache_hit", false)), "trace_cache_hit", last_trace)
	_check(int(last_trace.get("saved_prompt_tokens", 0)) > 0, "trace_saved_tokens", last_trace)
	_check(float(Dictionary(second.get("cost", {})).get("cost_usd", 0.0)) == 0.0, "cached_cost_zero",
			second.get("cost", {}))

	host.llm_configure({"cache_enabled": false})
	var disabled: Dictionary = await _ask(host, "cache probe alpha")
	_check(String(disabled.get("phase", "")) == "done", "disabled_done", disabled)
	_check(not bool(disabled.get("cache_hit_last", false)), "disabled_not_hit", disabled)
	_check(String(disabled.get("assistant_text", "")) != first_text, "disabled_new_response",
			{"first": first_text, "disabled": disabled.get("assistant_text", "")})

	host.llm_configure({"cache_enabled": true, "cache_ttl_sec": 1})
	await get_tree().create_timer(1.2).timeout
	var expired: Dictionary = await _ask(host, "cache probe alpha")
	_check(String(expired.get("phase", "")) == "done", "expired_done", expired)
	_check(not bool(expired.get("cache_hit_last", false)), "expired_not_hit", expired)
	_check(int(_cache_stats(expired).get("expired", 0)) >= 1, "expired_counter", _cache_stats(expired))

	host.llm_configure({"cache_enabled": true, "cache_ttl_sec": 300, "cache_max_entries": 2})
	var cleared: Dictionary = host.ui_command({"action": "clear_llm_cache"})
	_check(bool(cleared.get("ok", false)), "clear_ok", cleared)
	_check(int(Dictionary(cleared.get("cache", {})).get("entries", 0)) == 0, "clear_entries", cleared)

	var alpha: Dictionary = await _ask(host, "cache probe alpha")
	var beta: Dictionary = await _ask(host, "cache probe beta")
	var gamma: Dictionary = await _ask(host, "cache probe gamma")
	_check(String(alpha.get("phase", "")) == "done" and String(beta.get("phase", "")) == "done" and
			String(gamma.get("phase", "")) == "done", "eviction_asks", {"alpha": alpha.get("phase", ""), "beta": beta.get("phase", ""), "gamma": gamma.get("phase", "")})
	var gamma_stats := _cache_stats(gamma)
	_check(int(gamma_stats.get("entries", 0)) == 2, "eviction_entries", gamma_stats)
	_check(int(gamma_stats.get("evictions", 0)) >= 1, "eviction_counter", gamma_stats)
	var alpha_again: Dictionary = await _ask(host, "cache probe alpha")
	_check(not bool(alpha_again.get("cache_hit_last", false)), "evicted_not_hit", alpha_again)
	_check(String(alpha_again.get("assistant_text", "")) != String(alpha.get("assistant_text", "")),
			"evicted_new_response", {"alpha": alpha.get("assistant_text", ""), "again": alpha_again.get("assistant_text", "")})

	host.llm_configure({"cache_enabled": true, "cache_ttl_sec": 300, "cache_max_entries": 8})
	host.ui_command({"action": "clear_llm_cache"})
	var tool_first: Dictionary = await _ask(host, "cache tool once")
	_check(String(tool_first.get("phase", "")) == "done", "tool_first_done", tool_first)
	_check(int(tool_first.get("tool_call_count", 0)) == 1, "tool_first_called", tool_first)
	_check(String(tool_first.get("assistant_text", "")).begins_with("tool_done_"), "tool_first_text", tool_first)
	var tool_second: Dictionary = await _ask(host, "cache tool once")
	_check(String(tool_second.get("phase", "")) == "done", "tool_second_done", tool_second)
	_check(int(tool_second.get("tool_call_count", 0)) == 1, "tool_second_called", tool_second)
	_check(not bool(tool_second.get("cache_hit_last", false)), "tool_second_not_hit", tool_second)
	_check(String(tool_second.get("assistant_text", "")) != String(tool_first.get("assistant_text", "")),
			"tool_second_new_response", {"first": tool_first.get("assistant_text", ""), "second": tool_second.get("assistant_text", "")})
	_check(int(_cache_stats(tool_first).get("stores", 0)) == 0, "tool_not_stored", _cache_stats(tool_first))

	var final_clear: Dictionary = host.ui_command({"action": "clear_llm_cache"})
	_check(bool(final_clear.get("ok", false)), "final_clear_ok", final_clear)
	var final_stats := Dictionary(final_clear.get("cache", {}))
	_check(int(final_stats.get("entries", 0)) == 0, "final_clear_entries", final_stats)
	_check(int(final_stats.get("hits", 0)) == 0, "final_clear_hits", final_stats)

	_finish(0)


func _finish(code: int) -> void:
	print("G145_FAILURES=", failures.size())
	print("G145_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(code if failures.is_empty() else 2)
