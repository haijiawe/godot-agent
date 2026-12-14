@tool
extends EditorPlugin

# G408 acceptance probe: the schedule registry and the delivery tick.
#
# The rule walk is asserted against a table of hand-computed UTC instants, so a
# failure means the walk disagrees with the calendar rather than with the clock
# of the machine running the test.

var failures: Array = []
var session_id := ""
var chat_id := ""
var host: Object = null

# 2026-12-14T00:00:00Z, a Monday. Every instant below was computed from the
# calendar, not from this run.
const START := 1797206400000
const MON_9 := 1797238800000 # 2026-12-14T09:00:00Z
const TUE_9 := 1797325200000 # 2026-12-15T09:00:00Z
const WED_9 := 1797411600000 # 2026-12-16T09:00:00Z
const FRI_9 := 1797584400000 # 2026-12-18T09:00:00Z
const NEXT_MON_9 := 1797843600000 # 2026-12-21T09:00:00Z
const TWO_HOURS := 1797213600000 # 2026-12-14T02:00:00Z
const JAN_31_10 := 1769853600000 # 2026-01-31T10:00:00Z
const FEB_28_10 := 1772272800000 # 2026-02-28T10:00:00Z (31 clamped to a short month)
const MAR_31_10 := 1774951200000 # 2026-03-31T10:00:00Z


func _check(condition: bool, name: String, detail: Variant = {}) -> void:
	if condition:
		print("G408_PASS=", name)
	else:
		failures.append(name)
		print("G408_FAIL=", name, " ", JSON.stringify(detail))


func _cmdline_value(prefix: String) -> String:
	for arg in OS.get_cmdline_args():
		if arg.begins_with(prefix):
			return arg.substr(prefix.length())
	return ""


func _call(tool: String, args: Dictionary) -> Dictionary:
	return host.call_tool_ex(session_id, tool, args, {"chat_id": chat_id})


func _data(result: Dictionary) -> Dictionary:
	var data: Dictionary = result.get("data", {})
	return data


func _ok(result: Dictionary) -> bool:
	return bool(result.get("ok", false))


func _add(rule: String, prompt: String, start: int) -> Dictionary:
	return _data(_call("schedule.add", {"rule": rule, "prompt": prompt, "start": start}))


func _due(now: int) -> Array:
	return _data(_call("schedule.due", {"now": now})).get("due", [])


func _list() -> Array:
	return _data(_call("schedule.list", {})).get("tasks", [])


func _due_row(now: int, id: String) -> Dictionary:
	for row in _due(now):
		if String(row.get("id", "")) == id:
			return row
	return {}


func _next_at(task: Dictionary) -> int:
	return int(task.get("next_at", -1))


func _task_by_id(id: String) -> Dictionary:
	for task in _list():
		if String(task.get("id", "")) == id:
			return task
	return {}


func _wait_idle(max_ticks: int = 1200) -> void:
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
	print("G408_FAILURES=", failures.size())
	print("G408_RESULT=", "PASS" if failures.is_empty() else "FAIL")
	get_tree().quit(code if failures.is_empty() else 2)


func _enter_tree() -> void:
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

	# user:// survives between runs of the same fixture, so a previous run's tasks
	# are cleared before the first assertion instead of being inherited.
	for stale in _list():
		_data(_call("schedule.remove", {"id": String(stale.get("id", ""))}))

	await _registry()
	await _delivery()
	_finish(0)


