/**************************************************************************/
/*  log_tail.cpp                                                          */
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

#include "logs/log_tail.h"

#include "core/io/file_access.h"

#include <cstring>

namespace agent {

namespace {

constexpr int64_t LOG_TAIL_CHUNK_BYTES = 64 * 1024;
constexpr int64_t LOG_TAIL_MAX_BYTES = 64 * 1024 * 1024;

Array _read_last_lines(const Ref<FileAccess> &p_file, int p_max_lines, int64_t p_max_bytes, bool &r_truncated) {
	Array lines;
	r_truncated = false;
	if (p_file.is_null()) {
		return lines;
	}

	// Callers may read through a handle that another subsystem uses for append
	// (the event log). Save and restore its cursor on every path.
	const uint64_t saved_position = p_file->get_position();
	const int64_t file_size = p_file->get_length();
	if (file_size > 0) {
		const int wanted = CLAMP(p_max_lines, 1, 10000);
		const int64_t max_bytes = CLAMP(p_max_bytes, int64_t(1024), LOG_TAIL_MAX_BYTES);
		int64_t read_start = file_size;
		Vector<Vector<uint8_t>> chunks;
		int64_t total_bytes = 0;
		int newline_count = 0;

		while (read_start > 0 && total_bytes < max_bytes && newline_count <= wanted) {
			const int64_t chunk_size = MIN<int64_t>(LOG_TAIL_CHUNK_BYTES, MIN(read_start, max_bytes - total_bytes));
			read_start -= chunk_size;
			p_file->seek(read_start);
			const PackedByteArray chunk = p_file->get_buffer(int(chunk_size));
			if (chunk.is_empty()) {
				read_start = 0;
				break;
			}
			for (int i = 0; i < chunk.size(); i++) {
				if (chunk[i] == '\n') {
					newline_count++;
				}
			}
			chunks.push_back(chunk);
			total_bytes += chunk.size();
		}

		if (!chunks.is_empty()) {
			// Chunks were collected from the end backwards. Assemble once instead of
			// prepending every 64 KiB chunk into a growing buffer (O(n^2) on a big log).
			Vector<uint8_t> tail;
			tail.resize(int(total_bytes));
			int offset = 0;
			for (int i = chunks.size() - 1; i >= 0; i--) {
				memcpy(tail.ptrw() + offset, chunks[i].ptr(), chunks[i].size());
				offset += chunks[i].size();
			}

			int begin = 0;
			if (read_start > 0) {
				// The tail can begin inside a multi-byte UTF-8 character. Skip the
				// continuation bytes so String::utf8 never receives a broken prefix.
				while (begin < tail.size() && (tail[begin] & 0xC0) == 0x80) {
					begin++;
				}
			}
			String text = String::utf8(reinterpret_cast<const char *>(tail.ptr()) + begin, tail.size() - begin);
			if (read_start > 0) {
				// The first line in the byte window may be partial; discard it.
				const int newline = text.find("\n");
				text = newline >= 0 ? text.substr(newline + 1) : String();
			}

			const PackedStringArray raw_lines = text.split("\n");
			const int first = MAX(0, raw_lines.size() - wanted);
			for (int i = first; i < raw_lines.size(); i++) {
				String line = raw_lines[i];
				if (line.ends_with("\r")) {
					line = line.substr(0, line.length() - 1);
				}
				lines.push_back(line);
			}
			r_truncated = read_start > 0 || raw_lines.size() > wanted;
		}
	}

	p_file->seek(saved_position);
	return lines;
}

} // namespace

Array read_last_lines(const String &p_path, int p_max_lines, int64_t p_max_bytes, bool &r_truncated, bool &r_exists) {
	Array lines;
	r_truncated = false;
	r_exists = false;
	if (p_path.is_empty()) {
		return lines;
	}

	Ref<FileAccess> file = FileAccess::open(p_path, FileAccess::READ);
	if (file.is_null()) {
		return lines;
	}
	r_exists = true;
	return _read_last_lines(file, p_max_lines, p_max_bytes, r_truncated);
}

Array read_last_lines(const Ref<FileAccess> &p_file, int p_max_lines, int64_t p_max_bytes, bool &r_truncated) {
	return _read_last_lines(p_file, p_max_lines, p_max_bytes, r_truncated);
}

} // namespace agent
