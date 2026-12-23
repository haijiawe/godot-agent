@tool
extends EditorPlugin

# G420 (S2): drives one multi-step turn against the Python mock model and reads
# AgentMetrics + the journal projection from the live AgentHost singleton.
#   A4: `build_tools_ms` is sampled once per request but only the first request
#       rebuilds the schema; the rest are cache hits (`build_tools_cache_hits`).
#   A5: `llm_journal_projection()` returns a cached projection between journal
#       writes (revision stays put, repeat reads stay under 1 ms each).

var failures: Array = []


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G420_PASS=", name)
	else:
		failures.append(name)
		print("G420_FAIL=", name, " ", JSON.stringify(detail))


func _cmdline_value(prefix: String) -> String:
	for arg in OS.get_cmdline_args():
		if arg.begins_with(prefix):
			return arg.substr(prefix.length())
	return ""


func _wait_done(host: Object, limit: int = 2400) -> Dictionary:
	var state: Dictionary = {}
	for i in range(limit):
		await get_tree().process_frame
		state = host.llm_state()
		var phase := String(state.get("phase", ""))
		if phase == "done" or phase == "failed":
			return state
	return state


func _enter_tree() -> void:
	call_deferred("_run")


func _finish(code: int) -> void:
	print("G420_FAILURES=", failures.size())
	print("G420_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(code)


func _run() -> void:
	var host = Engine.get_singleton("AgentHost")
	_check(host != null, "host_present")
	if host == null:
		_finish(2)
		return
	var endpoint := _cmdline_value("--g420-endpoint=")
	_check(endpoint != "", "endpoint", endpoint)
	var before: Dictionary = host.agent_metrics()
	var hits_before := int(before.get("counters", {}).get("build_tools_cache_hits", 0))
	var configured: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"model": "g420-mock",
		"api_key": "test-key",
		"max_steps": 8,
		"context_tokens": 4096,
	})
	_check(bool(configured.get("configured", false)), "configured", configured)
	var asked: Dictionary = host.llm_ask("g420 cache run", "")
	_check(bool(asked.get("ok", false)), "asked", asked)
	var state: Dictionary = await _wait_done(host)
	_check(String(state.get("phase", "")) == "done", "turn_done", String(state.get("phase", "")))

	# A4: tools memo.
	var after: Dictionary = host.agent_metrics()
	var build_row: Dictionary = after.get("metrics", {}).get("build_tools_ms", {})
	var hits_after := int(after.get("counters", {}).get("build_tools_cache_hits", 0))
	_check(int(build_row.get("count", 0)) >= 5, "build_tools_sampled", build_row)
	_check(hits_after - hits_before >= 3, "build_tools_cache_hits", {"before": hits_before, "after": hits_after})
	_check(float(build_row.get("p50_ms", 99.0)) <= 0.2, "build_tools_median_under_budget", build_row)
	_check(float(build_row.get("min_ms", 99.0)) <= 0.2, "build_tools_hit_under_budget", build_row)

	# A5: journal projection cache.
	var jstate: Dictionary = host.llm_journal_state()
	var revision := int(jstate.get("revision", 0))
	_check(revision > 0, "journal_revision_exposed", jstate)
	var proj1: Dictionary = host.llm_journal_projection()
	var t0 := Time.get_ticks_usec()
	var proj2: Dictionary = {}
	for i in range(8):
		proj2 = host.llm_journal_projection()
	var avg_us := float(Time.get_ticks_usec() - t0) / 8.0
	var messages1: Array = proj1.get("messages", [])
	var messages2: Array = proj2.get("messages", [])
	_check(messages1.size() >= 4 and messages1.size() == messages2.size(), "journal_projection_stable",
			{"first": messages1.size(), "second": messages2.size()})
	_check(avg_us <= 1000.0, "journal_projection_cached_under_1ms", avg_us)
	var jstate2: Dictionary = host.llm_journal_state()
	_check(int(jstate2.get("revision", 0)) == revision, "journal_revision_unchanged_by_reads",
			{"before": revision, "after": jstate2.get("revision", 0)})
	_finish(0 if failures.is_empty() else 1)