func _registry() -> void:
	_check(_list().is_empty(), "starts_empty", _list())

	var empty := _call("schedule.add", {"rule": "", "prompt": "x"})
	_check(not _ok(empty) and String(empty.get("code", "")) == "bad_args", "empty_rule_refused", empty)

	var no_prompt := _call("schedule.add", {"rule": "FREQ=DAILY", "prompt": "  "})
	_check(not _ok(no_prompt) and String(no_prompt.get("code", "")) == "bad_args", "empty_prompt_refused", no_prompt)

	# BYMONTH is outside the supported subset, and an ordinal BYDAY would fire on
	# the wrong day if it were accepted without its meaning.
	var by_month := _call("schedule.add", {"rule": "FREQ=DAILY;BYMONTH=3", "prompt": "x"})
	_check(not _ok(by_month) and String(by_month.get("code", "")) == "bad_args", "unknown_part_refused", by_month)

	var ordinal := _call("schedule.add", {"rule": "FREQ=MONTHLY;BYDAY=1MO", "prompt": "x"})
	_check(not _ok(ordinal), "ordinal_by_day_refused", ordinal)

	var both := _call("schedule.add", {"rule": "FREQ=DAILY;COUNT=2;UNTIL=20261216T000000Z", "prompt": "x"})
	_check(not _ok(both), "count_and_until_refused", both)

	var bad_hour := _call("schedule.add", {"rule": "FREQ=DAILY;BYHOUR=25", "prompt": "x"})
	_check(not _ok(bad_hour), "hour_out_of_range_refused", bad_hour)

	var duplicate := _call("schedule.add", {"rule": "FREQ=DAILY;FREQ=WEEKLY", "prompt": "x"})
	_check(not _ok(duplicate), "repeated_part_refused", duplicate)

	# DAILY;BYHOUR=9: the anchor day itself contributes 09:00, and the anchor
	# instant (00:00) is never an occurrence.
	var daily := _add("FREQ=DAILY;BYHOUR=9;BYMINUTE=0", "morning standup", START)
	var daily_id := String(daily.get("id", ""))
	_check(daily_id.length() == 32, "id_is_32_chars", daily_id)
	_check(_next_at(daily.get("task", {})) == MON_9, "daily_next_is_9am", daily.get("task", {}))
	_check(String(daily.get("next_at_iso", "")) == "2026-12-14 09:00Z", "daily_next_iso", daily)

	_check(_due(START).is_empty(), "anchor_is_not_due", _due(START))
	_check(_due(MON_9 - 1).is_empty(), "one_ms_before_is_not_due")
	var owed := _due_row(MON_9, daily_id)
	_check(not owed.is_empty(), "nine_am_is_due", owed)
	_check(int(owed.get("at", -1)) == MON_9, "due_reports_the_occurrence", owed)
	_check(String(owed.get("prompt", "")) == "morning standup", "due_carries_prompt", owed)
	_check(not bool(owed.get("manual", true)), "due_is_not_manual", owed)

	var marked := _data(_call("schedule.mark_run", {"id": daily_id, "at": MON_9}))
	_check(int(marked.get("task", {}).get("runs", -1)) == 1, "mark_run_counts", marked)
	_check(_next_at(marked.get("task", {})) == TUE_9, "mark_run_advances", marked.get("task", {}))
	_check(_due_row(MON_9, daily_id).is_empty(), "same_occurrence_not_due_twice")

	var listed := _task_by_id(daily_id)
	_check(not listed.is_empty(), "list_has_task", listed)
	_check(int(listed.get("runs", -1)) == 1, "list_reports_runs", listed)
	_check(not bool(listed.get("paused", true)), "list_reports_running", listed)
	_check(bool(listed.has("next_at_iso")), "list_reports_next_iso", listed)

	# WEEKLY;BYDAY names three days of the week, so the series walks MO, WE, FR.
	var weekly := _add("FREQ=WEEKLY;BYDAY=MO,WE,FR;BYHOUR=9;BYMINUTE=0", "review the branch", START)
	var weekly_id := String(weekly.get("id", ""))
	_check(_next_at(weekly.get("task", {})) == MON_9, "weekly_starts_monday", weekly.get("task", {}))
	_data(_call("schedule.mark_run", {"id": weekly_id, "at": MON_9}))
	var after_mon := _task_by_id(weekly_id)
	_check(_next_at(after_mon) == WED_9, "weekly_skips_to_wednesday", after_mon)
	_data(_call("schedule.mark_run", {"id": weekly_id, "at": WED_9}))
	var after_wed := _task_by_id(weekly_id)
	_check(_next_at(after_wed) == FRI_9, "weekly_skips_to_friday", after_wed)
	_data(_call("schedule.mark_run", {"id": weekly_id, "at": FRI_9}))
	var after_fri := _task_by_id(weekly_id)
	_check(_next_at(after_fri) == NEXT_MON_9, "weekly_wraps_to_monday", after_fri)

	# HOURLY;INTERVAL=2 is plain arithmetic on the anchor instant.
	var hourly := _add("FREQ=HOURLY;INTERVAL=2", "poll the queue", START)
	_check(_next_at(hourly.get("task", {})) == TWO_HOURS, "hourly_interval_two", hourly.get("task", {}))

	# MONTHLY keeps the day of month and clamps it: January 31 -> February 28.
	var monthly := _add("FREQ=MONTHLY", "monthly report", JAN_31_10)
	var monthly_id := String(monthly.get("id", ""))
	_check(_next_at(monthly.get("task", {})) == FEB_28_10, "monthly_clamps_short_month", monthly.get("task", {}))
	_data(_call("schedule.mark_run", {"id": monthly_id, "at": FEB_28_10}))
	var after_feb := _task_by_id(monthly_id)
	_check(_next_at(after_feb) == MAR_31_10, "monthly_returns_to_the_31st", after_feb)

	# UNTIL bounds the series: two occurrences, then nothing.
	var until := _add("FREQ=DAILY;BYHOUR=9;UNTIL=20261216T000000Z", "until test", START)
	var until_id := String(until.get("id", ""))
	_check(_next_at(until.get("task", {})) == MON_9, "until_first", until.get("task", {}))
	_data(_call("schedule.mark_run", {"id": until_id, "at": MON_9}))
	var until_second := _task_by_id(until_id)
	_check(_next_at(until_second) == TUE_9, "until_second", until_second)
	_data(_call("schedule.mark_run", {"id": until_id, "at": TUE_9}))
	var until_end := _task_by_id(until_id)
	_check(_next_at(until_end) == 0, "until_exhausts", until_end)

	# COUNT bounds it too, and a series with no further occurrence is never due.
	var counted := _add("FREQ=DAILY;BYHOUR=9;COUNT=2", "count test", START)
	var counted_id := String(counted.get("id", ""))
	_data(_call("schedule.mark_run", {"id": counted_id, "at": MON_9}))
	_data(_call("schedule.mark_run", {"id": counted_id, "at": TUE_9}))
	var counted_end := _task_by_id(counted_id)
	_check(_next_at(counted_end) == 0, "count_exhausts", counted_end)
	_check(_due_row(TUE_9 + 86400000, counted_id).is_empty(), "exhausted_never_due")

	# Pause and resume keep the rule and the history.
	var paused := _data(_call("schedule.pause", {"id": counted_id, "paused": true}))
	_check(bool(paused.get("task", {}).get("paused", false)), "pause_sets_flag", paused)
	var resumed := _data(_call("schedule.pause", {"id": counted_id, "paused": false}))
	_check(not bool(resumed.get("task", {}).get("paused", true)), "resume_clears_flag", resumed)

	var removed := _call("schedule.remove", {"id": counted_id})
	_check(_ok(removed), "remove_ok", removed)
	_check(_task_by_id(counted_id).is_empty(), "removed_is_gone")
	var removed_again := _call("schedule.remove", {"id": counted_id})
	_check(not _ok(removed_again), "remove_missing_refused", removed_again)

	# Every rule above is anchored in the past relative to a real clock, so these
	# tasks are genuinely due by now. Clear them: the delivery half needs a
	# registry where the only owed task is the one it queued.
	for task in _list():
		_data(_call("schedule.remove", {"id": String(task.get("id", ""))}))
	_check(_list().is_empty(), "registry_cleaned", _list())


