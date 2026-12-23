/**************************************************************************/
/*  agent_log.h                                                           */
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

#include "core/io/logger.h"
#include "core/os/mutex.h"
#include "core/string/ustring.h"
#include "core/templates/vector.h"
#include "core/variant/dictionary.h"

namespace agent {

// Bounded in-memory log tail for the editor process. The engine logger is the
// only producer; tools never read arbitrary files, so the path sandbox is not
// involved. The buffer is intentionally small and lossy at the oldest end.
class AgentLog : public Logger {
public:
	struct Entry {
		uint64_t seq = 0;
		String level;
		String text;
	};

	static AgentLog *ensure_installed();
	static AgentLog *get_singleton() { return singleton; }

	// Remove ANSI CSI sequences and fold other C0 controls to spaces. Public so
	// the file-tail tool can keep its NDJSON response valid without duplicating
	// the escape parser.
	static String sanitize_text(const String &p_text);

	virtual void logv(const char *p_format, va_list p_list, bool p_err) override;
	virtual void log_error(const char *p_function, const char *p_file, int p_line, const char *p_code, const char *p_rationale, bool p_editor_notify = false, ErrorType p_type = ERR_ERROR, const Vector<Ref<ScriptBacktrace>> &p_script_backtraces = {}) override;

	// p_level is all|info|warning|error. Returns the newest matching entries,
	// oldest first, along with counters needed for incremental polling.
	Dictionary query(int p_lines, const String &p_level, uint64_t p_since_seq) const;

	// Drop the in-memory tail without resetting next_seq, so incremental pollers
	// cannot mistake a cleared buffer for an old cursor. p_dry_run only reports
	// what would be removed.
	Dictionary clear(bool p_dry_run = false);

private:
	static AgentLog *singleton;

	mutable Mutex mutex;
	Vector<Entry> entries;
	uint64_t next_seq = 1;
	uint64_t dropped = 0;

	void _append(const String &p_level, const String &p_text);
};

} // namespace agent
