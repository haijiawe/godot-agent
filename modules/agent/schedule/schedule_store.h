#pragma once

#include "core/object/object.h"
#include "schedule/schedule_rule.h"

namespace agent {

// One schedule entry. The rule is kept as the operator typed it, not as its
// parsed form, so a later version that understands more parts can re-read the
// same file without a migration. Nothing in here asks a clock, a session or a
// model anything: every field a delivery decision needs is a field.
struct ScheduleTask {
	String id;
	String rule;
	String prompt;
	// Chat to deliver into; empty means the active chat.
	String target;
	int64_t created_ms = 0;
	// DTSTART: the rule is anchored here and this instant is never delivered.
	int64_t start_ms = 0;
	// Where the next search begins. `has_last_run` false means nothing has been
	// delivered yet.
	int64_t last_run_ms = 0;
	bool has_last_run = false;
	int runs = 0;
	bool paused = false;
	// A queued "run now": the next tick delivers this task even when its rule is
	// not due, then clears the field.
	int64_t run_requested_ms = 0;
	bool has_run_requested = false;
	// Stored with the task, not read from live config at tick time: changing the
	// global default later must not silently widen an unattended task.
	String sandbox = "workspace-write";

	Dictionary to_dict() const;
	static bool from_dict(const Dictionary &p_dict, ScheduleTask &r_task, String &r_error);

	// The next occurrence, or false when the rule cannot be read or has no more.
	bool next_after_ms(int64_t &r_at_ms) const;
	// The occurrence owed at `p_now_ms`, if there is one.
	bool due_at(int64_t p_now_ms, int64_t &r_at_ms) const;
};

// The on-disk registry: a single JSON file listing every task. Schedules
// outlive the conversation that created them, which is why they are stored
// apart from any session log. Saves write a neighbour file and rename it over
// the target, so a reader never sees half a list.
class ScheduleStore {
public:
	struct DueEntry {
		ScheduleTask task;
		int64_t at_ms = 0;
	};

	explicit ScheduleStore(const String &p_path = String());

	String get_path() const { return path; }

	bool load(Vector<ScheduleTask> &r_tasks, String &r_error) const;
	bool save(const Vector<ScheduleTask> &p_tasks, String &r_error) const;
	bool add(const ScheduleTask &p_task, String &r_error) const;
	bool remove(const String &p_id, String &r_error) const;
	bool get(const String &p_id, ScheduleTask &r_task, bool &r_found, String &r_error) const;
	// Every task whose next occurrence is at or before `p_now_ms`, oldest first.
	bool due(int64_t p_now_ms, Vector<DueEntry> &r_due, String &r_error) const;
	bool mark_run(const String &p_id, int64_t p_at_ms, String &r_error) const;
	bool set_paused(const String &p_id, bool p_paused, String &r_error) const;
	bool request_run(const String &p_id, int64_t p_now_ms, String &r_error) const;

private:
	String path;
};

String schedule_new_id();

} // namespace agent