func _delivery() -> void:
	# A turn is what a delivery opens, so this half runs against a mock provider.
	var endpoint := _cmdline_value("--g408-endpoint=")
	_check(not endpoint.is_empty(), "mock_endpoint", endpoint)
	var config: Dictionary = host.llm_configure({
		"endpoint": endpoint,
		"api_key": "g408-test-key",
		"model": "g408-mock",
		"max_steps": 1,
		"max_tokens": 64,
		"timeout_sec": 20.0,
	})
	_check(bool(config.get("configured", false)), "mock_llm_configured", config)

	var now := int(Time.get_unix_time_from_system() * 1000.0)
	var task := _add("FREQ=DAILY;BYHOUR=9;BYMINUTE=0", "G408_DELIVER check the build", now)
	var id := String(task.get("id", ""))
	_check(not id.is_empty(), "delivery_task_created", task)

	# Nothing is owed yet: the next 09:00 is in the future, so the tick must be a
	# no-op rather than delivering early.
	var idle_tick: Dictionary = host.schedule_tick(now)
	_check(bool(idle_tick.get("ok", false)), "tick_ok", idle_tick)
	_check(int(idle_tick.get("delivered", -1)) == 0, "tick_delivers_nothing_early", idle_tick)

	var queued := _data(_call("schedule.run_now", {"id": id}))
	_check(bool(queued.get("queued", false)), "run_now_queued", queued)
	var manual_due := _due(now)
	var manual_found := false
	for row in manual_due:
		if String(row.get("id", "")) == id:
			manual_found = bool(row.get("manual", false))
	_check(manual_found, "run_now_is_due_now", manual_due)

	var tick: Dictionary = host.schedule_tick(now)
	_check(bool(tick.get("ok", false)), "delivery_tick_ok", tick)
	_check(int(tick.get("delivered", -1)) == 1, "delivery_tick_delivered", tick)
	_check(String(tick.get("task", {}).get("prompt", "")) == "G408_DELIVER check the build", "delivery_reports_prompt", tick)
	# A run-now delivery reports that it was asked for by hand, which is how the
	# transcript explains a turn nobody typed.
	_check(bool(tick.get("task", {}).get("manual", false)), "delivery_reports_manual_origin", tick.get("task", {}))
	_check(String(tick.get("task", {}).get("chat_id", "")) == chat_id, "delivery_lands_in_active_chat", tick)

	await _wait_idle()

	var after := _task_by_id(id)
	_check(int(after.get("runs", -1)) == 1, "delivery_recorded_as_run", after)
	_check(not after.has("runRequestedMs"), "delivery_clears_request", after)
	var again := _due(now)
	var still_owed := false
	for row in again:
		if String(row.get("id", "")) == id:
			still_owed = true
	_check(not still_owed, "delivered_occurrence_not_owed_again", again)

	var settled_tick: Dictionary = host.schedule_tick(now)
	_check(int(settled_tick.get("delivered", -1)) == 0, "second_tick_delivers_nothing", settled_tick)

	var history: Array = host.llm_history()
	var found_prompt := false
	for message in history:
		if String(message.get("content", "")).contains("G408_DELIVER"):
			found_prompt = true
	_check(found_prompt, "delivery_is_in_the_transcript")

	_data(_call("schedule.remove", {"id": id}))
	_check(_task_by_id(id).is_empty(), "delivery_task_removed")