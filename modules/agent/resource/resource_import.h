#pragma once

#include "core/string/ustring.h"
#include "core/templates/vector.h"
#include "core/variant/dictionary.h"

#include <cstdint>

namespace agent {

// Frame-sliced resource import queue.
//
// The only thread that touches EditorFileSystem is the main thread, so
// "asynchronous" here means: return a task id immediately, then import one
// source file per task per frame inside a 2 ms budget. This is deliberately
// not a worker-thread pool: EditorFileSystem and the importers it calls are
// main-thread objects.
//
// Tasks are owned by this queue, not by the tool call that submitted them.
// A tool call returns before the work is done, so its stack cannot hold state.
class ResourceImportQueue {
public:
	static constexpr int kMaxActiveTasks = 8;
	static constexpr int kMaxPathsPerTask = 256;
	static constexpr int64_t kFrameBudgetUsec = 2000;
	static constexpr int kKeepFinishedTasks = 32;

	// Returns an empty string and fills r_error when the queue is full or the
	// path list is invalid. Paths must already be sandbox-resolved and checked
	// for existence by the caller (that way a multi-path request never starts
	// with a partial set).
	//
	// p_max_paths lets project-wide scans submit more than one manual batch in
	// a single task. p_compact keeps status() from returning thousands of paths
	// on every poll: only the first 20 are included and truncated_preview is set.
	String submit(const String &p_session_id, const Vector<String> &p_paths, String &r_error, int p_max_paths = kMaxPathsPerTask, bool p_compact = false);

	// Looks up a task owned by p_session_id. Returns false when the id is
	// unknown or belongs to another session.
	bool status(const String &p_task_id, const String &p_session_id, Dictionary &r_status) const;

	// Synchronous import used by resource.import(async=false). It still goes
	// through the same one-file validation path as the queue; each result says
	// whether that one source file imported. Returns false if any file failed,
	// with r_error describing the first failure.
	bool import_now(const Vector<String> &p_paths, Array &r_results, String &r_error);

	// Main thread, once per process frame. Imports at most one file per task
	// and stops once the frame budget is used.
	void tick();

	// Drops queued/running tasks when their session closes.
	void release_session(const String &p_session_id);

	// Drops all tasks during module teardown.
	void clear();

	int active_count() const;
	int task_count() const { return int(tasks_.size()); }

private:
	struct Task {
		String id;
		String session_id;
		Vector<String> paths;
		int next_index = 0;
		String status = "queued"; // queued | running | done | failed
		String error;
		uint64_t started_usec = 0;
		uint64_t finished_usec = 0;
		uint64_t last_step_usec = 0;
		bool compact_paths = false;
	};

	bool _import_one(const String &p_path, String &r_error);
	void _finish(Task &r_task, bool p_ok, const String &p_error);
	void _prune_finished();

	Vector<Task> tasks_;
	uint64_t next_id_ = 1;
};

} // namespace agent
