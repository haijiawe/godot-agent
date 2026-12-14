#include "schedule/schedule_tools.h"

#include "schedule/schedule_store.h"

namespace agent {

namespace {

Dictionary _task_view(const ScheduleTask &p_task) {
	Dictionary out = p_task.to_dict();
	int64_t next = 0;
	if (p_task.next_after_ms(next)) {
		out["next_at"] = next;
		out["next_at_iso"] = schedule_format_ms(next);
	} else {
		out["next_at"] = 0;
		out["next_at_iso"] = "";
		out["note"] = "the rule has no further occurrences, or this version cannot read it";
	}
	return out;
}

} // namespace

ToolResult tool_schedule_add(ToolContext &p_ctx) {
	const String rule_text = String(p_ctx.args.get("rule", "")).strip_edges();
	const String prompt = String(p_ctx.args.get("prompt", "")).strip_edges();
	if (rule_text.is_empty()) {
		return ToolResult::failure("bad_args", "rule is required, e.g. \"FREQ=WEEKLY;BYDAY=MO,WE,FR;BYHOUR=9;BYMINUTE=0\"");
	}
	if (prompt.is_empty()) {
		return ToolResult::failure("bad_args", "prompt is required: it is the text delivered when the schedule fires");
	}
	// Parsed once here so a typo is refused when it is written, not silently
	// ignored at delivery time.
	const ScheduleRuleParse parsed = schedule_rule_parse(rule_text);
	if (!parsed.ok) {
		return ToolResult::failure("bad_args", parsed.error);
	}

	const int64_t now = schedule_now_ms();
	ScheduleTask task;
	task.id = schedule_new_id();
	if (task.id.is_empty()) {
		return ToolResult::failure("unsupported", "could not generate a task id");
	}
	task.rule = rule_text;
	task.prompt = prompt;
	task.target = String(p_ctx.args.get("target", "")).strip_edges();
	task.created_ms = now;
	const int64_t start = int64_t(p_ctx.args.get("start", 0));
	task.start_ms = start > 0 ? start : now;

	ScheduleStore store;
	String error;
	if (!store.add(task, error)) {
		return ToolResult::failure("schedule_failed", error);
	}
	int64_t next = 0;
	const bool has_next = task.next_after_ms(next);
	Dictionary data;
	data["ok"] = true;
	data["id"] = task.id;
	data["task"] = _task_view(task);
	data["path"] = store.get_path();
	data["starts_at_iso"] = schedule_format_ms(task.start_ms);
	if (has_next) {
		data["next_at_iso"] = schedule_format_ms(next);
	} else {
		data["next_at_iso"] = "";
		data["note"] = "the rule has no occurrence after its start instant";
	}
	return ToolResult::success(data);
}

ToolResult tool_schedule_list(ToolContext &p_ctx) {
	ScheduleStore store;
	Vector<ScheduleTask> tasks;
	String error;
	if (!store.load(tasks, error)) {
		return ToolResult::failure("schedule_failed", error);
	}
	Array rows;
	for (int i = 0; i < tasks.size(); i++) {
		rows.push_back(_task_view(tasks[i]));
	}
	const int64_t now = schedule_now_ms();
	Dictionary data;
	data["ok"] = true;
	data["path"] = store.get_path();
	data["count"] = rows.size();
	data["now_iso"] = schedule_format_ms(now);
	data["tasks"] = rows;
	return ToolResult::success(data);
}

ToolResult tool_schedule_due(ToolContext &p_ctx) {
	const int64_t requested = int64_t(p_ctx.args.get("now", 0));
	const int64_t now = requested > 0 ? requested : schedule_now_ms();
	ScheduleStore store;
	Vector<ScheduleStore::DueEntry> due;
	String error;
	if (!store.due(now, due, error)) {
		return ToolResult::failure("schedule_failed", error);
	}
	Array rows;
	for (int i = 0; i < due.size(); i++) {
		Dictionary row;
		row["id"] = due[i].task.id;
		row["at"] = due[i].at_ms;
		row["at_iso"] = schedule_format_ms(due[i].at_ms);
		row["rule"] = due[i].task.rule;
		row["prompt"] = due[i].task.prompt;
		row["target"] = due[i].task.target;
		row["runs"] = due[i].task.runs;
		row["manual"] = due[i].task.has_run_requested;
		rows.push_back(row);
	}
	Dictionary data;
	data["ok"] = true;
	data["now_iso"] = schedule_format_ms(now);
	data["count"] = rows.size();
	data["due"] = rows;
	if (rows.is_empty()) {
		data["note"] = "nothing is owed at this instant; the host delivers a due task and then records it with schedule.mark_run";
	}
	return ToolResult::success(data);
}

ToolResult tool_schedule_mark_run(ToolContext &p_ctx) {
	const String id = String(p_ctx.args.get("id", "")).strip_edges();
	if (id.is_empty()) {
		return ToolResult::failure("bad_args", "id is required");
	}
	const int64_t at = int64_t(p_ctx.args.get("at", 0));
	const int64_t stamp = at > 0 ? at : schedule_now_ms();
	ScheduleStore store;
	String error;
	if (!store.mark_run(id, stamp, error)) {
		return ToolResult::failure("schedule_failed", error);
	}
	ScheduleTask task;
	bool found = false;
	String read_error;
	if (!store.get(id, task, found, read_error) || !found) {
		return ToolResult::failure("schedule_failed", read_error.is_empty() ? "the task disappeared after it was recorded" : read_error);
	}
	Dictionary data;
	data["ok"] = true;
	data["task"] = _task_view(task);
	return ToolResult::success(data);
}

ToolResult tool_schedule_run_now(ToolContext &p_ctx) {
	const String id = String(p_ctx.args.get("id", "")).strip_edges();
	if (id.is_empty()) {
		return ToolResult::failure("bad_args", "id is required");
	}
	ScheduleStore store;
	String error;
	if (!store.request_run(id, schedule_now_ms(), error)) {
		return ToolResult::failure("schedule_failed", error);
	}
	ScheduleTask task;
	bool found = false;
	String read_error;
	if (!store.get(id, task, found, read_error) || !found) {
		return ToolResult::failure("schedule_failed", read_error.is_empty() ? "the task disappeared after it was queued" : read_error);
	}
	Dictionary data;
	data["ok"] = true;
	data["queued"] = true;
	data["task"] = _task_view(task);
	data["note"] = "the next tick delivers this task even if its rule is not due, then clears the request";
	return ToolResult::success(data);
}

ToolResult tool_schedule_pause(ToolContext &p_ctx) {
	const String id = String(p_ctx.args.get("id", "")).strip_edges();
	if (id.is_empty()) {
		return ToolResult::failure("bad_args", "id is required");
	}
	const bool paused = bool(p_ctx.args.get("paused", true));
	ScheduleStore store;
	String error;
	if (!store.set_paused(id, paused, error)) {
		return ToolResult::failure("schedule_failed", error);
	}
	ScheduleTask task;
	bool found = false;
	String read_error;
	if (!store.get(id, task, found, read_error) || !found) {
		return ToolResult::failure("schedule_failed", read_error.is_empty() ? "the task disappeared after it was paused" : read_error);
	}
	Dictionary data;
	data["ok"] = true;
	data["task"] = _task_view(task);
	return ToolResult::success(data);
}

ToolResult tool_schedule_remove(ToolContext &p_ctx) {
	const String id = String(p_ctx.args.get("id", "")).strip_edges();
	if (id.is_empty()) {
		return ToolResult::failure("bad_args", "id is required");
	}
	ScheduleStore store;
	String error;
	if (!store.remove(id, error)) {
		return ToolResult::failure("schedule_failed", error);
	}
	Dictionary data;
	data["ok"] = true;
	data["id"] = id;
	data["removed"] = true;
	return ToolResult::success(data);
}

} // namespace agent