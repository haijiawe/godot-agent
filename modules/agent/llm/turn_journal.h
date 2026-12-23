/**************************************************************************/
/*  turn_journal.h                                                        */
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

#pragma once

#include "core/io/file_access.h"
#include "core/string/ustring.h"
#include "core/templates/vector.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"
#include "core/variant/variant.h"

#include <functional>

namespace agent {

// Append-only session log. The envelope follows events-v1: v/seq/id/ts/session
// plus optional turn/step and a type/payload pair. ChatStore remains the UI
// cache, but project_messages() derives the model-facing transcript from this
// log, which is the direction the new kernel is moving to.
class TurnJournal {
public:
	~TurnJournal() { close(); }
	void initialize(const String &p_path, const String &p_session = String());
	void close();
	void clear();

	// p_turn/p_step are 1-based; both are omitted from the envelope when zero.
	void append(const String &p_type, const Dictionary &p_data, int p_turn, int p_step);

	// Legacy view used by the dock timeline: seq/turn/step/type/at/data.
	Array events(int p_limit = 200, int p_offset = 0) const;
	Dictionary summary() const;
	// Fold user/assistant/tool rows (or the last session/import) into model messages.
	Array project_messages() const;
	// Full event-derived state: messages, turns, tool calls, approvals and
	// counters. Messages alone are enough for the model, but the UI and audit
	// tools need the other three to stop trusting ChatStore as a second truth.
	Dictionary project_state() const;
	// Append one compaction/summary event that stands in for the complete turns
	// before `p_keep_turns`. The cut is always on a turn/end boundary, so a
	// projection never sees a half turn. Returns false when no new boundary exists.
	bool compact_to(const String &p_summary, int p_keep_turns = 2);
	// Upgrade the summary for the range already folded by compact_to. The event
	// log stays append-only: a second compaction/summary row with the same
	// replaces range wins in projection, so a model-generated summary can
	// replace the deterministic digest without rewriting history.
	bool replace_compaction(const String &p_summary);
	// 0 (default) = flush every append, fsync at most once per fsync_interval_ms;
	// 1 = fsync every append; >1 = fsync every N appends.
	void set_fsync_every(int p_every) { fsync_every = p_every < 0 ? 0 : p_every; }
	void set_fsync_interval_ms(int p_interval) { fsync_interval_ms = p_interval < 0 ? 0 : p_interval; }
	int64_t compacted_through() const { return compacted_through_seq; }
	String compaction_summary() const { return compacted_summary_text; }
	// A5: monotonic counter bumped on every mutation that can change a
	// projection (append, load, clear, compaction). `project_messages()` and
	// `project_state()` memoize their result against it, so repeated reads
	// between journal writes are O(1) instead of re-walking every record.
	uint64_t revision() const { return state_revision; }
	bool has_lock() const { return lock_held; }
	Dictionary integrity() const;
	bool has_user_message() const;
	bool has_event(const String &p_type) const;
	void set_event_listener(std::function<void(const Dictionary &)> p_listener) { event_listener = p_listener; }

	bool is_open() const { return file.is_valid(); }
	int size() const { return records.size(); }
	int last_turn() const { return latest_turn; }
	String path() const { return journal_path; }
	String session() const { return session_id; }

	// Attachment bodies live beside the log, never inside a JSONL line. The
	// returned name is what the event payload records.
	String put_blob(const PackedByteArray &p_bytes);
	PackedByteArray get_blob(const String &p_name) const;
	String blob_path(const String &p_name) const;
	// Replace `blobId` references with their base64 bodies for projection or
	// UI replay. Missing bodies are left as references, never invented.
	Array resolve_attachments(const Array &p_refs) const;

private:
	void _load();
	bool _ensure_open();
	void _rotate_if_needed();
	bool _acquire_lock();
	void _release_lock();
	bool _open_sync_handle();
	void _close_sync_handle();
	bool _sync_file();
	void _update_compaction_state();
	Array _project_messages_uncached() const;
	static bool _known_event_type(const String &p_type);
	Dictionary _payload_of(const Dictionary &p_record) const;
	Dictionary _display_record(const Dictionary &p_record) const;

	String journal_path;
	String blob_root;
	String session_id;
	Ref<FileAccess> file;
	Vector<Dictionary> records;
	std::function<void(const Dictionary &)> event_listener;
	int64_t next_seq = 1;
	int latest_turn = 0;
	int dropped_records = 0;
	// Integrity counters are intentionally monotonic for the lifetime of this
	// journal object. They never rewrite the file, so a damaged row stays visible
	// in summary() instead of disappearing into a debug print.
	int bad_lines = 0;
	int invalid_records = 0;
	int duplicate_seqs = 0;
	int unknown_types = 0;
	int lock_failures = 0;
	int sync_failures = 0;
	// 0 = flush every append (to the OS) and fsync at most once per
	// fsync_interval_ms; >0 = fsync every N appends. A turn appends a dozen
	// events per tool step, so fsync-per-event stalled the main thread.
	int fsync_every = 0;
	int fsync_interval_ms = 500;
	int64_t last_sync_ms = 0;
	int append_since_sync = 0;
	bool lock_held = false;
	bool lock_conflict = false;
	void *lock_handle = nullptr;
	int lock_fd = -1;
	void *sync_handle = nullptr;
	int sync_fd = -1;
	int64_t compacted_through_seq = 0;
	String compacted_summary_text;
	mutable uint64_t state_revision = 1;
	mutable uint64_t messages_cache_revision = 0;
	mutable Array messages_cache;
	mutable uint64_t state_cache_revision = 0;
	mutable Dictionary state_cache;
	void _touch() { state_revision++; }
	static const int MAX_RECORDS = 4000;
	static const int ROTATE_BYTES = 8 * 1024 * 1024;
};

} // namespace agent
