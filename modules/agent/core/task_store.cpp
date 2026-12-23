/**************************************************************************/
/*  task_store.cpp                                                        */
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

#include "core/task_store.h"

#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/file_access_compressed.h"
#include "core/io/file_access_encrypted.h"
#include "core/io/json.h"
#include "core/os/os.h"
#include "core/os/time.h"
#include "core/templates/hash_set.h"

namespace agent {

namespace {

constexpr const char *TASK_STORE_PATH = "user://agent_tasks.json";

int64_t _now_ms() {
	// Persisted timestamps must stay meaningful across editor restarts; engine
	// ticks restart from zero, so use the Unix epoch like ChatStore/archives do.
	return int64_t(Time::get_singleton()->get_unix_time_from_system() * 1000.0);
}

bool _valid_task_json_path(const String &p_path, const String &p_field, String &r_error) {
	if (p_path.length() > 512) {
		r_error = p_field + " is too long";
		return false;
	}
	if (!p_path.begins_with("user://agent/")) {
		r_error = p_field + " must stay under user://agent/";
		return false;
	}
	if (!p_path.ends_with(".json")) {
		r_error = p_field + " must end with .json";
		return false;
	}
	if (p_path.contains("..") || p_path.contains("\\")) {
		r_error = p_field + " must not contain '..' or backslashes";
		return false;
	}
	return true;
}

bool _valid_restored_task(const Dictionary &p_task, String &r_error) {
	const Variant id = p_task.get("id", Variant());
	if (id.get_type() != Variant::STRING || String(id).strip_edges().is_empty()) {
		r_error = "task id must be a non-empty string";
		return false;
	}
	const String state = String(p_task.get("state", String()));
	if (state != "planning" && state != "executing" && state != "verifying" &&
			state != "repairing" && state != "done" && state != "failed") {
		r_error = "task state is not recognized";
		return false;
	}
	if (p_task.get("steps", Variant()).get_type() != Variant::ARRAY) {
		r_error = "task steps must be an array";
		return false;
	}
	if (p_task.get("acceptance", Variant()).get_type() != Variant::ARRAY) {
		r_error = "task acceptance must be an array";
		return false;
	}
	const Variant created = p_task.get("created_at", Variant());
	const Variant updated = p_task.get("updated_at", Variant());
	if ((created.get_type() != Variant::INT && created.get_type() != Variant::FLOAT) ||
			(updated.get_type() != Variant::INT && updated.get_type() != Variant::FLOAT)) {
		r_error = "task timestamps must be numbers";
		return false;
	}
	return true;
}

bool _read_task_archive_root(const String &p_path, const String &p_password, Dictionary &r_root, String &r_error) {
	Ref<FileAccess> raw = FileAccess::open(p_path, FileAccess::READ);
	if (raw.is_null()) {
		r_error = "could not open the archive";
		return false;
	}
	const uint64_t length = raw->get_length();
	String text;
	if (length >= 4) {
		uint8_t magic[4];
		raw->get_buffer(magic, 4);
		raw->seek(0);
		const String marker = String::chr(magic[0]) + String::chr(magic[1]) + String::chr(magic[2]) + String::chr(magic[3]);
		if (marker == "GDEC") {
			if (p_password.is_empty()) {
				r_error = "archive is encrypted; restore_password is required";
				return false;
			}
			Ref<FileAccessEncrypted> encrypted;
			encrypted.instantiate();
			const Error error = encrypted->open_and_parse_password(raw, p_password, FileAccessEncrypted::MODE_READ);
			if (error != OK) {
				r_error = "archive password is wrong or the archive is corrupt";
				return false;
			}
			text = encrypted->get_as_text();
			encrypted->close();
		} else if (marker == "TASK") {
			Ref<FileAccessCompressed> compressed;
			compressed.instantiate();
			compressed->configure("TASK");
			const Error error = compressed->open_internal(p_path, FileAccess::READ);
			if (error != OK) {
				r_error = "compressed archive is corrupt";
				return false;
			}
			text = compressed->get_as_text();
			compressed->close();
		} else {
			text = raw->get_as_text();
		}
	} else {
		text = raw->get_as_text();
	}
	raw->close();

	JSON json;
	if (text.strip_edges().is_empty() || json.parse(text) != OK || json.get_data().get_type() != Variant::DICTIONARY) {
		r_error = "archive is not a JSON object";
		return false;
	}
	r_root = json.get_data();
	return true;
}

bool _write_task_archive(const String &p_path, const Array &p_tasks, bool p_compress, const String &p_password, String &r_error) {
	Array stored;
	if (FileAccess::exists(p_path)) {
		Dictionary existing_root;
		if (!_read_task_archive_root(p_path, p_password, existing_root, r_error)) {
			return false;
		}
		const Variant existing = existing_root.get("tasks", Variant());
		if (existing.get_type() != Variant::ARRAY) {
			r_error = "existing archive has no tasks array";
			return false;
		}
		stored = existing;
	}

	HashSet<String> seen;
	for (int i = 0; i < stored.size(); i++) {
		if (stored[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const String id = String(Dictionary(stored[i]).get("id", String()));
		if (!id.is_empty()) {
			seen.insert(id);
		}
	}
	for (int i = 0; i < p_tasks.size(); i++) {
		if (p_tasks[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary task = p_tasks[i];
		const String id = String(task.get("id", String()));
		if (!id.is_empty() && seen.has(id)) {
			continue;
		}
		stored.push_back(task.duplicate(true));
		if (!id.is_empty()) {
			seen.insert(id);
		}
	}

	Dictionary root;
	root["version"] = 1;
	root["archived_at"] = int64_t(Time::get_singleton()->get_unix_time_from_system() * 1000.0);
	root["task_count"] = stored.size();
	root["tasks"] = stored;

	const String dir = p_path.get_base_dir();
	if (!DirAccess::dir_exists_absolute(dir)) {
		const Error dir_error = DirAccess::make_dir_recursive_absolute(dir);
		if (dir_error != OK) {
			r_error = "could not create the archive directory";
			return false;
		}
	}
	if (!p_password.is_empty()) {
		Ref<FileAccess> base = FileAccess::open(p_path, FileAccess::WRITE);
		if (base.is_null()) {
			r_error = "could not open archive_path for writing";
			return false;
		}
		Ref<FileAccessEncrypted> encrypted;
		encrypted.instantiate();
		const Error error = encrypted->open_and_parse_password(base, p_password, FileAccessEncrypted::MODE_WRITE_AES256);
		if (error != OK) {
			r_error = "could not initialize the encrypted archive";
			base->close();
			return false;
		}
		encrypted->store_string(JSON::stringify(root, "\t"));
		encrypted->close();
		base->close();
		return true;
	}
	if (p_compress) {
		Ref<FileAccessCompressed> compressed;
		compressed.instantiate();
		compressed->configure("TASK", Compression::MODE_ZSTD, 8192);
		const Error error = compressed->open_internal(p_path, FileAccess::WRITE);
		if (error != OK) {
			r_error = "could not open archive_path for compressed writing";
			return false;
		}
		compressed->store_string(JSON::stringify(root, "\t"));
		compressed->close();
		return true;
	}
	Ref<FileAccess> file = FileAccess::open(p_path, FileAccess::WRITE);
	if (file.is_null()) {
		r_error = "could not open archive_path for writing";
		return false;
	}
	file->store_string(JSON::stringify(root, "\t"));
	file->close();
	return true;
}

// A step may declare a top-level subset of the tool arguments it expects. The
// comparison reuses args_digest() so int/float normalization stays identical to
// the confirmation gate and audit log. Empty match means "any args for this
// tool", which keeps simple plans working unchanged.
bool _step_args_match(const Dictionary &p_match, const Dictionary &p_args) {
	for (const KeyValue<Variant, Variant> &E : p_match) {
		const String key = E.key;
		if (!p_args.has(key)) {
			return false;
		}
		Dictionary expected;
		Dictionary actual;
		expected[key] = E.value;
		actual[key] = p_args[key];
		if (args_digest(expected) != args_digest(actual)) {
			return false;
		}
	}
	return true;
}

} // namespace

TaskStore::TaskStore() {
	_load();
}

void TaskStore::_load() {
	auto parse_root = [](const String &p_text, Dictionary &r_root) -> bool {
		if (p_text.strip_edges().is_empty()) {
			return false;
		}
		JSON json;
		if (json.parse(p_text) != OK || json.get_data().get_type() != Variant::DICTIONARY) {
			return false;
		}
		r_root = json.get_data();
		return true;
	};
	auto load_candidate = [&](const String &p_path, Dictionary &r_root) -> bool {
		if (!FileAccess::exists(p_path)) {
			return false;
		}
		Error read_error = OK;
		const String text = FileAccess::get_file_as_string(p_path, &read_error);
		if (read_error != OK) {
			ERR_PRINT(vformat("agent task store is unreadable (%d): %s", int(read_error), p_path));
			return false;
		}
		return parse_root(text, r_root);
	};
	Dictionary root;
	bool parsed = load_candidate(TASK_STORE_PATH, root);
	if (!parsed) {
		// A crash between moving the old file aside and renaming the new one can
		// leave no main file, and an interrupted write can leave a torn main file.
		// Fall back to the last complete atomic backup in both cases.
		const String backup = String(TASK_STORE_PATH) + ".bak";
		parsed = load_candidate(backup, root);
	}
	if (!parsed) {
		return;
	}
	const Variant raw_tasks = root.get("tasks", Variant());
	if (raw_tasks.get_type() == Variant::DICTIONARY) {
		const Dictionary stored = raw_tasks;
		for (const KeyValue<Variant, Variant> &E : stored) {
			if (E.key.get_type() != Variant::STRING || E.value.get_type() != Variant::DICTIONARY) {
				continue;
			}
			tasks[String(E.key)] = Dictionary(E.value);
		}
	}
	const Variant raw_counter = root.get("counter", Variant());
	if (raw_counter.get_type() == Variant::INT) {
		counter = uint64_t(int64_t(raw_counter));
	} else if (raw_counter.get_type() == Variant::FLOAT) {
		counter = uint64_t(int64_t(double(raw_counter)));
	}
	// Older files may predate the counter field; never reuse an existing id.
	for (const KeyValue<String, Dictionary> &E : tasks) {
		const String id = E.key;
		if (id.begins_with("task-")) {
			const uint64_t value = id.substr(5).to_int();
			if (value > counter) {
				counter = value;
			}
		}
	}
}

void TaskStore::_save() const {
	const String lock_dir = String(TASK_STORE_PATH) + ".lock";
	bool locked = false;
	for (int attempt = 0; attempt < 100; attempt++) {
		if (DirAccess::make_dir_absolute(lock_dir) == OK) {
			locked = true;
			break;
		}
		if (DirAccess::dir_exists_absolute(lock_dir) &&
				Time::get_singleton()->get_unix_time_from_system() - double(FileAccess::get_modified_time(lock_dir)) / 1000.0 > 10.0) {
			DirAccess::remove_absolute(lock_dir);
		}
		OS::get_singleton()->delay_usec(10000);
	}
	if (!locked) {
		// Another editor process is writing. Never truncate its fresh state.
		return;
	}

	Dictionary root;
	Dictionary stored;
	for (const KeyValue<String, Dictionary> &E : tasks) {
		stored[E.key] = E.value;
	}
	root["version"] = 1;
	root["counter"] = int64_t(counter);
	root["tasks"] = stored;
	const String path = TASK_STORE_PATH;
	const String tmp = path + ".tmp";
	const String backup = path + ".bak";
	Ref<FileAccess> file = FileAccess::open(tmp, FileAccess::WRITE);
	bool written = false;
	if (file.is_valid()) {
		file->store_string(JSON::stringify(root, "\t"));
		file->flush();
		file->close();
		written = true;
	}
	if (written) {
		if (FileAccess::exists(backup)) {
			DirAccess::remove_absolute(backup);
		}
		if (FileAccess::exists(path) && DirAccess::rename_absolute(path, backup) != OK) {
			DirAccess::remove_absolute(tmp);
			written = false;
		}
		if (written && DirAccess::rename_absolute(tmp, path) != OK) {
			if (!FileAccess::exists(path) && FileAccess::exists(backup)) {
				DirAccess::rename_absolute(backup, path);
			}
			DirAccess::remove_absolute(tmp);
			written = false;
		}
	} else {
		DirAccess::remove_absolute(tmp);
	}
	DirAccess::remove_absolute(lock_dir);
}

String TaskStore::_next_id() {
	return "task-" + itos(int64_t(++counter));
}

Dictionary TaskStore::_public_task(const Dictionary &p_task, bool p_include_steps) const {
	Dictionary out;
	out["task_id"] = p_task.get("id", "");
	out["title"] = p_task.get("title", "");
	out["state"] = p_task.get("state", "planning");
	out["created_at"] = p_task.get("created_at", int64_t(0));
	out["updated_at"] = p_task.get("updated_at", int64_t(0));
	const Array steps = p_task.get("steps", Array());
	out["step_count"] = steps.size();
	if (p_include_steps) {
		out["steps"] = steps;
	}
	const Array acceptance = p_task.get("acceptance", Array());
	out["acceptance"] = acceptance;
	int passed = 0;
	for (int i = 0; i < acceptance.size(); i++) {
		if (acceptance[i].get_type() == Variant::DICTIONARY && bool(Dictionary(acceptance[i]).get("passed", false))) {
			passed++;
		}
	}
	out["acceptance_count"] = acceptance.size();
	out["acceptance_passed"] = passed;
	out["checkpoint_ids"] = p_task.get("checkpoint_ids", Array());
	out["last_tool"] = p_task.get("last_tool", Dictionary());
	return out;
}

Array TaskStore::_available_ids(const String &p_session_id) const {
	Array out;
	for (const KeyValue<String, Dictionary> &E : tasks) {
		if (String(E.value.get("owner_session", String())) == p_session_id) {
			out.push_back(E.key);
		}
	}
	return out;
}

Dictionary *TaskStore::_find_task(const String &p_task_id) {
	return tasks.getptr(p_task_id);
}

const Dictionary *TaskStore::_find_task(const String &p_task_id) const {
	return tasks.getptr(p_task_id);
}

ToolResult TaskStore::plan(const String &p_session_id, const Dictionary &p_args, bool p_dry_run) {
	const String title = String(p_args.get("title", String())).strip_edges();
	if (title.is_empty()) {
		Dictionary data;
		data["param"] = "title";
		data["fix"] = "give the plan a short human-readable title";
		return ToolResult::failure("invalid_params", "task.plan needs a non-empty title", data);
	}
	const Variant raw_steps_value = p_args.get("steps", Variant());
	if (raw_steps_value.get_type() != Variant::ARRAY) {
		Dictionary data;
		data["param"] = "steps";
		data["expected"] = "array of {id?, intent, tool?} objects";
		return ToolResult::failure("invalid_params", "steps must be an array", data);
	}
	const Array raw_steps = raw_steps_value;
	if (raw_steps.is_empty() || raw_steps.size() > 64) {
		Dictionary data;
		data["param"] = "steps";
		data["count"] = raw_steps.size();
		data["expected"] = "1..64 steps";
		return ToolResult::failure("invalid_params", "a plan needs between 1 and 64 steps", data);
	}

	Array steps;
	Vector<String> step_ids;
	for (int i = 0; i < raw_steps.size(); i++) {
		if (raw_steps[i].get_type() != Variant::DICTIONARY) {
			Dictionary data;
			data["index"] = i;
			data["fix"] = "each step must be an object";
			return ToolResult::failure("invalid_params", "step is not an object", data);
		}
		const Dictionary raw = raw_steps[i];
		const String intent = String(raw.get("intent", String())).strip_edges();
		if (intent.is_empty()) {
			Dictionary data;
			data["index"] = i;
			data["param"] = "intent";
			return ToolResult::failure("invalid_params", "each step needs a non-empty intent", data);
		}
		String id = String(raw.get("id", String())).strip_edges();
		if (id.is_empty()) {
			id = "s" + itos(i + 1);
		}
		if (step_ids.has(id)) {
			Dictionary data;
			data["index"] = i;
			data["id"] = id;
			return ToolResult::failure("invalid_params", "step ids must be unique", data);
		}
		step_ids.push_back(id);

		Dictionary match;
		const Variant raw_match = raw.get("match", Variant());
		if (raw_match.get_type() != Variant::NIL) {
			if (raw_match.get_type() != Variant::DICTIONARY) {
				Dictionary data;
				data["index"] = i;
				data["param"] = "match";
				data["expected"] = "object mapping top-level tool argument names to expected values";
				return ToolResult::failure("invalid_params", "step match must be an object", data);
			}
			const Dictionary match_dict = raw_match;
			if (match_dict.size() > 16) {
				Dictionary data;
				data["index"] = i;
				data["param"] = "match";
				data["count"] = match_dict.size();
				data["max"] = 16;
				return ToolResult::failure("invalid_params", "step match has too many keys", data);
			}
			for (const KeyValue<Variant, Variant> &E : match_dict) {
				if (E.key.get_type() != Variant::STRING || String(E.key).strip_edges().is_empty()) {
					Dictionary data;
					data["index"] = i;
					data["param"] = "match";
					data["fix"] = "match keys must be non-empty strings";
					return ToolResult::failure("invalid_params", "step match key is not a non-empty string", data);
				}
				match[E.key] = normalize_json_value(E.value);
			}
		}

		Dictionary step;
		step["id"] = id;
		step["intent"] = intent;
		step["tool"] = String(raw.get("tool", String())).strip_edges();
		step["match"] = match;
		step["state"] = "pending";
		step["args_digest"] = String();
		step["result_digest"] = String();
		step["first_error_code"] = String();
		step["error_code"] = String();
		step["attempts"] = 0;
		step["evidence"] = Array();
		step["started_at"] = int64_t(0);
		step["ended_at"] = int64_t(0);
		steps.push_back(step);
	}

	Array acceptance;
	const Variant raw_acceptance = p_args.get("acceptance", Variant());
	if (raw_acceptance.get_type() != Variant::NIL) {
		if (raw_acceptance.get_type() != Variant::ARRAY) {
			Dictionary data;
			data["param"] = "acceptance";
			data["expected"] = "array of strings";
			return ToolResult::failure("invalid_params", "acceptance must be an array of strings", data);
		}
		const Array input = raw_acceptance;
		if (input.size() > 32) {
			Dictionary data;
			data["param"] = "acceptance";
			data["count"] = input.size();
			data["max"] = 32;
			return ToolResult::failure("invalid_params", "too many acceptance criteria", data);
		}
		for (int i = 0; i < input.size(); i++) {
			if (input[i].get_type() != Variant::STRING) {
				Dictionary data;
				data["index"] = i;
				data["fix"] = "acceptance entries must be strings";
				return ToolResult::failure("invalid_params", "acceptance entry is not a string", data);
			}
			const String text = String(input[i]).strip_edges();
			if (text.is_empty()) {
				Dictionary data;
				data["index"] = i;
				return ToolResult::failure("invalid_params", "acceptance entry is empty", data);
			}
			Dictionary item;
			item["description"] = text;
			item["passed"] = false;
			item["evidence"] = Array();
			acceptance.push_back(item);
		}
	}

	const String existing_id = String(p_args.get("task_id", String())).strip_edges();
	Dictionary task;
	bool existing = false;
	if (!existing_id.is_empty()) {
		Dictionary *found = _find_task(existing_id);
		if (found == nullptr || String(found->get("owner_session", String())) != p_session_id) {
			Dictionary data;
			data["task_id"] = existing_id;
			data["available"] = _available_ids(p_session_id);
			data["fix"] = "omit task_id to create a new plan, or use an id returned by task.status";
			return ToolResult::failure("not_found", "task does not exist in this session", data);
		}
		task = *found;
		existing = true;
	}

	const int64_t now = _now_ms();
	if (!existing) {
		task["id"] = _next_id();
		task["created_at"] = now;
		task["checkpoint_ids"] = Array();
	}
	task["title"] = title;
	task["state"] = "planning";
	task["updated_at"] = now;
	task["owner_session"] = p_session_id;
	task["steps"] = steps;
	task["acceptance"] = acceptance;
	task["last_tool"] = Dictionary();

	if (p_dry_run) {
		Dictionary data = _public_task(task);
		data["applied"] = false;
		data["would_create"] = !existing;
		data["status"] = "dry_run";
		return ToolResult::success(data);
	}

	const String task_id = String(task["id"]);
	tasks[task_id] = task;
	current_task[p_session_id] = task_id;
	_save();
	Dictionary data = _public_task(task);
	data["applied"] = true;
	data["would_create"] = !existing;
	data["status"] = existing ? "replanned" : "planned";
	return ToolResult::success(data);
}

ToolResult TaskStore::status(const String &p_session_id, const Dictionary &p_args) const {
	String task_id = String(p_args.get("task_id", String())).strip_edges();
	const bool explicit_id = !task_id.is_empty();
	if (task_id.is_empty()) {
		const String *current = current_task.getptr(p_session_id);
		if (current != nullptr) {
			task_id = *current;
		}
	}
	if (task_id.is_empty()) {
		Dictionary data;
		data["available"] = _available_ids(p_session_id);
		data["fix"] = "create a plan first with task.plan";
		return ToolResult::failure("not_found", "this session has no task plan", data);
	}
	const Dictionary *task = _find_task(task_id);
	// Explicit ids can read tasks restored from disk or owned by an earlier
	// session; implicit "current task" lookups stay session-scoped.
	if (task == nullptr || (!explicit_id && String(task->get("owner_session", String())) != p_session_id)) {
		Dictionary data;
		data["task_id"] = task_id;
		data["available"] = _available_ids(p_session_id);
		return ToolResult::failure("not_found", "task does not exist in this session", data);
	}
	const bool include_steps = bool(p_args.get("include_steps", true));
	Dictionary data = _public_task(*task, include_steps);
	data["found"] = true;
	return ToolResult::success(data);
}

ToolResult TaskStore::verify(const String &p_session_id, const Dictionary &p_args, bool p_dry_run) {
	String task_id = String(p_args.get("task_id", String())).strip_edges();
	if (task_id.is_empty()) {
		const String *current = current_task.getptr(p_session_id);
		if (current != nullptr) {
			task_id = *current;
		}
	}
	if (task_id.is_empty()) {
		Dictionary data;
		data["available"] = _available_ids(p_session_id);
		data["fix"] = "create a plan first with task.plan";
		return ToolResult::failure("not_found", "this session has no task plan", data);
	}
	Dictionary *task_ptr = _find_task(task_id);
	if (task_ptr == nullptr || String(task_ptr->get("owner_session", String())) != p_session_id) {
		Dictionary data;
		data["task_id"] = task_id;
		data["available"] = _available_ids(p_session_id);
		return ToolResult::failure("not_found", "task does not exist in this session", data);
	}

	Dictionary task = *task_ptr;
	const String state = String(task.get("state", String()));
	if (state != "verifying") {
		Dictionary data;
		data["task_id"] = task_id;
		data["state"] = state;
		data["expected"] = "verifying";
		return ToolResult::failure("precondition_failed", "task is not ready for acceptance verification", data);
	}

	const Array acceptance = task.get("acceptance", Array());
	const Variant raw_results = p_args.get("results", Variant());
	if (raw_results.get_type() != Variant::ARRAY) {
		Dictionary data;
		data["param"] = "results";
		data["expected"] = "array of {index, passed, evidence_call_ids?, note?} objects";
		return ToolResult::failure("invalid_params", "results must be an array", data);
	}
	const Array results = raw_results;
	if (results.size() > 32) {
		Dictionary data;
		data["param"] = "results";
		data["count"] = results.size();
		data["max"] = 32;
		return ToolResult::failure("invalid_params", "too many acceptance results", data);
	}
	if (acceptance.is_empty() && !results.is_empty()) {
		Dictionary data;
		data["param"] = "results";
		data["fix"] = "this plan has no acceptance criteria; pass an empty results array";
		return ToolResult::failure("invalid_params", "task has no acceptance criteria", data);
	}
	if (!acceptance.is_empty() && results.is_empty()) {
		Dictionary data;
		data["param"] = "results";
		data["fix"] = "mark at least one acceptance criterion";
		return ToolResult::failure("invalid_params", "results must not be empty", data);
	}

	// Only successful tool calls already recorded in this task can be evidence.
	HashMap<String, Dictionary> successful_calls;
	const Array steps = task.get("steps", Array());
	for (int i = 0; i < steps.size(); i++) {
		if (steps[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Array evidence = Dictionary(steps[i]).get("evidence", Array());
		for (int j = 0; j < evidence.size(); j++) {
			if (evidence[j].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary item = evidence[j];
			if (!bool(item.get("ok", false))) {
				continue;
			}
			const String call_id = String(item.get("call_id", String()));
			if (call_id.is_empty()) {
				continue;
			}
			Dictionary call;
			call["kind"] = "tool_result";
			call["call_id"] = call_id;
			call["tool"] = item.get("tool", String());
			call["at_ms"] = item.get("at_ms", int64_t(0));
			successful_calls[call_id] = call;
		}
	}

	HashMap<int64_t, Dictionary> updates;
	Vector<int64_t> order;
	for (int i = 0; i < results.size(); i++) {
		if (results[i].get_type() != Variant::DICTIONARY) {
			Dictionary data;
			data["index"] = i;
			data["fix"] = "each result must be an object";
			return ToolResult::failure("invalid_params", "acceptance result is not an object", data);
		}
		const Dictionary raw = results[i];
		const Variant index_value = raw.get("index", Variant());
		int64_t index = 0;
		if (index_value.get_type() == Variant::INT) {
			index = int64_t(index_value);
		} else if (index_value.get_type() == Variant::FLOAT) {
			const double value = double(index_value);
			index = int64_t(value);
			if (value != double(index)) {
				Dictionary data;
				data["index"] = i;
				data["param"] = "index";
				data["fix"] = "index must be an integer";
				return ToolResult::failure("invalid_params", "acceptance index is not an integer", data);
			}
		} else {
			Dictionary data;
			data["index"] = i;
			data["param"] = "index";
			data["expected"] = "0-based integer";
			return ToolResult::failure("invalid_params", "acceptance index is missing", data);
		}
		if (index < 0 || index >= acceptance.size()) {
			Dictionary data;
			data["index"] = i;
			data["param"] = "index";
			data["value"] = index;
			data["count"] = acceptance.size();
			data["fix"] = "use a 0-based index returned by task.status";
			return ToolResult::failure("invalid_params", "acceptance index is out of range", data);
		}
		if (updates.has(index)) {
			Dictionary data;
			data["index"] = i;
			data["value"] = index;
			return ToolResult::failure("invalid_params", "acceptance index is repeated", data);
		}

		const Variant passed_value = raw.get("passed", Variant());
		if (passed_value.get_type() != Variant::BOOL) {
			Dictionary data;
			data["index"] = i;
			data["param"] = "passed";
			data["expected"] = "bool";
			return ToolResult::failure("invalid_params", "passed must be a bool", data);
		}
		const bool passed = bool(passed_value);
		const String note = String(raw.get("note", String())).strip_edges();
		if (note.length() > 512) {
			Dictionary data;
			data["index"] = i;
			data["param"] = "note";
			data["max"] = 512;
			return ToolResult::failure("invalid_params", "note is too long", data);
		}

		Array evidence_out;
		if (passed) {
			const Variant ids_value = raw.get("evidence_call_ids", Variant());
			if (ids_value.get_type() != Variant::ARRAY) {
				Dictionary data;
				data["index"] = i;
				data["param"] = "evidence_call_ids";
				data["expected"] = "non-empty array of successful tool call ids";
				return ToolResult::failure("invalid_params", "passed acceptance needs evidence_call_ids", data);
			}
			const Array ids = ids_value;
			if (ids.is_empty()) {
				Dictionary data;
				data["index"] = i;
				data["param"] = "evidence_call_ids";
				data["fix"] = "reference at least one successful tool call from task.status steps[].evidence";
				return ToolResult::failure("invalid_params", "passed acceptance needs evidence", data);
			}
			if (ids.size() > 16) {
				Dictionary data;
				data["index"] = i;
				data["param"] = "evidence_call_ids";
				data["count"] = ids.size();
				data["max"] = 16;
				return ToolResult::failure("invalid_params", "too many evidence call ids", data);
			}
			for (int j = 0; j < ids.size(); j++) {
				if (ids[j].get_type() != Variant::STRING || String(ids[j]).strip_edges().is_empty()) {
					Dictionary data;
					data["index"] = i;
					data["evidence_index"] = j;
					data["fix"] = "evidence ids must be non-empty strings";
					return ToolResult::failure("invalid_params", "evidence id is not a non-empty string", data);
				}
				const String call_id = String(ids[j]).strip_edges();
				if (!successful_calls.has(call_id)) {
					Dictionary data;
					data["index"] = i;
					data["call_id"] = call_id;
					data["fix"] = "use call_id from a successful step evidence item";
					return ToolResult::failure("precondition_failed", "evidence is not a successful tool call in this task", data);
				}
				evidence_out.push_back(successful_calls[call_id]);
			}
		}

		Dictionary update;
		update["passed"] = passed;
		update["evidence"] = evidence_out;
		update["note"] = note;
		updates[index] = update;
		order.push_back(index);
	}

	Array next_acceptance = acceptance.duplicate(true);
	const int64_t now = _now_ms();
	for (int i = 0; i < order.size(); i++) {
		const int64_t index = order[i];
		if (next_acceptance[index].get_type() != Variant::DICTIONARY) {
			Dictionary data;
			data["index"] = i;
			data["fix"] = "acceptance entry is not an object";
			return ToolResult::failure("invalid_params", "acceptance entry is malformed", data);
		}
		Dictionary item = next_acceptance[index];
		const Dictionary update = updates[index];
		item["passed"] = bool(update.get("passed", false));
		item["evidence"] = update.get("evidence", Array());
		item["note"] = update.get("note", String());
		item["verified_at"] = now;
		next_acceptance[index] = item;
	}

	int passed_count = 0;
	for (int i = 0; i < next_acceptance.size(); i++) {
		if (next_acceptance[i].get_type() == Variant::DICTIONARY && bool(Dictionary(next_acceptance[i]).get("passed", false))) {
			passed_count++;
		}
	}
	const String next_state = passed_count == next_acceptance.size() ? "done" : "verifying";

	if (p_dry_run) {
		Dictionary data = _public_task(task);
		data["applied"] = false;
		data["status"] = "dry_run";
		data["would_state"] = next_state;
		data["acceptance_passed"] = passed_count;
		return ToolResult::success(data);
	}

	task["acceptance"] = next_acceptance;
	task["state"] = next_state;
	task["updated_at"] = now;
	*task_ptr = task;
	_save();

	Dictionary data = _public_task(task);
	data["applied"] = true;
	data["status"] = next_state == "done" ? "completed" : "verified";
	data["would_state"] = next_state;
	return ToolResult::success(data);
}

void TaskStore::record_tool_result(const String &p_session_id, const String &p_tool, const Dictionary &p_args, const ToolResult &p_result) {
	if (p_tool.begins_with("task.")) {
		return;
	}
	// These codes mean the tool never ran: the confirmation gate, session lock or
	// visibility check stopped it. They are not step attempts and must not push a
	// healthy plan into repairing.
	if (p_result.code == "confirmation_required" || p_result.code == "unknown_token" || p_result.code == "busy") {
		return;
	}
	const String *current_id = current_task.getptr(p_session_id);
	if (current_id == nullptr) {
		return;
	}
	Dictionary *task_ptr = _find_task(*current_id);
	if (task_ptr == nullptr) {
		return;
	}
	Dictionary task = *task_ptr;
	const String state = String(task.get("state", String()));
	if (state == "done" || state == "failed" || state == "cancelled") {
		return;
	}
	Array steps = task.get("steps", Array());
	int chosen = -1;
	const char *passes[] = { "running", "pending", "failed" };
	for (int pass = 0; pass < 3 && chosen < 0; pass++) {
		if (pass == 2 && state != "repairing") {
			break;
		}
		for (int i = 0; i < steps.size(); i++) {
			if (steps[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary step = steps[i];
			if (String(step.get("tool", String())) != p_tool || String(step.get("state", "pending")) != passes[pass]) {
				continue;
			}
			const Dictionary match = step.get("match", Dictionary());
			if (!_step_args_match(match, p_args)) {
				continue;
			}
			chosen = i;
			break;
		}
	}
	if (chosen < 0) {
		return;
	}

	bool hard_failed = false;
	Dictionary step = steps[chosen];
	const int64_t now = _now_ms();
	const int attempts = int(step.get("attempts", 0)) + 1;
	const String previous_error = String(step.get("error_code", String()));
	if (!p_result.ok && previous_error == p_result.code && attempts >= 2) {
		hard_failed = true;
	}
	if (int64_t(step.get("started_at", int64_t(0))) == 0) {
		step["started_at"] = now - int64_t(p_result.elapsed_ms);
	}
	step["ended_at"] = now;
	step["attempts"] = attempts;
	step["state"] = p_result.ok ? "done" : "failed";
	step["args_digest"] = args_digest(p_args);
	step["result_digest"] = args_digest(p_result.data);
	step["error_code"] = p_result.ok ? String() : p_result.code;
	if (!p_result.ok && String(step.get("first_error_code", String())).is_empty()) {
		step["first_error_code"] = p_result.code;
	}
	Array evidence = step.get("evidence", Array());
	if (evidence.size() >= 16) {
		evidence.remove_at(0);
	}
	Dictionary item;
	item["kind"] = "tool_result";
	item["tool"] = p_tool;
	item["ok"] = p_result.ok;
	item["code"] = p_result.code;
	item["call_id"] = p_result.call_id;
	item["at_ms"] = now;
	evidence.push_back(item);
	step["evidence"] = evidence;
	steps[chosen] = step;

	bool all_done = true;
	bool any_failed = false;
	for (int i = 0; i < steps.size(); i++) {
		const String step_state = String(Dictionary(steps[i]).get("state", "pending"));
		if (step_state != "done") {
			all_done = false;
		}
		if (step_state == "failed") {
			any_failed = true;
		}
	}
	task["steps"] = steps;
	task["state"] = hard_failed ? "failed" : any_failed ? "repairing"
			: all_done									? "verifying"
														: "executing";
	task["updated_at"] = _now_ms();
	Dictionary last;
	last["tool"] = p_tool;
	last["ok"] = p_result.ok;
	last["code"] = p_result.code;
	last["call_id"] = p_result.call_id;
	last["at_ms"] = int64_t(task["updated_at"]);
	task["last_tool"] = last;
	*task_ptr = task;
	_save();
}

void TaskStore::release_session(const String &p_session_id) {
	current_task.erase(p_session_id);
	_save();
}

ToolResult TaskStore::cleanup(const Dictionary &p_args, bool p_dry_run) {
	String restore_path;
	if (p_args.has("restore_path")) {
		if (p_args["restore_path"].get_type() != Variant::STRING) {
			Dictionary data;
			data["param"] = "restore_path";
			data["expected"] = "user://agent/...json";
			return ToolResult::failure("invalid_params", "restore_path must be a string", data);
		}
		restore_path = String(p_args["restore_path"]).strip_edges();
		if (!restore_path.is_empty()) {
			String path_error;
			if (!_valid_task_json_path(restore_path, "restore_path", path_error)) {
				Dictionary data;
				data["param"] = "restore_path";
				data["value"] = restore_path;
				data["expected"] = "user://agent/...json";
				data["reason"] = path_error;
				return ToolResult::failure("invalid_params", "restore_path is not allowed", data);
			}
		}
	}
	Dictionary args = p_args;
	int64_t restore_max_tasks = 50;
	if (args.has("max_tasks") && (args["max_tasks"].get_type() == Variant::INT || args["max_tasks"].get_type() == Variant::FLOAT)) {
		restore_max_tasks = int64_t(args["max_tasks"]);
	}
	int64_t restore_older_than = 0;
	if (args.has("older_than_ms") && (args["older_than_ms"].get_type() == Variant::INT || args["older_than_ms"].get_type() == Variant::FLOAT)) {
		restore_older_than = int64_t(args["older_than_ms"]);
	}
	const String restore_archive = args.has("archive_path") ? String(args["archive_path"]).strip_edges() : String();
	const bool archive_compression = bool(args.get("archive_compression", false));
	const String archive_password = String(args.get("archive_password", String()));
	const String restore_password = String(args.get("restore_password", String()));
	if (!archive_password.is_empty() && (archive_password.length() < 8 || archive_password.length() > 256)) {
		Dictionary data;
		data["param"] = "archive_password";
		data["expected"] = "8..256 characters";
		return ToolResult::failure("invalid_params", "archive_password must be 8..256 characters", data);
	}
	if (archive_compression && !archive_password.is_empty()) {
		Dictionary data;
		data["param"] = "archive_compression";
		data["reason"] = "encrypted archives are already compressed; do not combine both flags";
		return ToolResult::failure("invalid_params", "archive_compression cannot be combined with archive_password", data);
	}
	if (!restore_path.is_empty()) {
		if (restore_max_tasks != 50 || restore_older_than != 0 || !restore_archive.is_empty()) {
			Dictionary data;
			data["param"] = "restore_path";
			data["reason"] = "restore_path cannot be combined with prune parameters";
			return ToolResult::failure("invalid_params", "restore_path cannot be combined with prune parameters", data);
		}
		Array restore_ids;
		if (args.has("restore_ids")) {
			if (args["restore_ids"].get_type() != Variant::ARRAY) {
				Dictionary data;
				data["param"] = "restore_ids";
				data["expected"] = "array of task ids";
				return ToolResult::failure("invalid_params", "restore_ids must be an array", data);
			}
			restore_ids = args["restore_ids"];
		}
		if (restore_ids.size() > 64) {
			Dictionary data;
			data["param"] = "restore_ids";
			data["value"] = restore_ids.size();
			data["expected"] = "0..64";
			return ToolResult::failure("invalid_params", "restore_ids is too large", data);
		}
		HashSet<String> requested;
		for (int i = 0; i < restore_ids.size(); i++) {
			if (restore_ids[i].get_type() != Variant::STRING) {
				Dictionary data;
				data["param"] = "restore_ids";
				data["expected"] = "array of non-empty strings";
				return ToolResult::failure("invalid_params", "restore_ids must contain strings", data);
			}
			const String id = String(restore_ids[i]).strip_edges();
			if (id.is_empty()) {
				Dictionary data;
				data["param"] = "restore_ids";
				data["expected"] = "array of non-empty strings";
				return ToolResult::failure("invalid_params", "restore_ids must not contain empty ids", data);
			}
			requested.insert(id);
		}

		if (!FileAccess::exists(restore_path)) {
			Dictionary data;
			data["restore_path"] = restore_path;
			data["reason"] = "archive_not_found";
			return ToolResult::failure("not_found", "the task archive does not exist", data);
		}
		Dictionary root;
		String archive_error;
		if (!_read_task_archive_root(restore_path, restore_password, root, archive_error)) {
			Dictionary data;
			data["restore_path"] = restore_path;
			data["reason"] = archive_error;
			return ToolResult::failure("invalid_archive", "the task archive could not be read", data);
		}
		const Variant raw_tasks = root.get("tasks", Variant());
		if (raw_tasks.get_type() != Variant::ARRAY) {
			Dictionary data;
			data["restore_path"] = restore_path;
			data["reason"] = "archive_has_no_tasks_array";
			return ToolResult::failure("invalid_archive", "the task archive has no tasks array", data);
		}
		const Array archived = raw_tasks;
		Array restored;
		Array skipped_existing;
		Array skipped_missing;
		Array skipped_duplicate;
		HashSet<String> seen;
		for (int i = 0; i < archived.size(); i++) {
			if (archived[i].get_type() != Variant::DICTIONARY) {
				Dictionary data;
				data["restore_path"] = restore_path;
				data["index"] = i;
				data["reason"] = "task_entry_is_not_an_object";
				return ToolResult::failure("invalid_archive", "an archived task entry is not an object", data);
			}
			const Dictionary raw = archived[i];
			String task_error;
			if (!_valid_restored_task(raw, task_error)) {
				Dictionary data;
				data["restore_path"] = restore_path;
				data["index"] = i;
				data["reason"] = task_error;
				return ToolResult::failure("invalid_archive", "an archived task is malformed", data);
			}
			const String id = String(raw["id"]).strip_edges();
			if (seen.has(id)) {
				skipped_duplicate.push_back(id);
				continue;
			}
			seen.insert(id);
			if (!requested.is_empty() && !requested.has(id)) {
				continue;
			}
			if (tasks.has(id)) {
				skipped_existing.push_back(id);
				continue;
			}
			Dictionary task = raw.duplicate(true);
			task["id"] = id;
			if (id.begins_with("task-")) {
				const int64_t numeric_id = int64_t(id.substr(5).to_int());
				if (numeric_id > int64_t(counter)) {
					counter = uint64_t(numeric_id);
				}
			}
			task["state"] = String(raw.get("state", String()));
			task["created_at"] = int64_t(raw.get("created_at", int64_t(0)));
			task["updated_at"] = int64_t(raw.get("updated_at", int64_t(0)));
			if (task.get("title", Variant()).get_type() != Variant::STRING) {
				task["title"] = String();
			}
			if (task.get("owner_session", Variant()).get_type() != Variant::STRING) {
				task["owner_session"] = String();
			}
			restored.push_back(task);
		}
		for (const String &id : requested) {
			if (!seen.has(id)) {
				skipped_missing.push_back(id);
			}
		}

		Dictionary data;
		data["restore_path"] = restore_path;
		data["restored"] = restored;
		data["restored_count"] = restored.size();
		data["skipped_existing"] = skipped_existing;
		data["skipped_missing"] = skipped_missing;
		data["skipped_duplicate"] = skipped_duplicate;
		data["scanned_count"] = archived.size();
		if (p_dry_run) {
			data["dry_run"] = true;
			data["would_restore"] = restored.size();
			data["would_restore_ids"] = restored;
			return ToolResult::success(data);
		}
		for (int i = 0; i < restored.size(); i++) {
			const Dictionary task = restored[i];
			tasks[String(task["id"])] = task;
		}
		if (!restored.is_empty()) {
			_save();
		}
		return ToolResult::success(data);
	}

	int64_t max_tasks = 50;
	if (p_args.has("max_tasks")) {
		const Variant raw = p_args["max_tasks"];
		if (raw.get_type() != Variant::INT && raw.get_type() != Variant::FLOAT) {
			Dictionary data;
			data["param"] = "max_tasks";
			data["expected"] = "integer >= 1";
			return ToolResult::failure("invalid_params", "max_tasks must be an integer", data);
		}
		max_tasks = int64_t(raw);
		if (max_tasks < 1 || max_tasks > 10000) {
			Dictionary data;
			data["param"] = "max_tasks";
			data["value"] = max_tasks;
			data["expected"] = "1..10000";
			return ToolResult::failure("invalid_params", "max_tasks is out of range", data);
		}
	}
	int64_t older_than_ms = 0;
	if (p_args.has("older_than_ms")) {
		const Variant raw = p_args["older_than_ms"];
		if (raw.get_type() != Variant::INT && raw.get_type() != Variant::FLOAT) {
			Dictionary data;
			data["param"] = "older_than_ms";
			data["expected"] = "non-negative integer";
			return ToolResult::failure("invalid_params", "older_than_ms must be an integer", data);
		}
		older_than_ms = int64_t(raw);
		if (older_than_ms < 0) {
			Dictionary data;
			data["param"] = "older_than_ms";
			data["value"] = older_than_ms;
			data["expected"] = ">= 0";
			return ToolResult::failure("invalid_params", "older_than_ms must be non-negative", data);
		}
	}
	String archive_path;
	if (p_args.has("archive_path")) {
		if (p_args["archive_path"].get_type() != Variant::STRING) {
			Dictionary data;
			data["param"] = "archive_path";
			data["expected"] = "user://agent/...json";
			return ToolResult::failure("invalid_params", "archive_path must be a string", data);
		}
		archive_path = String(p_args["archive_path"]).strip_edges();
		if (!archive_path.is_empty()) {
			String path_error;
			if (!_valid_task_json_path(archive_path, "archive_path", path_error)) {
				Dictionary data;
				data["param"] = "archive_path";
				data["value"] = archive_path;
				data["expected"] = "user://agent/...json";
				data["reason"] = path_error;
				return ToolResult::failure("invalid_params", "archive_path is not allowed", data);
			}
		}
	}

	// Every session's current plan is protected, including sessions that are
	// still open. Terminal and abandoned plans are eligible only after that.
	Vector<String> protected_ids;
	for (const KeyValue<String, String> &E : current_task) {
		protected_ids.push_back(E.value);
	}
	auto is_protected = [&](const String &p_id) {
		for (int i = 0; i < protected_ids.size(); i++) {
			if (protected_ids[i] == p_id) {
				return true;
			}
		}
		return false;
	};

	Vector<String> ordered;
	for (const KeyValue<String, Dictionary> &E : tasks) {
		if (!is_protected(E.key)) {
			ordered.push_back(E.key);
		}
	}
	// Oldest first. The task count is small; insertion sort keeps the code
	// dependency-free and deterministic for equal timestamps by id.
	String *ordered_ptr = ordered.ptrw();
	for (int i = 1; i < ordered.size(); i++) {
		const String key = ordered_ptr[i];
		const Dictionary task = tasks[key];
		const int64_t stamp = int64_t(task.get("updated_at", int64_t(0)));
		int j = i - 1;
		while (j >= 0) {
			const Dictionary previous = tasks[ordered_ptr[j]];
			const int64_t previous_stamp = int64_t(previous.get("updated_at", int64_t(0)));
			if (previous_stamp < stamp || (previous_stamp == stamp && ordered_ptr[j] <= key)) {
				break;
			}
			ordered_ptr[j + 1] = ordered_ptr[j];
			j--;
		}
		ordered_ptr[j + 1] = key;
	}

	const int64_t now = _now_ms();
	Vector<String> removed;
	HashSet<String> removed_set;
	int64_t remaining_count = tasks.size();
	auto remove_task = [&](const String &p_id) {
		remaining_count--;
		removed.push_back(p_id);
		removed_set.insert(p_id);
	};

	if (older_than_ms > 0) {
		for (int i = 0; i < ordered.size(); i++) {
			const String id = ordered[i];
			if (!tasks.has(id)) {
				continue;
			}
			const Dictionary task = tasks[id];
			const int64_t stamp = int64_t(task.get("updated_at", int64_t(0)));
			if (stamp > 0 && now - stamp < older_than_ms) {
				continue;
			}
			remove_task(id);
		}
	}
	for (int i = 0; i < ordered.size() && remaining_count > max_tasks; i++) {
		const String id = ordered[i];
		if (tasks.has(id) && !removed_set.has(id)) {
			remove_task(id);
		}
	}

	Array removed_ids;
	Array removed_tasks;
	for (int i = 0; i < removed.size(); i++) {
		removed_ids.push_back(removed[i]);
		const Dictionary *task = tasks.getptr(removed[i]);
		if (task != nullptr) {
			removed_tasks.push_back(task->duplicate(true));
		}
	}
	Dictionary data;
	data["removed"] = removed_ids;
	data["removed_count"] = removed.size();
	data["remaining"] = remaining_count;
	data["protected_current"] = protected_ids.size();
	data["max_tasks"] = max_tasks;
	data["older_than_ms"] = older_than_ms;
	data["archive_path"] = archive_path;
	data["archive_compressed"] = archive_compression;
	data["archive_encrypted"] = !archive_password.is_empty();
	data["cross_process_lock"] = true;
	if (p_dry_run) {
		data["dry_run"] = true;
		data["would_remove"] = removed_ids;
		data["would_archive"] = archive_path.is_empty() ? 0 : removed_tasks.size();
		return ToolResult::success(data);
	}
	if (!archive_path.is_empty() && !removed_tasks.is_empty()) {
		String archive_error;
		if (!_write_task_archive(archive_path, removed_tasks, archive_compression, archive_password, archive_error)) {
			Dictionary error;
			error["archive_path"] = archive_path;
			error["reason"] = archive_error;
			error["rolled_back"] = true;
			return ToolResult::failure("io_error", "could not write the task archive", error);
		}
		data["archived_count"] = removed_tasks.size();
	} else {
		data["archived_count"] = 0;
	}
	for (int i = 0; i < removed.size(); i++) {
		tasks.erase(removed[i]);
	}
	if (!removed.is_empty()) {
		_save();
	}
	return ToolResult::success(data);
}

Dictionary TaskStore::snapshot(const String &p_session_id) const {
	const String *current_id = current_task.getptr(p_session_id);
	if (current_id == nullptr) {
		return Dictionary();
	}
	const Dictionary *task = _find_task(*current_id);
	return task != nullptr ? _public_task(*task) : Dictionary();
}

} // namespace agent
