/**************************************************************************/
/*  agent_log.cpp                                                         */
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

#include "logs/agent_log.h"

#include "core/object/script_backtrace.h"
#include "core/os/os.h"

#include <cstdio>

namespace agent {

namespace {
constexpr int MAX_LINES = 2000;
constexpr int MAX_TEXT_BYTES = 8192;

// Godot logs contain ANSI colour sequences. JSON::stringify leaves raw ESC
// bytes in strings, which makes the external NDJSON response invalid JSON.
// Remove CSI sequences and fold the remaining C0 controls to spaces.
String _sanitize(const String &p_text) {
	String out;
	for (int i = 0; i < p_text.length(); i++) {
		const char32_t c = p_text[i];
		if (c == 0x1b && i + 1 < p_text.length() && p_text[i + 1] == '[') {
			i += 2;
			while (i < p_text.length() && !(p_text[i] >= 0x40 && p_text[i] <= 0x7e)) {
				i++;
			}
			continue;
		}
		if (c < 0x20 || c == 0x7f) {
			if (out.is_empty() || out[out.length() - 1] != ' ') {
				out += " ";
			}
			continue;
		}
		out += String::chr(c);
	}
	return out;
}
} // namespace

String AgentLog::sanitize_text(const String &p_text) {
	return _sanitize(p_text);
}

AgentLog *AgentLog::singleton = nullptr;

AgentLog *AgentLog::ensure_installed() {
	if (singleton == nullptr) {
		singleton = memnew(AgentLog);
		if (OS::get_singleton() != nullptr) {
			OS::get_singleton()->add_logger(singleton);
		}
	}
	return singleton;
}

void AgentLog::_append(const String &p_level, const String &p_text) {
	const String text = _sanitize(p_text).strip_edges(false, true);
	if (text.is_empty()) {
		return;
	}
	MutexLock<Mutex> locker(mutex);
	Entry entry;
	entry.seq = next_seq++;
	entry.level = p_level;
	entry.text = text.length() > MAX_TEXT_BYTES ? text.substr(0, MAX_TEXT_BYTES) : text;
	entries.push_back(entry);
	if (entries.size() > MAX_LINES) {
		entries.remove_at(0);
		dropped++;
	}
}

void AgentLog::logv(const char *p_format, va_list p_list, bool p_err) {
	char buffer[MAX_TEXT_BYTES];
	va_list copy;
	va_copy(copy, p_list);
	const int written = vsnprintf(buffer, sizeof(buffer), p_format, copy);
	va_end(copy);
	if (written <= 0) {
		return;
	}
	const int length = MIN(written, int(sizeof(buffer)) - 1);
	_append(p_err ? "error" : "info", String::utf8(buffer, length));
}

void AgentLog::log_error(const char *p_function, const char *p_file, int p_line, const char *p_code, const char *p_rationale, bool p_editor_notify, ErrorType p_type, const Vector<Ref<ScriptBacktrace>> &p_script_backtraces) {
	(void)p_editor_notify;
	(void)p_script_backtraces;

	const char *detail = (p_rationale != nullptr && *p_rationale != '\0') ? p_rationale : p_code;
	String text = String::utf8(error_type_string(p_type));
	text += ": ";
	text += String::utf8(detail != nullptr ? detail : "(no message)");
	if (p_function != nullptr && *p_function != '\0') {
		text += " at ";
		text += String::utf8(p_function);
		if (p_file != nullptr && *p_file != '\0') {
			text += " (";
			text += String::utf8(p_file);
			text += ":";
			text += itos(p_line);
			text += ")";
		}
	}
	_append(p_type == ERR_WARNING ? "warning" : "error", text);
}

Dictionary AgentLog::query(int p_lines, const String &p_level, uint64_t p_since_seq) const {
	Dictionary out;
	out["source"] = "engine";
	out["capacity"] = MAX_LINES;

	MutexLock<Mutex> locker(mutex);
	Vector<int> matched;
	for (int i = 0; i < entries.size(); i++) {
		const Entry &entry = entries[i];
		if (entry.seq <= p_since_seq) {
			continue;
		}
		if (p_level != "all" && entry.level != p_level) {
			continue;
		}
		matched.push_back(i);
	}

	const int matched_count = matched.size();
	const int start = matched_count > p_lines ? matched_count - p_lines : 0;
	Array lines;
	for (int i = start; i < matched_count; i++) {
		const Entry &entry = entries[matched[i]];
		Dictionary item;
		item["seq"] = int64_t(entry.seq);
		item["level"] = entry.level;
		item["text"] = entry.text;
		lines.push_back(item);
	}

	out["lines"] = lines;
	out["matched"] = matched_count;
	out["returned"] = lines.size();
	out["truncated"] = matched_count > lines.size();
	out["total_lines"] = entries.size();
	out["oldest_seq"] = entries.is_empty() ? int64_t(next_seq) : int64_t(entries[0].seq);
	out["next_seq"] = int64_t(next_seq);
	out["dropped"] = int64_t(dropped);
	return out;
}

Dictionary AgentLog::clear(bool p_dry_run) {
	Dictionary out;
	MutexLock<Mutex> locker(mutex);
	out["cleared_count"] = int64_t(entries.size());
	out["oldest_seq_before"] = entries.is_empty() ? int64_t(next_seq) : int64_t(entries[0].seq);
	out["next_seq"] = int64_t(next_seq);
	if (!p_dry_run) {
		entries.clear();
	}
	out["oldest_seq"] = p_dry_run
			? (entries.is_empty() ? int64_t(next_seq) : int64_t(entries[0].seq))
			: int64_t(next_seq);
	out["cleared"] = !p_dry_run;
	return out;
}

} // namespace agent
