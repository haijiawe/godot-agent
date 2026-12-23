/**************************************************************************/
/*  schedule_store.cpp                                                    */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#include "schedule/schedule_store.h"

#include "workspace/workspace_util.h"

#include "core/crypto/crypto.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/json.h"

namespace agent {

namespace {

const char *DEFAULT_PATH = "user://agent_schedules.json";
const char *PART_SCHEMA = "schema";
const char *PART_TASKS = "tasks";

String _read_text(const String &p_path, bool &r_exists, String &r_error) {
	r_exists = false;
	String read_path = p_path;
	if (!FileAccess::exists(read_path)) {
		const String backup = p_path + ".bak";
		if (!FileAccess::exists(backup)) {
			return String();
		}
		read_path = backup;
	}
	r_exists = true;
	Ref<FileAccess> file = FileAccess::open(read_path, FileAccess::READ);
	if (file.is_null()) {
		r_error = "cannot open " + read_path;
		return String();
	}
	return file->get_as_text();
}

} // namespace

String schedule_new_id() {
	Ref<Crypto> crypto = Crypto::create();
	if (crypto.is_null()) {
		return String();
	}
	// Sixteen bytes, sixteen hex pairs: the id is the identity in the file, so its
	// width is part of the format rather than a formatting accident.
	const PackedByteArray bytes = crypto->generate_random_bytes(16);
	if (bytes.size() != 16) {
		return String();
	}
	return String::hex_encode_buffer(bytes.ptr(), bytes.size());
}

Dictionary ScheduleTask::to_dict() const {
	Dictionary out;
	out["id"] = id;
	out["rule"] = rule;
	out["prompt"] = prompt;
	if (!target.is_empty()) {
		out["target"] = target;
	}
	out["createdMs"] = created_ms;
	out["startMs"] = start_ms;
	if (has_last_run) {
		out["lastRunMs"] = last_run_ms;
	}
	out["runs"] = runs;
	out["paused"] = paused;
	if (has_run_requested) {
		out["runRequestedMs"] = run_requested_ms;
	}
	out["sandbox"] = sandbox;
	return out;
}

bool ScheduleTask::from_dict(const Dictionary &p_dict, ScheduleTask &r_task, String &r_error) {
	r_task = ScheduleTask();
	r_task.id = String(p_dict.get("id", "")).strip_edges();
	if (r_task.id.is_empty()) {
		r_error = "a task without an id cannot be tracked";
		return false;
	}
	r_task.rule = String(p_dict.get("rule", "")).strip_edges();
	r_task.prompt = String(p_dict.get("prompt", "")).strip_edges();
	r_task.target = String(p_dict.get("target", "")).strip_edges();
	r_task.created_ms = int64_t(p_dict.get("createdMs", 0));
	r_task.start_ms = int64_t(p_dict.get("startMs", 0));
	if (p_dict.has("lastRunMs")) {
		r_task.last_run_ms = int64_t(p_dict.get("lastRunMs", 0));
		r_task.has_last_run = true;
	}
	r_task.runs = int(p_dict.get("runs", 0));
	r_task.paused = bool(p_dict.get("paused", false));
	if (p_dict.has("runRequestedMs")) {
		r_task.run_requested_ms = int64_t(p_dict.get("runRequestedMs", 0));
		r_task.has_run_requested = true;
	}
	const String sandbox = String(p_dict.get("sandbox", "")).strip_edges();
	// A file written before the field existed means the confined mode, and so
	// does a new task: a tick has nobody to ask.
	r_task.sandbox = sandbox.is_empty() ? String("workspace-write") : sandbox;
	if (r_task.start_ms == 0) {
		r_task.start_ms = r_task.created_ms;
	}
	return true;
}

bool ScheduleTask::next_after_ms(int64_t &r_at_ms) const {
	const ScheduleRuleParse parsed = schedule_rule_parse(rule);
	if (!parsed.ok) {
		return false;
	}
	// Searching from the last delivery is what makes a second `due` call in the
	// same minute return nothing instead of the same occurrence again.
	const int64_t after = has_last_run ? last_run_ms : start_ms;
	return schedule_rule_next_after(parsed.rule, start_ms, after, r_at_ms);
}

bool ScheduleTask::due_at(int64_t p_now_ms, int64_t &r_at_ms) const {
	int64_t at = 0;
	if (!next_after_ms(at)) {
		return false;
	}
	if (at > p_now_ms) {
		return false;
	}
	r_at_ms = at;
	return true;
}

ScheduleStore::ScheduleStore(const String &p_path) {
	path = p_path.is_empty() ? String(DEFAULT_PATH) : p_path;
}

bool ScheduleStore::load(Vector<ScheduleTask> &r_tasks, String &r_error) const {
	r_tasks.clear();
	bool exists = false;
	const String text = _read_text(path, exists, r_error);
	if (!r_error.is_empty()) {
		return false;
	}
	if (!exists) {
		// "No schedules yet" is the normal first state, not a failure.
		return true;
	}
	// An empty file is not an empty list: it is a file something truncated, and
	// reading it as "no tasks" would let the next save erase every schedule.
	if (text.strip_edges().is_empty()) {
		r_error = path + " is empty, not a task list";
		return false;
	}
	JSON json;
	if (json.parse(text) != OK) {
		r_error = path + " is not a task list: " + json.get_error_message() + " at line " + itos(json.get_error_line());
		return false;
	}
	const Variant root = json.get_data();
	if (root.get_type() != Variant::DICTIONARY) {
		r_error = path + " is not a task list: the root is not an object";
		return false;
	}
	const Dictionary dict = root;
	const Variant raw = dict.get("tasks", Array());
	if (raw.get_type() != Variant::ARRAY) {
		r_error = path + " is not a task list: `tasks` is not an array";
		return false;
	}
	const Array rows = raw;
	for (int i = 0; i < rows.size(); i++) {
		if (rows[i].get_type() != Variant::DICTIONARY) {
			r_error = path + " row " + itos(i) + " is not an object";
			return false;
		}
		ScheduleTask task;
		String row_error;
		if (!ScheduleTask::from_dict(rows[i], task, row_error)) {
			r_error = path + " row " + itos(i) + ": " + row_error;
			return false;
		}
		r_tasks.push_back(task);
	}
	return true;
}

bool ScheduleStore::save(const Vector<ScheduleTask> &p_tasks, String &r_error) const {
	Array rows;
	for (int i = 0; i < p_tasks.size(); i++) {
		rows.push_back(p_tasks[i].to_dict());
	}
	Dictionary root;
	root[PART_SCHEMA] = 1;
	root[PART_TASKS] = rows;
	String text = JSON::stringify(root, "\t");
	text += "\n";

	return workspace_util::write_text_file_atomic(path, text, true, r_error);
}

bool ScheduleStore::add(const ScheduleTask &p_task, String &r_error) const {
	if (p_task.id.is_empty()) {
		r_error = "the task has no id; a new id could not be generated";
		return false;
	}
	Vector<ScheduleTask> tasks;
	if (!load(tasks, r_error)) {
		return false;
	}
	for (int i = 0; i < tasks.size(); i++) {
		// Two rows with the same id would make mark_run ambiguous, so the
		// duplicate is refused instead of stacked.
		if (tasks[i].id == p_task.id) {
			r_error = "task " + p_task.id + " already exists";
			return false;
		}
	}
	tasks.push_back(p_task);
	return save(tasks, r_error);
}

bool ScheduleStore::remove(const String &p_id, String &r_error) const {
	Vector<ScheduleTask> tasks;
	if (!load(tasks, r_error)) {
		return false;
	}
	Vector<ScheduleTask> kept;
	for (int i = 0; i < tasks.size(); i++) {
		if (tasks[i].id != p_id) {
			kept.push_back(tasks[i]);
		}
	}
	if (kept.size() == tasks.size()) {
		r_error = "no task " + p_id;
		return false;
	}
	return save(kept, r_error);
}

bool ScheduleStore::get(const String &p_id, ScheduleTask &r_task, bool &r_found, String &r_error) const {
	r_found = false;
	Vector<ScheduleTask> tasks;
	if (!load(tasks, r_error)) {
		return false;
	}
	for (int i = 0; i < tasks.size(); i++) {
		if (tasks[i].id == p_id) {
			r_task = tasks[i];
			r_found = true;
			return true;
		}
	}
	return true;
}

bool ScheduleStore::due(int64_t p_now_ms, Vector<DueEntry> &r_due, String &r_error) const {
	r_due.clear();
	Vector<ScheduleTask> tasks;
	if (!load(tasks, r_error)) {
		return false;
	}
	for (int i = 0; i < tasks.size(); i++) {
		const ScheduleTask &task = tasks[i];
		// A manual "run now" is a one-off delivery: it wins over pause and over
		// the rule, and mark_run clears it after the turn opens.
		if (task.has_run_requested) {
			DueEntry entry;
			entry.task = task;
			entry.at_ms = task.run_requested_ms;
			r_due.push_back(entry);
			continue;
		}
		if (task.paused) {
			continue;
		}
		// A rule this version cannot read is left alone: it may have been written
		// by a newer version, and the task is still the operator's.
		int64_t at = 0;
		if (!task.due_at(p_now_ms, at)) {
			continue;
		}
		DueEntry entry;
		entry.task = task;
		entry.at_ms = at;
		r_due.push_back(entry);
	}
	// Oldest first: a task that slept through several occurrences owes the
	// oldest one first instead of silently losing the rest.
	for (int i = 1; i < r_due.size(); i++) {
		const DueEntry value = r_due[i];
		int j = i - 1;
		while (j >= 0 && (r_due[j].at_ms > value.at_ms || (r_due[j].at_ms == value.at_ms && r_due[j].task.id > value.task.id))) {
			r_due.write[j + 1] = r_due[j];
			j--;
		}
		r_due.write[j + 1] = value;
	}
	return true;
}

bool ScheduleStore::mark_run(const String &p_id, int64_t p_at_ms, String &r_error) const {
	Vector<ScheduleTask> tasks;
	if (!load(tasks, r_error)) {
		return false;
	}
	bool found = false;
	for (int i = 0; i < tasks.size(); i++) {
		if (tasks[i].id != p_id) {
			continue;
		}
		tasks.write[i].last_run_ms = p_at_ms;
		tasks.write[i].has_last_run = true;
		tasks.write[i].runs = tasks[i].runs + 1;
		tasks.write[i].has_run_requested = false;
		tasks.write[i].run_requested_ms = 0;
		found = true;
		break;
	}
	if (!found) {
		r_error = "no task " + p_id;
		return false;
	}
	return save(tasks, r_error);
}

bool ScheduleStore::set_paused(const String &p_id, bool p_paused, String &r_error) const {
	Vector<ScheduleTask> tasks;
	if (!load(tasks, r_error)) {
		return false;
	}
	bool found = false;
	for (int i = 0; i < tasks.size(); i++) {
		if (tasks[i].id == p_id) {
			tasks.write[i].paused = p_paused;
			found = true;
			break;
		}
	}
	if (!found) {
		r_error = "no task " + p_id;
		return false;
	}
	return save(tasks, r_error);
}

bool ScheduleStore::request_run(const String &p_id, int64_t p_now_ms, String &r_error) const {
	Vector<ScheduleTask> tasks;
	if (!load(tasks, r_error)) {
		return false;
	}
	bool found = false;
	for (int i = 0; i < tasks.size(); i++) {
		if (tasks[i].id == p_id) {
			tasks.write[i].run_requested_ms = p_now_ms;
			tasks.write[i].has_run_requested = true;
			found = true;
			break;
		}
	}
	if (!found) {
		r_error = "no task " + p_id;
		return false;
	}
	return save(tasks, r_error);
}

} // namespace agent
