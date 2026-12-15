#include "resource/resource_import.h"

#include "agent_host.h"

#include "core/io/config_file.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/os/os.h"

#ifdef TOOLS_ENABLED
#include "core/io/resource_importer.h"
#include "editor/file_system/editor_file_system.h"
#endif

namespace agent {

String ResourceImportQueue::submit(const String &p_session_id, const Vector<String> &p_paths, String &r_error, int p_max_paths, bool p_compact) {
	if (p_paths.is_empty()) {
		r_error = "paths must not be empty";
		return String();
	}
	if (p_max_paths <= 0 || int(p_paths.size()) > p_max_paths) {
		r_error = vformat("at most %d paths can be imported by one task", p_max_paths);
		return String();
	}
	if (active_count() >= kMaxActiveTasks) {
		r_error = vformat("already %d import tasks are active (max %d)", active_count(), kMaxActiveTasks);
		return String();
	}

	Task task;
	task.id = "imp" + itos(int64_t(next_id_++));
	task.session_id = p_session_id;
	task.paths = p_paths;
	task.compact_paths = p_compact;
	task.started_usec = OS::get_singleton()->get_ticks_usec();
	tasks_.push_back(task);
	_prune_finished();
	if (AgentHost *host = AgentHost::get_singleton()) {
		Dictionary data;
		data["task_id"] = task.id;
		data["total"] = int(task.paths.size());
		data["completed"] = 0;
		data["percent"] = 0.0;
		data["status"] = "queued";
		host->emit_event("task.queued", data);
	}
	return tasks_[tasks_.size() - 1].id;
}

bool ResourceImportQueue::status(const String &p_task_id, const String &p_session_id, Dictionary &r_status) const {
	for (const Task &task : tasks_) {
		if (task.id != p_task_id || task.session_id != p_session_id) {
			continue;
		}
		const uint64_t now = OS::get_singleton()->get_ticks_usec();
		const uint64_t end = task.finished_usec != 0 ? task.finished_usec : now;
		Array paths;
		const int path_limit = task.compact_paths ? MIN(20, int(task.paths.size())) : int(task.paths.size());
		for (int i = 0; i < path_limit; i++) {
			paths.push_back(task.paths[i]);
		}
		r_status["task_id"] = task.id;
		r_status["status"] = task.status;
		r_status["done"] = task.next_index;
		r_status["total"] = int(task.paths.size());
		r_status["paths"] = paths;
		if (task.compact_paths && int(task.paths.size()) > path_limit) {
			r_status["truncated_preview"] = true;
		}
		r_status["ms"] = double(end - task.started_usec) / 1000.0;
		r_status["last_step_ms"] = double(task.last_step_usec) / 1000.0;
		if (!task.error.is_empty()) {
			r_status["error"] = task.error;
		}
		return true;
	}
	return false;
}

bool ResourceImportQueue::import_now(const Vector<String> &p_paths, Array &r_results, String &r_error) {
	r_results = Array();
	bool all_ok = true;
	for (const String &path : p_paths) {
		const uint64_t started = OS::get_singleton()->get_ticks_usec();
		String error;
		const bool ok = _import_one(path, error);
		const uint64_t elapsed = OS::get_singleton()->get_ticks_usec() - started;
		Dictionary result;
		result["path"] = path;
		result["ok"] = ok;
		result["ms"] = double(elapsed) / 1000.0;
		if (!ok) {
			result["error"] = error;
			if (all_ok) {
				r_error = error;
			}
			all_ok = false;
		}
		r_results.push_back(result);
	}
	return all_ok;
}

void ResourceImportQueue::tick() {
	if (tasks_.is_empty()) {
		return;
	}

#ifdef TOOLS_ENABLED
	EditorFileSystem *file_system = EditorFileSystem::get_singleton();
	if (file_system == nullptr) {
		// The editor filesystem is created after module initialization and
		// disappears while projects are switching. Keep tasks queued instead
		// of turning a transient "not ready yet" into a permanent failure.
		return;
	}

	const uint64_t frame_started = OS::get_singleton()->get_ticks_usec();
	for (int i = 0; i < int(tasks_.size()); i++) {
		Task &task = tasks_.ptrw()[i];
		if (task.status == "done" || task.status == "failed") {
			continue;
		}
		if (task.next_index >= int(task.paths.size())) {
			_finish(task, true, String());
			continue;
		}

		task.status = "running";
		const uint64_t step_started = OS::get_singleton()->get_ticks_usec();
		const String path = task.paths[task.next_index];
		String error;
		const bool ok = _import_one(path, error);
		task.last_step_usec = OS::get_singleton()->get_ticks_usec() - step_started;

		if (!ok) {
			_finish(task, false, error);
		} else {
			task.next_index++;
			if (task.next_index >= int(task.paths.size())) {
				_finish(task, true, String());
			}
		}
		if (AgentHost *host = AgentHost::get_singleton()) {
			Dictionary data;
			data["task_id"] = task.id;
			data["total"] = int(task.paths.size());
			data["completed"] = task.next_index;
			data["percent"] = task.paths.is_empty() ? 100.0 : double(task.next_index) * 100.0 / double(task.paths.size());
			data["status"] = task.status;
			data["last_path"] = path;
			data["last_ok"] = ok;
			data["step_ms"] = double(task.last_step_usec) / 1000.0;
			data["elapsed_ms"] = double(OS::get_singleton()->get_ticks_usec() - task.started_usec) / 1000.0;
			host->emit_event("task.progress", data);
		}

		const uint64_t elapsed = OS::get_singleton()->get_ticks_usec() - frame_started;
		if (int64_t(elapsed) >= kFrameBudgetUsec) {
			break;
		}
	}
#else
	// A template/game build has no EditorFileSystem and therefore no import
	// pipeline. Fail queued tasks explicitly rather than leaving a task id
	// that can never become done.
	for (int i = 0; i < int(tasks_.size()); i++) {
		Task &task = tasks_.ptrw()[i];
		if (task.status == "done" || task.status == "failed") {
			continue;
		}
		_finish(task, false, "resource import requires an editor build");
	}
#endif

	_prune_finished();
}

bool ResourceImportQueue::_import_one(const String &p_path, String &r_error) {
#ifdef TOOLS_ENABLED
	if (!FileAccess::exists(p_path)) {
		r_error = vformat("source file no longer exists: %s", p_path);
		return false;
	}

	EditorFileSystem *file_system = EditorFileSystem::get_singleton();
	if (file_system == nullptr) {
		r_error = "editor filesystem is not ready";
		return false;
	}

	// A file written after the initial scan is not in EditorFileSystem yet.
	// update_file() asks the editor to notice it; if that still fails, report
	// the precondition instead of calling reimport_files() on an unknown path
	// (which only prints an error and returns void).
	if (file_system->find_file(p_path, nullptr) == nullptr) {
		file_system->update_file(p_path);
		if (file_system->find_file(p_path, nullptr) == nullptr) {
			r_error = vformat("source file is not in the editor filesystem: %s", p_path);
			return false;
		}
	}

	const String sidecar = p_path + ".import";
	bool had_sidecar = false;
	String old_sidecar;
	if (FileAccess::exists(sidecar)) {
		Error read_error = OK;
		old_sidecar = FileAccess::get_file_as_string(sidecar, &read_error);
		if (read_error != OK) {
			r_error = vformat("could not snapshot %s.import (error %d)", p_path, int(read_error));
			return false;
		}
		had_sidecar = true;
	}

	// A failed import must not leave a half-written sidecar behind: restore the
	// pre-call bytes, or remove the one the failed import created. This is best
	// effort, not a guarantee: the editor rescans a corrupt source on its own
	// schedule and rewrites the sidecar with valid=false to record that failure,
	// so callers must treat the marker as the editor's honest state, not as
	// corruption. The source file itself is never written by this queue, so its
	// sha256 cannot change because of an import failure.
	auto fail_and_restore = [&](const String &p_error) {
		if (had_sidecar) {
			Ref<FileAccess> file = FileAccess::open(sidecar, FileAccess::WRITE);
			if (file.is_valid()) {
				file->store_string(old_sidecar);
			}
		} else if (FileAccess::exists(sidecar)) {
			DirAccess::remove_absolute(sidecar);
		}
		r_error = p_error;
		return false;
	};

	Vector<String> one;
	one.push_back(p_path);
	file_system->reimport_files(one);

	if (!FileAccess::exists(sidecar)) {
		return fail_and_restore(vformat("importer did not produce %s.import", p_path));
	}

	Ref<ConfigFile> config;
	config.instantiate();
	const Error load_error = config->load(sidecar);
	if (load_error != OK) {
		return fail_and_restore(vformat("could not read %s.import (error %d)", p_path, int(load_error)));
	}
	if (config->has_section_key("remap", "valid") && !bool(config->get_value("remap", "valid"))) {
		return fail_and_restore(vformat("importer marked %s.import as valid=false", p_path));
	}
	if (config->has_section_key("remap", "path")) {
		const String imported = config->get_value("remap", "path");
		if (!imported.is_empty() && !FileAccess::exists(imported)) {
			return fail_and_restore(vformat("importer did not write %s", imported));
		}
	}
	return true;
#else
	r_error = "resource import requires an editor build";
	return false;
#endif
}

void ResourceImportQueue::_finish(Task &r_task, bool p_ok, const String &p_error) {
	r_task.status = p_ok ? "done" : "failed";
	r_task.error = p_error;
	r_task.finished_usec = OS::get_singleton()->get_ticks_usec();
	if (AgentHost *host = AgentHost::get_singleton()) {
		Dictionary data;
		data["task_id"] = r_task.id;
		data["ok"] = p_ok;
		data["status"] = r_task.status;
		data["error"] = p_error;
		data["total"] = int(r_task.paths.size());
		data["completed"] = r_task.next_index;
		data["percent"] = r_task.paths.is_empty() ? 100.0 : double(r_task.next_index) * 100.0 / double(r_task.paths.size());
		data["elapsed_ms"] = double(r_task.finished_usec - r_task.started_usec) / 1000.0;
		host->emit_event("task.finished", data);
	}
}

void ResourceImportQueue::_prune_finished() {
	const int cap = kMaxActiveTasks + kKeepFinishedTasks;
	while (int(tasks_.size()) > cap) {
		int victim = -1;
		for (int i = 0; i < int(tasks_.size()); i++) {
			if (tasks_[i].status == "done" || tasks_[i].status == "failed") {
				victim = i;
				break;
			}
		}
		if (victim < 0) {
			break;
		}
		tasks_.remove_at(victim);
	}
}

void ResourceImportQueue::release_session(const String &p_session_id) {
	for (int i = int(tasks_.size()) - 1; i >= 0; i--) {
		if (tasks_[i].session_id == p_session_id) {
			tasks_.remove_at(i);
		}
	}
}

void ResourceImportQueue::clear() {
	tasks_.clear();
}

int ResourceImportQueue::active_count() const {
	int count = 0;
	for (const Task &task : tasks_) {
		if (task.status == "queued" || task.status == "running") {
			count++;
		}
	}
	return count;
}

} // namespace agent
