/**************************************************************************/
/*  turn_journal.cpp                                                      */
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

#include "turn_journal.h"

#include "core/config/project_settings.h"
#include "core/core_bind.h"
#include "core/crypto/crypto_core.h"
#include "core/io/dir_access.h"
#include "core/io/json.h"
#include "core/os/time.h"
#include "core/templates/hash_map.h"

#ifdef WINDOWS_ENABLED
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace agent {

static int64_t _now_ms() {
	Time *time = Time::get_singleton();
	if (time == nullptr) {
		return 1;
	}
	const int64_t now = int64_t(time->get_unix_time_from_system() * 1000.0);
	return now > 0 ? now : 1;
}

static String _event_id(const String &p_session, int64_t p_seq, int64_t p_ts, int p_size) {
	const String seed = p_session + ":" + itos(p_seq) + ":" + itos(p_ts) + ":" + itos(p_size);
	return seed.sha256_text().substr(0, 32);
}

// FileAccess accepts Godot virtual paths; native lock/sync handles do not.
static String _native_path(const String &p_path) {
	if (!p_path.begins_with("user://") && !p_path.begins_with("res://")) {
		return p_path;
	}
	ProjectSettings *settings = ProjectSettings::get_singleton();
	return settings == nullptr ? p_path : settings->globalize_path(p_path);
}

bool TurnJournal::_acquire_lock() {
	if (lock_held || journal_path.is_empty()) {
		return lock_held;
	}
	const String lock_path = _native_path(journal_path) + ".lock";
#ifdef WINDOWS_ENABLED
	HANDLE handle = CreateFileW((LPCWSTR)lock_path.utf16().get_data(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (handle == INVALID_HANDLE_VALUE) {
		lock_conflict = true;
		lock_failures++;
		return false;
	}
	lock_handle = (void *)handle;
#else
	lock_fd = ::open(lock_path.utf8().get_data(), O_CREAT | O_RDWR, 0666);
	if (lock_fd < 0) {
		lock_conflict = true;
		lock_failures++;
		return false;
	}
	if (flock(lock_fd, LOCK_EX | LOCK_NB) != 0) {
		::close(lock_fd);
		lock_fd = -1;
		lock_conflict = true;
		lock_failures++;
		return false;
	}
#endif
	lock_held = true;
	lock_conflict = false;
	return true;
}

void TurnJournal::_release_lock() {
#ifdef WINDOWS_ENABLED
	if (lock_handle != nullptr) {
		CloseHandle((HANDLE)lock_handle);
		lock_handle = nullptr;
	}
#else
	if (lock_fd >= 0) {
		flock(lock_fd, LOCK_UN);
		::close(lock_fd);
		lock_fd = -1;
	}
#endif
	lock_held = false;
}

bool TurnJournal::_open_sync_handle() {
	if (journal_path.is_empty()) {
		return false;
	}
#ifdef WINDOWS_ENABLED
	if (sync_handle != nullptr) {
		return true;
	}
	HANDLE handle = CreateFileW((LPCWSTR)_native_path(journal_path).utf16().get_data(), GENERIC_READ | GENERIC_WRITE,
			FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (handle == INVALID_HANDLE_VALUE) {
		return false;
	}
	sync_handle = (void *)handle;
#else
	if (sync_fd >= 0) {
		return true;
	}
	sync_fd = ::open(_native_path(journal_path).utf8().get_data(), O_RDWR | O_CREAT, 0666);
	if (sync_fd < 0) {
		return false;
	}
#endif
	return true;
}

void TurnJournal::_close_sync_handle() {
#ifdef WINDOWS_ENABLED
	if (sync_handle != nullptr) {
		CloseHandle((HANDLE)sync_handle);
		sync_handle = nullptr;
	}
#else
	if (sync_fd >= 0) {
		::close(sync_fd);
		sync_fd = -1;
	}
#endif
}

bool TurnJournal::_sync_file() {
	// Callers decide when a sync is due (append() throttles by count or time,
	// close()/clear()/rotation always sync); this helper only performs it.
	if (!_open_sync_handle()) {
		sync_failures++;
		return false;
	}
#ifdef WINDOWS_ENABLED
	if (FlushFileBuffers((HANDLE)sync_handle) == 0) {
		sync_failures++;
		return false;
	}
#else
	if (fsync(sync_fd) != 0) {
		sync_failures++;
		return false;
	}
#endif
	return true;
}

void TurnJournal::initialize(const String &p_path, const String &p_session) {
	close();
	journal_path = p_path;
	session_id = p_session.strip_edges();
	if (session_id.is_empty() && !journal_path.is_empty()) {
		session_id = journal_path.get_file().get_basename();
	}
	if (session_id.is_empty()) {
		session_id = "local";
	}
	records.clear();
	next_seq = 1;
	latest_turn = 0;
	dropped_records = 0;
	bad_lines = 0;
	invalid_records = 0;
	duplicate_seqs = 0;
	unknown_types = 0;
	lock_failures = 0;
	sync_failures = 0;
	append_since_sync = 0;
	compacted_through_seq = 0;
	compacted_summary_text = String();
	_touch();
	lock_conflict = false;
	if (journal_path.is_empty()) {
		return;
	}
	blob_root = journal_path.get_base_dir().path_join("blobs");
	DirAccess::make_dir_recursive_absolute(journal_path.get_base_dir());
	// One writer per journal. The lock is a sidecar file so the data file can
	// still be read by external tools without taking a share-mode lock.
	_acquire_lock();
	_load();
	_ensure_open();
}

String TurnJournal::blob_path(const String &p_name) const {
	if (p_name.length() != 32 || !p_name.is_valid_hex_number(false)) {
		return String();
	}
	return blob_root.path_join(p_name);
}

String TurnJournal::put_blob(const PackedByteArray &p_bytes) {
	if (p_bytes.is_empty() || blob_root.is_empty()) {
		return String();
	}
	unsigned char hash[32];
	if (CryptoCore::sha256(p_bytes.ptr(), p_bytes.size(), hash) != OK) {
		return String();
	}
	// 32 hex chars is the same external shape as the reference kernel's blob id.
	const String name = String::hex_encode_buffer(hash, 32).substr(0, 32);
	const String target = blob_path(name);
	if (target.is_empty()) {
		return String();
	}
	if (FileAccess::exists(target)) {
		return name;
	}
	DirAccess::make_dir_recursive_absolute(blob_root);
	const String temporary = blob_root.path_join("." + name + ".tmp");
	{
		Ref<FileAccess> file = FileAccess::open(temporary, FileAccess::WRITE);
		if (file.is_null()) {
			return String();
		}
		file->store_buffer(p_bytes);
		file->flush();
	}
	if (DirAccess::rename_absolute(temporary, target) != OK) {
		DirAccess::remove_absolute(temporary);
		return String();
	}
	return name;
}

PackedByteArray TurnJournal::get_blob(const String &p_name) const {
	const String target = blob_path(p_name);
	if (target.is_empty() || !FileAccess::exists(target)) {
		return PackedByteArray();
	}
	Ref<FileAccess> file = FileAccess::open(target, FileAccess::READ);
	if (file.is_null()) {
		return PackedByteArray();
	}
	return file->get_buffer(file->get_length());
}

Array TurnJournal::resolve_attachments(const Array &p_refs) const {
	Array out;
	for (int i = 0; i < p_refs.size(); i++) {
		if (p_refs[i].get_type() != Variant::DICTIONARY) {
			out.push_back(p_refs[i]);
			continue;
		}
		Dictionary attachment = p_refs[i];
		const String blob_id = String(attachment.get("blobId", ""));
		if (blob_id.is_empty()) {
			out.push_back(attachment);
			continue;
		}
		const PackedByteArray bytes = get_blob(blob_id);
		if (bytes.is_empty()) {
			// Keep the reference so a missing body is visible instead of
			// silently turning into an empty image.
			out.push_back(attachment);
			continue;
		}
		CoreBind::Marshalls *marshalls = CoreBind::Marshalls::get_singleton();
		if (marshalls == nullptr) {
			out.push_back(attachment);
			continue;
		}
		Dictionary resolved = attachment.duplicate(true);
		resolved.erase("blobId");
		resolved["base64"] = marshalls->raw_to_base64(bytes);
		if (!resolved.has("bytes")) {
			resolved["bytes"] = bytes.size();
		}
		out.push_back(resolved);
	}
	return out;
}

void TurnJournal::close() {
	if (file.is_valid()) {
		file->flush();
		// Durability is enforced at close regardless of the throttled append
		// policy: a finished session always lands on disk.
		_sync_file();
		file.unref();
	}
	_close_sync_handle();
	_release_lock();
}

void TurnJournal::clear() {
	close();
	records.clear();
	next_seq = 1;
	latest_turn = 0;
	dropped_records = 0;
	bad_lines = 0;
	invalid_records = 0;
	duplicate_seqs = 0;
	unknown_types = 0;
	append_since_sync = 0;
	compacted_through_seq = 0;
	compacted_summary_text = String();
	_touch();
	if (journal_path.is_empty()) {
		return;
	}
	_acquire_lock();
	const bool backup_save = FileAccess::is_backup_save_enabled();
	if (backup_save) {
		FileAccess::set_backup_save(false);
	}
	Ref<FileAccess> truncate = FileAccess::open(journal_path, FileAccess::WRITE);
	if (truncate.is_valid()) {
		truncate->flush();
	}
	truncate.unref();
	if (backup_save) {
		FileAccess::set_backup_save(true);
	}
	_sync_file();
	_ensure_open();
}

Dictionary TurnJournal::_payload_of(const Dictionary &p_record) const {
	const Variant payload = p_record.get("payload", Variant());
	if (payload.get_type() == Variant::DICTIONARY) {
		return payload;
	}
	const Variant legacy = p_record.get("data", Variant());
	if (legacy.get_type() == Variant::DICTIONARY) {
		return legacy;
	}
	return Dictionary();
}

Dictionary TurnJournal::_display_record(const Dictionary &p_record) const {
	Dictionary out;
	out["v"] = int(p_record.get("v", 1));
	out["seq"] = int64_t(p_record.get("seq", 0));
	out["id"] = String(p_record.get("id", ""));
	out["ts"] = int64_t(p_record.get("ts", 1));
	out["at"] = int64_t(int64_t(p_record.get("ts", 1000)) / 1000);
	out["session"] = String(p_record.get("session", session_id));
	out["type"] = String(p_record.get("type", ""));
	if (int(p_record.get("turn", 0)) > 0) {
		out["turn"] = int(p_record.get("turn", 0));
	}
	if (int(p_record.get("step", 0)) > 0) {
		out["step"] = int(p_record.get("step", 0));
	}
	const Dictionary payload = _payload_of(p_record);
	if (!payload.is_empty()) {
		out["data"] = payload;
	}
	return out;
}

void TurnJournal::_load() {
	if (journal_path.is_empty() || !FileAccess::exists(journal_path)) {
		return;
	}
	Ref<FileAccess> reader = FileAccess::open(journal_path, FileAccess::READ);
	if (reader.is_null()) {
		return;
	}
	HashMap<int64_t, bool> seen_seqs;
	while (!reader->eof_reached()) {
		const String line = reader->get_line().strip_edges();
		if (line.is_empty()) {
			continue;
		}
		JSON json;
		const Error err = json.parse(line);
		if (err != OK) {
			// A crash can leave one half-written line at the tail. Keep the valid
			// prefix instead of discarding the whole journal, but count it so the
			// damage is visible in summary().
			bad_lines++;
			continue;
		}
		const Variant parsed = json.get_data();
		if (parsed.get_type() != Variant::DICTIONARY) {
			invalid_records++;
			continue;
		}
		Dictionary record = parsed;
		const int version = int(record.get("v", 0));
		const int64_t seq = int64_t(record.get("seq", 0));
		const String type = String(record.get("type", "")).strip_edges();
		if (type.is_empty()) {
			invalid_records++;
			continue;
		}
		if (version != 1) {
			// Legacy row (seq/turn/step/type/at/data). Normalize in memory so the
			// rest of the kernel sees one envelope; the file is left untouched.
			Dictionary migrated;
			migrated["v"] = 1;
			migrated["seq"] = seq > 0 ? seq : int64_t(records.size() + 1);
			migrated["id"] = _event_id(session_id, int64_t(migrated["seq"]), _now_ms(), records.size());
			const double legacy_at = double(record.get("at", 0));
			migrated["ts"] = legacy_at > 0 ? int64_t(legacy_at * 1000.0) : _now_ms();
			migrated["session"] = session_id;
			migrated["type"] = type;
			if (int(record.get("turn", 0)) > 0) {
				migrated["turn"] = int(record.get("turn", 0));
			}
			if (int(record.get("step", 0)) > 0) {
				migrated["step"] = int(record.get("step", 0));
			}
			const Variant legacy_payload = record.get("data", Variant());
			if (legacy_payload.get_type() == Variant::DICTIONARY && !Dictionary(legacy_payload).is_empty()) {
				migrated["payload"] = legacy_payload;
			}
			record = migrated;
		} else {
			const int64_t ts = int64_t(record.get("ts", 0));
			if (seq <= 0 || String(record.get("id", "")).is_empty() || ts <= 0 ||
					String(record.get("session", "")).is_empty()) {
				// A torn or hand-edited v1 row is skipped rather than guessed at.
				invalid_records++;
				continue;
			}
		}
		const int64_t normalized_seq = int64_t(record.get("seq", 0));
		if (seen_seqs.has(normalized_seq)) {
			// Replaying a log twice is a supported recovery path; the first row
			// wins and the duplicate is counted, not applied.
			duplicate_seqs++;
			continue;
		}
		seen_seqs[normalized_seq] = true;
		if (!_known_event_type(type)) {
			unknown_types++;
		}
		if (normalized_seq >= next_seq) {
			next_seq = normalized_seq + 1;
		}
		latest_turn = MAX(latest_turn, int(record.get("turn", 0)));
		records.push_back(record);
		if (records.size() > MAX_RECORDS) {
			records.remove_at(0);
			dropped_records++;
		}
	}
	_update_compaction_state();
}

bool TurnJournal::_known_event_type(const String &p_type) {
	static const char *types[] = {
		"session/start", "session/system", "session/import", "session/snapshot",
		"session/repair", "session/fork", "user/message", "user/steer", "assistant/message",
		"assistant/attempt", "tool/call", "tool/decision", "tool/denied",
		"tool/result", "tool/recovered", "tool/image", "tool/batch",
		"tool/parallel_ready", "tool/parallel_skipped", "approval/asked",
		"approval/decided", "approval/expired", "repeat/reminder",
		"retry/decision", "retry/scheduled", "retry/started", "step/start",
		"step/end", "turn/start", "turn/end", "request/header", "request/start",
		"llm/call", "error", "hook/rewrite", "hook/failed", "hook_recursion",
		"context/compacted", "context/runtime", "agent/inbox", "agent/goal",
		"goal/created", "goal/continued", "goal/ended",
		"agent/schedule", "compaction/summary", nullptr
	};
	for (int i = 0; types[i] != nullptr; i++) {
		if (p_type == types[i]) {
			return true;
		}
	}
	return false;
}

void TurnJournal::_update_compaction_state() {
	int64_t max_to = 0;
	String latest_summary;
	for (int i = 0; i < records.size(); i++) {
		if (String(records[i].get("type", "")) != "compaction/summary") {
			continue;
		}
		const Dictionary payload = _payload_of(records[i]);
		const Variant replaces = payload.get("replaces", Variant());
		if (replaces.get_type() != Variant::DICTIONARY) {
			continue;
		}
		const int64_t to = int64_t(Dictionary(replaces).get("to", 0));
		if (to >= max_to) {
			max_to = to;
			latest_summary = String(payload.get("summary", ""));
		}
	}
	compacted_through_seq = max_to;
	compacted_summary_text = latest_summary;
	_touch();
}

bool TurnJournal::compact_to(const String &p_summary, int p_keep_turns) {
	if (p_summary.strip_edges().is_empty() || journal_path.is_empty()) {
		return false;
	}
	// A cut must land after a complete turn. Keeping N complete turns means the
	// last turn/end whose turn number is <= latest_turn - N.
	const int keep = MAX(1, p_keep_turns);
	int64_t cut_seq = 0;
	for (int i = 0; i < records.size(); i++) {
		const String type = String(records[i].get("type", ""));
		if (type != "turn/end") {
			continue;
		}
		if (int(records[i].get("turn", 0)) <= latest_turn - keep) {
			cut_seq = MAX(cut_seq, int64_t(records[i].get("seq", 0)));
		}
	}
	if (cut_seq <= compacted_through_seq || cut_seq <= 0) {
		return false;
	}
	Dictionary payload;
	payload["summary"] = p_summary;
	payload["keepTurns"] = keep;
	Dictionary replaces;
	replaces["from"] = int64_t(1);
	replaces["to"] = cut_seq;
	payload["replaces"] = replaces;
	append("compaction/summary", payload, 0, 0);
	compacted_through_seq = cut_seq;
	return true;
}

bool TurnJournal::replace_compaction(const String &p_summary) {
	if (p_summary.strip_edges().is_empty() || compacted_through_seq <= 0) {
		return false;
	}
	Dictionary payload;
	payload["summary"] = p_summary;
	payload["keepTurns"] = 1;
	Dictionary replaces;
	replaces["from"] = int64_t(1);
	replaces["to"] = compacted_through_seq;
	payload["replaces"] = replaces;
	payload["model"] = true;
	append("compaction/summary", payload, 0, 0);
	return true;
}

bool TurnJournal::_ensure_open() {
	if (journal_path.is_empty()) {
		return false;
	}
	if (!lock_held && !_acquire_lock()) {
		return false;
	}
	if (file.is_valid()) {
		return true;
	}
	DirAccess::make_dir_recursive_absolute(journal_path.get_base_dir());
	// The editor enables "safe save" globally, which makes FileAccess open
	// files with _SH_DENYRW on Windows. That blocks the separate fsync handle
	// (ERROR_SHARING_VIOLATION), so journal files are opened shared here.
	const bool backup_save = FileAccess::is_backup_save_enabled();
	if (backup_save) {
		FileAccess::set_backup_save(false);
	}
	if (FileAccess::exists(journal_path)) {
		file = FileAccess::open(journal_path, FileAccess::READ_WRITE);
		if (file.is_valid()) {
			file->seek_end();
			_open_sync_handle();
		}
	} else {
		Ref<FileAccess> create = FileAccess::open(journal_path, FileAccess::WRITE);
		if (create.is_valid()) {
			create->flush();
		}
		create.unref();
		file = FileAccess::open(journal_path, FileAccess::READ_WRITE);
		if (file.is_valid()) {
			file->seek_end();
			_open_sync_handle();
		}
	}
	if (backup_save) {
		FileAccess::set_backup_save(true);
	}
	return file.is_valid();
}

void TurnJournal::_rotate_if_needed() {
	if (!file.is_valid() || journal_path.is_empty()) {
		return;
	}
	if (file->get_length() < ROTATE_BYTES) {
		return;
	}
	file->flush();
	_sync_file();
	file.unref();
	_close_sync_handle();
	const String rotated = journal_path + ".1";
	if (FileAccess::exists(rotated)) {
		DirAccess::remove_absolute(rotated);
	}
	DirAccess::rename_absolute(journal_path, rotated);
	_ensure_open();
}

void TurnJournal::append(const String &p_type, const Dictionary &p_data, int p_turn, int p_step) {
	if (journal_path.is_empty() || p_type.is_empty()) {
		return;
	}
	if (!_ensure_open() || !lock_held) {
		return;
	}
	_rotate_if_needed();
	if (!_ensure_open()) {
		return;
	}

	const int64_t ts = _now_ms();
	const int64_t seq = next_seq++;
	Dictionary record;
	record["v"] = 1;
	record["seq"] = seq;
	record["id"] = _event_id(session_id, seq, ts, records.size());
	record["ts"] = ts;
	record["session"] = session_id;
	if (p_turn > 0) {
		record["turn"] = p_turn;
	}
	if (p_step > 0) {
		record["step"] = p_step;
	}
	record["type"] = p_type;
	if (!p_data.is_empty()) {
		record["payload"] = p_data;
	}
	const String line = JSON::stringify(record, "", false);
	if (file.is_valid()) {
		file->store_line(line);
		file->flush();
		append_since_sync++;
		const int64_t sync_ms = _now_ms();
		const bool due_by_count = fsync_every > 0 && append_since_sync >= fsync_every;
		const bool due_by_time = fsync_every <= 0 && fsync_interval_ms > 0 &&
				(last_sync_ms == 0 || sync_ms - last_sync_ms >= fsync_interval_ms);
		if (due_by_count || due_by_time) {
			_sync_file();
			append_since_sync = 0;
			last_sync_ms = sync_ms;
		}
	}
	records.push_back(record);
	latest_turn = MAX(latest_turn, p_turn);
	if (records.size() > MAX_RECORDS) {
		records.remove_at(0);
		dropped_records++;
	}
	if (p_type == "compaction/summary") {
		_update_compaction_state();
	}
	_touch();
	if (event_listener) {
		event_listener(record.duplicate(true));
	}
}

Array TurnJournal::events(int p_limit, int p_offset) const {
	Array out;
	if (records.is_empty()) {
		return out;
	}
	const int skip = CLAMP(p_offset, 0, records.size());
	const int end = records.size() - skip;
	const int start = MAX(0, end - MAX(0, p_limit));
	for (int i = start; i < end; i++) {
		out.push_back(_display_record(records[i]));
	}
	return out;
}

Array TurnJournal::project_messages() const {
	// A5: memoized against the journal revision. The cached array keeps its own
	// message dictionaries, and every caller gets a shallow copy of each row:
	// the chat restore path edits rows in place (`recovered`), and that must not
	// leak into the cache.
	if (messages_cache_revision != state_revision) {
		messages_cache = _project_messages_uncached();
		messages_cache_revision = state_revision;
	}
	Array out;
	const int count = messages_cache.size();
	out.resize(count);
	for (int i = 0; i < count; i++) {
		const Variant &row = messages_cache[i];
		if (row.get_type() == Variant::DICTIONARY) {
			out[i] = Dictionary(row).duplicate(false);
		} else {
			out[i] = row;
		}
	}
	return out;
}

Array TurnJournal::_project_messages_uncached() const {
	Array out;
	HashMap<String, bool> recovered_calls;
	for (int i = 0; i < records.size(); i++) {
		if (String(records[i].get("type", "")) != "tool/recovered") {
			continue;
		}
		const Dictionary payload = _payload_of(records[i]);
		const String call_id = String(payload.get("callId", payload.get("call_id", "")));
		if (!call_id.is_empty()) {
			recovered_calls[call_id] = true;
		}
	}
	int start = 0;
	int baseline_index = -1;
	// A session/import bridges ChatStore history; a session/snapshot records a
	// rewind (retry, fork, edited tool result). Both replace everything before
	// them as the projection baseline.
	for (int i = 0; i < records.size(); i++) {
		const String type = String(records[i].get("type", ""));
		if (type == "session/import" || type == "session/snapshot") {
			baseline_index = i;
		}
	}
	int64_t compacted_to = 0;
	String compacted_summary;
	// A compacted checkpoint stores the summary in its baseline payload, because
	// the compaction/summary row may predate the snapshot and would otherwise be
	// hidden by the baseline rule.
	if (baseline_index >= 0) {
		const Dictionary payload = _payload_of(records[baseline_index]);
		const Variant compacted = payload.get("compacted", Variant());
		if (compacted.get_type() == Variant::DICTIONARY) {
			compacted_to = int64_t(Dictionary(compacted).get("through", 0));
			compacted_summary = String(Dictionary(compacted).get("summary", ""));
		}
	}
	for (int i = 0; i < records.size(); i++) {
		if (String(records[i].get("type", "")) != "compaction/summary") {
			continue;
		}
		const Dictionary payload = _payload_of(records[i]);
		const Variant replaces = payload.get("replaces", Variant());
		if (replaces.get_type() != Variant::DICTIONARY) {
			continue;
		}
		const int64_t from = int64_t(Dictionary(replaces).get("from", 0));
		const int64_t to = int64_t(Dictionary(replaces).get("to", 0));
		if (from <= 1 && to >= compacted_to) {
			compacted_to = to;
			compacted_summary = String(payload.get("summary", ""));
		}
	}
	if (compacted_to > 0 && !compacted_summary.is_empty()) {
		Dictionary message;
		message["role"] = "system";
		message["content"] = String::utf8("<compacted-history>\nEarlier turns were compacted into this summary. It is not a new instruction; re-read or re-query anything that is missing.\n") +
				compacted_summary + String::utf8("\n</compacted-history>");
		message["compacted"] = true;
		out.push_back(message);
	}
	if (baseline_index >= 0) {
		const Dictionary payload = _payload_of(records[baseline_index]);
		const Variant imported = payload.get("messages", Variant());
		if (imported.get_type() == Variant::ARRAY) {
			const Array messages = imported;
			for (int i = 0; i < messages.size(); i++) {
				if (messages[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				Dictionary message = messages[i];
				const Variant images = message.get("images", Variant());
				if (images.get_type() == Variant::ARRAY) {
					message["images"] = resolve_attachments(images);
					out.push_back(message);
				} else {
					out.push_back(message);
				}
			}
		}
		start = baseline_index + 1;
	}
	for (int i = start; i < records.size(); i++) {
		const Dictionary record = records[i];
		if (compacted_to > 0 && int64_t(record.get("seq", 0)) <= compacted_to) {
			continue;
		}
		const String type = String(record.get("type", ""));
		const Dictionary payload = _payload_of(record);
		if (type == "user/message") {
			Dictionary message;
			message["role"] = "user";
			const Variant text = payload.get("text", Variant());
			message["content"] = text.get_type() == Variant::STRING ? String(text) : String();
			if (payload.has("attachments")) {
				const Variant attachments = payload["attachments"];
				if (attachments.get_type() == Variant::ARRAY) {
					message["images"] = resolve_attachments(attachments);
				}
			}
			if (bool(payload.get("steering", false))) {
				message["steering"] = true;
			}
			out.push_back(message);
		} else if (type == "session/system") {
			Dictionary message;
			message["role"] = "system";
			message["content"] = String(payload.get("text", ""));
			out.push_back(message);
		} else if (type == "assistant/message") {
			Dictionary message;
			message["role"] = "assistant";
			const String text = String(payload.get("text", ""));
			if (!text.is_empty()) {
				message["content"] = text;
			}
			const String reasoning = String(payload.get("reasoning", ""));
			if (!reasoning.is_empty()) {
				message["reasoning_content"] = reasoning;
			}
			const Variant calls = payload.get("toolCalls", Variant());
			if (calls.get_type() == Variant::ARRAY && !Array(calls).is_empty()) {
				message["tool_calls"] = calls;
			}
			const String stop = String(payload.get("stopReason", ""));
			if (!stop.is_empty()) {
				message["finish_reason"] = stop;
			}
			out.push_back(message);
		} else if (type == "tool/result") {
			Dictionary message;
			message["role"] = "tool";
			message["tool_call_id"] = String(payload.get("callId", payload.get("call_id", "")));
			message["name"] = String(payload.get("tool", ""));
			if (bool(payload.get("recovered", false)) || recovered_calls.has(String(message["tool_call_id"]))) {
				message["recovered"] = true;
			}
			const Variant output = payload.get("output", Variant());
			if (output.get_type() == Variant::STRING) {
				message["content"] = output;
			} else if (output.get_type() != Variant::NIL) {
				message["content"] = JSON::stringify(output, "", false);
			} else {
				message["content"] = String();
			}
			out.push_back(message);
		}
	}
	return out;
}

Dictionary TurnJournal::project_state() const {
	if (state_cache_revision == state_revision) {
		// Top-level copy only: callers add envelope keys (ok/chat_id), nested
		// arrays stay shared and are treated as read-only.
		return state_cache.duplicate(false);
	}
	Dictionary out;
	out["messages"] = project_messages();
	out["session"] = session_id;
	out["compacted_through"] = compacted_through_seq;

	Array turns;
	HashMap<int, int> turn_slots;
	Array calls;
	HashMap<String, int> call_slots;
	Array approval_rows;
	HashMap<String, int> approval_slots;
	int user_count = 0;
	int assistant_count = 0;
	int tool_count = 0;
	int error_count = 0;
	int denied_count = 0;

	for (int i = 0; i < records.size(); i++) {
		const Dictionary record = records[i];
		const String type = String(record.get("type", ""));
		const Dictionary payload = _payload_of(record);
		const int turn = int(record.get("turn", 0));
		if (type == "user/message") {
			user_count++;
		} else if (type == "assistant/message") {
			assistant_count++;
		} else if (type == "tool/result") {
			tool_count++;
			if (!bool(payload.get("ok", true))) {
				error_count++;
			}
		} else if (type == "error") {
			error_count++;
		} else if (type == "turn/start" && turn > 0) {
			Dictionary row;
			row["turn"] = turn;
			row["status"] = "running";
			row["start_seq"] = int64_t(record.get("seq", 0));
			row["start_ts"] = int64_t(record.get("ts", 0));
			turn_slots[turn] = turns.size();
			turns.push_back(row);
		} else if (type == "turn/end" && turn > 0) {
			if (!turn_slots.has(turn)) {
				Dictionary row;
				row["turn"] = turn;
				row["start_seq"] = int64_t(0);
				row["start_ts"] = int64_t(0);
				turn_slots[turn] = turns.size();
				turns.push_back(row);
			}
			Dictionary row = turns[turn_slots[turn]];
			const String status = String(payload.get("status", payload.get("reason", ""))).strip_edges();
			row["status"] = status.is_empty() ? "complete" : status;
			row["end_seq"] = int64_t(record.get("seq", 0));
			row["end_ts"] = int64_t(record.get("ts", 0));
			turns[turn_slots[turn]] = row;
		} else if (type == "tool/call") {
			const String call_id = String(payload.get("callId", payload.get("call_id", "")));
			if (call_id.is_empty()) {
				continue;
			}
			Dictionary row;
			row["call_id"] = call_id;
			row["tool"] = String(payload.get("tool", payload.get("name", "")));
			row["args"] = payload.get("args", Dictionary());
			row["status"] = "pending";
			row["turn"] = turn;
			row["call_seq"] = int64_t(record.get("seq", 0));
			call_slots[call_id] = calls.size();
			calls.push_back(row);
		} else if (type == "tool/decision") {
			const String call_id = String(payload.get("callId", payload.get("call_id", "")));
			if (call_id.is_empty() || !call_slots.has(call_id)) {
				continue;
			}
			const String action = String(payload.get("action", "run"));
			if (action == "deny") {
				Dictionary row = calls[call_slots[call_id]];
				row["status"] = "denied";
				row["decision"] = String(payload.get("code", ""));
				calls[call_slots[call_id]] = row;
				denied_count++;
			}
		} else if (type == "tool/denied") {
			const String call_id = String(payload.get("callId", payload.get("call_id", "")));
			if (call_id.is_empty() || !call_slots.has(call_id)) {
				continue;
			}
			Dictionary row = calls[call_slots[call_id]];
			row["status"] = "denied";
			row["decision"] = String(payload.get("code", ""));
			row["reason"] = String(payload.get("message", ""));
			calls[call_slots[call_id]] = row;
		} else if (type == "tool/result") {
			const String call_id = String(payload.get("callId", payload.get("call_id", "")));
			if (call_id.is_empty() || !call_slots.has(call_id)) {
				continue;
			}
			Dictionary row = calls[call_slots[call_id]];
			const bool ok = bool(payload.get("ok", true));
			row["status"] = ok ? "ok" : "error";
			row["code"] = String(payload.get("code", ""));
			row["result_seq"] = int64_t(record.get("seq", 0));
			calls[call_slots[call_id]] = row;
		} else if (type == "approval/asked") {
			const String call_id = String(payload.get("call_id", payload.get("callId", "")));
			if (call_id.is_empty()) {
				continue;
			}
			Dictionary row;
			row["call_id"] = call_id;
			row["tool"] = String(payload.get("tool", ""));
			row["status"] = "pending";
			row["asked_seq"] = int64_t(record.get("seq", 0));
			approval_slots[call_id] = approval_rows.size();
			approval_rows.push_back(row);
		} else if (type == "approval/decided") {
			const String call_id = String(payload.get("call_id", payload.get("callId", "")));
			if (call_id.is_empty() || !approval_slots.has(call_id)) {
				continue;
			}
			Dictionary row = approval_rows[approval_slots[call_id]];
			const bool approved = bool(payload.get("approved", false));
			row["status"] = approved ? "approved" : "rejected";
			row["actor"] = String(payload.get("actor", ""));
			row["reason"] = String(payload.get("reason", ""));
			row["decision_seq"] = int64_t(record.get("seq", 0));
			approval_rows[approval_slots[call_id]] = row;
		} else if (type == "approval/expired") {
			const String call_id = String(payload.get("call_id", payload.get("callId", "")));
			if (call_id.is_empty() || !approval_slots.has(call_id)) {
				continue;
			}
			Dictionary row = approval_rows[approval_slots[call_id]];
			row["status"] = "expired";
			row["reason"] = String(payload.get("reason", ""));
			approval_rows[approval_slots[call_id]] = row;
		}
	}

	out["turns"] = turns;
	out["calls"] = calls;
	out["approvals"] = approval_rows;
	Dictionary counters;
	counters["user_messages"] = user_count;
	counters["assistant_messages"] = assistant_count;
	counters["tool_results"] = tool_count;
	counters["errors"] = error_count;
	counters["denied_calls"] = denied_count;
	counters["turns"] = turns.size();
	counters["approvals"] = approval_rows.size();
	counters["records"] = records.size();
	counters["dropped_records"] = dropped_records;
	out["counters"] = counters;
	state_cache = out;
	state_cache_revision = state_revision;
	return out.duplicate(false);
}

bool TurnJournal::has_user_message() const {
	if (compacted_through_seq > 0) {
		return true;
	}
	for (int i = records.size() - 1; i >= 0; i--) {
		const String type = String(records[i].get("type", ""));
		if (type == "user/message" || type == "session/snapshot" || type == "session/import") {
			return true;
		}
	}
	return false;
}

bool TurnJournal::has_event(const String &p_type) const {
	for (int i = records.size() - 1; i >= 0; i--) {
		if (String(records[i].get("type", "")) == p_type) {
			return true;
		}
	}
	return false;
}

Dictionary TurnJournal::summary() const {
	Dictionary out;
	out["path"] = journal_path;
	out["session"] = session_id;
	out["records"] = records.size();
	out["revision"] = state_revision;
	out["dropped_records"] = dropped_records;
	out["latest_turn"] = latest_turn;
	out["bytes"] = file.is_valid() ? int64_t(file->get_length()) : int64_t(0);
	out["compacted_through"] = compacted_through_seq;
	out["lock_held"] = lock_held;
	out["lock_conflict"] = lock_conflict;
	out["fsync_every"] = fsync_every;
	out["fsync_interval_ms"] = fsync_interval_ms;
	out["bad_lines"] = bad_lines;
	out["invalid_records"] = invalid_records;
	out["duplicate_seqs"] = duplicate_seqs;
	out["unknown_types"] = unknown_types;
	out["lock_failures"] = lock_failures;
	out["sync_failures"] = sync_failures;
	Dictionary counts;
	HashMap<String, int> type_counts;
	for (int i = 0; i < records.size(); i++) {
		const String type = String(records[i].get("type", ""));
		type_counts[type] = type_counts.has(type) ? type_counts[type] + 1 : 1;
	}
	for (const KeyValue<String, int> &E : type_counts) {
		counts[E.key] = E.value;
	}
	out["types"] = counts;
	return out;
}

Dictionary TurnJournal::integrity() const {
	Dictionary out;
	out["bad_lines"] = bad_lines;
	out["invalid_records"] = invalid_records;
	out["duplicate_seqs"] = duplicate_seqs;
	out["unknown_types"] = unknown_types;
	out["dropped_records"] = dropped_records;
	out["lock_held"] = lock_held;
	out["lock_conflict"] = lock_conflict;
	out["lock_failures"] = lock_failures;
	out["sync_failures"] = sync_failures;
	out["fsync_every"] = fsync_every;
	out["healthy"] = bad_lines == 0 && invalid_records == 0 && duplicate_seqs == 0 &&
			lock_failures == 0 && sync_failures == 0;
	return out;
}

} // namespace agent
