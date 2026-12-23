/**************************************************************************/
/*  market_install.cpp                                                    */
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

#include "market/market_install.h"

#include "net/net_fetch.h"

#include "core/crypto/hashing_context.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/os/time.h"

#include "modules/zip/zip_reader.h"

namespace agent {

namespace {

constexpr int64_t MAX_INDEX_BYTES = 4 * 1024 * 1024;
constexpr int64_t MAX_DOWNLOAD_BYTES = 64 * 1024 * 1024;
constexpr int MAX_FILES = 2000;
constexpr int64_t MAX_FILE_BYTES = 8 * 1024 * 1024;
constexpr int64_t MAX_TOTAL_BYTES = 64 * 1024 * 1024;
constexpr int MAX_NAME_LENGTH = 240;
const char *TEMP_DIR = "user://agent/market_tmp";

String _join_path(const String &p_root, const String &p_relative) {
	return p_root.ends_with("/") ? p_root + p_relative : p_root + "/" + p_relative;
}

// A zip entry name is attacker-controlled text. It becomes a path only if every
// part of it is a plain name: no absolute root, no drive or stream colon, no
// parent hops, nothing empty.
bool _safe_relative(const String &p_name, String &r_out, String &r_error) {
	String name = p_name.replace("\\", "/").strip_edges();
	if (name.is_empty()) {
		r_error = "an archive entry has an empty name";
		return false;
	}
	if (name.length() > MAX_NAME_LENGTH) {
		r_error = "an archive entry name is longer than " + itos(MAX_NAME_LENGTH) + " characters";
		return false;
	}
	if (name.begins_with("/") || name.contains(":")) {
		r_error = "refused archive entry " + name + ": absolute or drive-qualified paths are not allowed";
		return false;
	}
	const Vector<String> parts = name.split("/");
	Vector<String> kept;
	for (int i = 0; i < parts.size(); i++) {
		const String part = parts[i];
		if (part.is_empty() || part == ".") {
			continue;
		}
		if (part == "..") {
			r_error = "refused archive entry " + name + ": it climbs out of its own directory";
			return false;
		}
		kept.push_back(part);
	}
	if (kept.is_empty()) {
		r_error = "refused archive entry " + name + ": it names no file";
		return false;
	}
	String joined;
	for (int i = 0; i < kept.size(); i++) {
		if (i > 0) {
			joined += "/";
		}
		joined += kept[i];
	}
	r_out = joined;
	return true;
}

void _rollback(const Array &p_written) {
	// Best effort: the caller is already returning an error, and a file that
	// survives the rollback is listed nowhere as installed.
	for (int i = 0; i < p_written.size(); i++) {
		DirAccess::remove_absolute(String(p_written[i]));
	}
}

} // namespace

String market_sha256_hex(const PackedByteArray &p_bytes) {
	Ref<HashingContext> context;
	context.instantiate();
	if (context->start(HashingContext::HASH_SHA256) != OK) {
		return String();
	}
	if (context->update(p_bytes) != OK) {
		return String();
	}
	const PackedByteArray digest = context->finish();
	return String::hex_encode_buffer(digest.ptr(), digest.size());
}

bool market_load_index(const String &p_source, MarketIndex &r_index, String &r_error) {
	const String source = p_source.strip_edges();
	if (source.is_empty()) {
		r_error = "an index source is required: an http(s) URL or a res:// / user:// path";
		return false;
	}
	String text;
	if (source.begins_with("http://") || source.begins_with("https://")) {
		const Dictionary got = agent_http_get(source, 30000, MAX_INDEX_BYTES);
		if (!bool(got.get("ok", false))) {
			r_error = String(got.get("message", "could not read the index"));
			return false;
		}
		const PackedByteArray body = got.get("body", PackedByteArray());
		text = String::utf8(reinterpret_cast<const char *>(body.ptr()), body.size());
	} else {
		if (!FileAccess::exists(source)) {
			r_error = "no index at " + source;
			return false;
		}
		Ref<FileAccess> file = FileAccess::open(source, FileAccess::READ);
		if (file.is_null()) {
			r_error = "cannot open " + source;
			return false;
		}
		text = file->get_as_text();
	}
	if (text.strip_edges().is_empty()) {
		r_error = source + " is empty";
		return false;
	}
	r_index = market_parse_index(text);
	if (!r_index.ok) {
		r_error = source + ": " + r_index.error;
		return false;
	}
	return true;
}

bool market_resolve_target(const String &p_target, const String &p_id, String &r_target, String &r_error) {
	String target = p_target.strip_edges();
	if (target.is_empty()) {
		// The id becomes a directory name, so anything that is not a plain name is
		// folded to a dash rather than trusted.
		String safe;
		for (int i = 0; i < p_id.length(); i++) {
			const char32_t c = p_id[i];
			const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
					c == '.' || c == '_' || c == '-';
			safe += plain ? String::chr(c) : String("-");
		}
		if (safe.is_empty()) {
			r_error = "the package id cannot name a directory";
			return false;
		}
		target = "res://addons/" + safe;
	}
	while (target.ends_with("/")) {
		target = target.substr(0, target.length() - 1);
	}
	const bool under_addons = target.begins_with("res://addons/");
	const bool under_agent = target.begins_with("user://agent/market/");
	if (!under_addons && !under_agent) {
		r_error = "a package may only be installed under res://addons/ or user://agent/market/ (asked for " + target + ")";
		return false;
	}
	const String tail = under_addons ? target.substr(String("res://addons/").length()) : target.substr(String("user://agent/market/").length());
	if (tail.is_empty()) {
		r_error = "a package needs its own directory under " + (under_addons ? String("res://addons/") : String("user://agent/market/"));
		return false;
	}
	const Vector<String> parts = tail.split("/");
	for (int i = 0; i < parts.size(); i++) {
		if (parts[i].is_empty() || parts[i] == "." || parts[i] == "..") {
			r_error = "refused target " + target + ": it contains a path hop";
			return false;
		}
	}
	r_target = target;
	return true;
}

MarketInstallOutcome market_install(const MarketEntry &p_entry, const String &p_target, bool p_strip_root, int p_timeout_sec) {
	MarketInstallOutcome out;
	out.id = p_entry.id;
	out.version = p_entry.version;

	String target;
	String target_error;
	if (!market_resolve_target(p_target, p_entry.id, target, target_error)) {
		out.code = "bad_target";
		out.message = target_error;
		return out;
	}
	out.target = target;

	const Dictionary got = agent_http_get(p_entry.url, MAX(1000, p_timeout_sec * 1000), MAX_DOWNLOAD_BYTES);
	if (!bool(got.get("ok", false))) {
		out.code = String(got.get("error", "download_failed"));
		out.message = String(got.get("message", "could not download " + p_entry.url));
		return out;
	}
	const PackedByteArray body = got.get("body", PackedByteArray());
	if (body.is_empty()) {
		out.code = "download_empty";
		out.message = "the download was empty";
		return out;
	}

	// The hash is checked over exactly what came back from the socket, before a
	// single byte is interpreted as an archive.
	const String digest = market_sha256_hex(body);
	out.sha256 = digest;
	if (digest.is_empty()) {
		out.code = "hash_failed";
		out.message = "could not hash the download";
		return out;
	}
	if (!p_entry.sha256.is_empty() && digest.to_lower() != p_entry.sha256.to_lower()) {
		out.code = "sha256_mismatch";
		out.message = "the download does not match the index: expected " + p_entry.sha256.to_lower() + ", got " + digest;
		return out;
	}

	const Error made = DirAccess::make_dir_recursive_absolute(TEMP_DIR);
	if (made != OK && made != ERR_ALREADY_EXISTS) {
		out.code = "io_error";
		out.message = "cannot create " + String(TEMP_DIR);
		return out;
	}
	const String zip_path = _join_path(TEMP_DIR, p_entry.id + "-" + p_entry.version + ".zip");
	{
		Ref<FileAccess> file = FileAccess::open(zip_path, FileAccess::WRITE);
		if (file.is_null()) {
			out.code = "io_error";
			out.message = "cannot write " + zip_path;
			return out;
		}
		file->store_buffer(body);
		file->flush();
	}

	Ref<ZIPReader> reader;
	reader.instantiate();
	if (reader.is_null() || reader->open(zip_path) != OK) {
		DirAccess::remove_absolute(zip_path);
		out.code = "bad_archive";
		out.message = "the download is not a zip archive";
		return out;
	}
	const PackedStringArray raw_names = reader->get_files();

	// Keep the archive name beside the normalized one: the reader needs the exact
	// name the archive stores, while every decision below is made on the
	// normalized form.
	Vector<String> archive_names;
	Vector<String> normalized;
	for (int i = 0; i < raw_names.size(); i++) {
		const String raw = String(raw_names[i]);
		const String name = raw.replace("\\", "/").strip_edges();
		if (name.is_empty() || name.ends_with("/")) {
			continue;
		}
		archive_names.push_back(raw);
		normalized.push_back(name);
	}
	if (normalized.is_empty()) {
		DirAccess::remove_absolute(zip_path);
		out.code = "empty_archive";
		out.message = "the archive has no files";
		return out;
	}

	// Every entry shares a folder when the archive came out of a source bundle.
	// Stripping it is what makes `addons/<id>/plugin.cfg` land where the engine
	// looks for a plugin instead of one level down.
	String shared_root;
	if (p_strip_root) {
		const int slash = normalized[0].find("/");
		if (slash > 0) {
			const String candidate = normalized[0].substr(0, slash);
			bool shared = true;
			for (int i = 0; i < normalized.size(); i++) {
				if (!normalized[i].begins_with(candidate + "/")) {
					shared = false;
					break;
				}
			}
			shared_root = shared ? candidate + "/" : String();
		}
	}

	if (normalized.size() > MAX_FILES) {
		DirAccess::remove_absolute(zip_path);
		out.code = "too_many_files";
		out.message = "the archive has " + itos(normalized.size()) + " files, more than the " + itos(MAX_FILES) + " this installer accepts";
		return out;
	}

	Vector<String> relative_names;
	Vector<String> logical_paths;
	for (int i = 0; i < normalized.size(); i++) {
		String name = normalized[i];
		if (!shared_root.is_empty()) {
			// `shared_root` is only set when every entry has it, so this cannot miss;
			// the check stays because the alternative is a silent `substr` on a name
			// that did not match.
			name = name.substr(shared_root.length());
		}
		String relative;
		String entry_error;
		if (!_safe_relative(name, relative, entry_error)) {
			DirAccess::remove_absolute(zip_path);
			out.code = "unsafe_entry";
			out.message = entry_error;
			return out;
		}
		relative_names.push_back(relative);
		logical_paths.push_back(_join_path(target, relative));
	}

	// One file at a time, with the running total checked as it grows: the caps are
	// on what would land on disk, not on a number the archive claims. A cap that
	// trips mid-way deletes what this install already wrote, so a refused archive
	// leaves no half package behind.
	int64_t total = 0;
	for (int i = 0; i < archive_names.size(); i++) {
		const PackedByteArray bytes = reader->read_file(archive_names[i], true);
		if (int64_t(bytes.size()) > MAX_FILE_BYTES) {
			_rollback(out.written);
			DirAccess::remove_absolute(zip_path);
			out.code = "file_too_large";
			out.message = relative_names[i] + " is larger than " + itos(int(MAX_FILE_BYTES / (1024 * 1024))) + " MB";
			return out;
		}
		total += int64_t(bytes.size());
		if (total > MAX_TOTAL_BYTES) {
			_rollback(out.written);
			DirAccess::remove_absolute(zip_path);
			out.code = "archive_too_large";
			out.message = "the unpacked archive is larger than " + itos(int(MAX_TOTAL_BYTES / (1024 * 1024))) + " MB";
			return out;
		}
		const String logical = logical_paths[i];
		const String dir = logical.get_base_dir();
		if (!dir.is_empty()) {
			const Error dir_err = DirAccess::make_dir_recursive_absolute(dir);
			if (dir_err != OK && dir_err != ERR_ALREADY_EXISTS) {
				_rollback(out.written);
				DirAccess::remove_absolute(zip_path);
				out.code = "io_error";
				out.message = "cannot create " + dir;
				return out;
			}
		}
		Ref<FileAccess> file = FileAccess::open(logical, FileAccess::WRITE);
		if (file.is_null()) {
			_rollback(out.written);
			DirAccess::remove_absolute(zip_path);
			out.code = "io_error";
			out.message = "cannot write " + logical;
			return out;
		}
		file->store_buffer(bytes);
		file->flush();
		out.written.push_back(logical);
		out.files++;
	}
	DirAccess::remove_absolute(zip_path);
	out.bytes = total;

	MarketInstalled record;
	record.id = p_entry.id;
	record.version = p_entry.version;
	record.sha256 = digest;
	record.source = p_entry.url;
	record.kind = p_entry.kind;
	record.target = target;
	record.files = out.written;
	record.installed_at = Time::get_singleton() != nullptr ? int64_t(Time::get_singleton()->get_unix_time_from_system() * 1000.0) : 0;
	record.bytes = total;

	MarketStore store;
	String record_error;
	if (!store.record(record, record_error)) {
		out.code = "record_failed";
		out.message = "the files were written but the install could not be recorded: " + record_error;
		return out;
	}
	out.ok = true;
	return out;
}

bool market_uninstall(const MarketInstalled &p_record, int &r_removed, String &r_error) {
	r_removed = 0;
	const String prefix = p_record.target + "/";
	Vector<String> directories;
	for (int i = 0; i < p_record.files.size(); i++) {
		const String logical = String(p_record.files[i]);
		// A record edited by hand must not turn uninstall into "delete anything".
		if (!logical.begins_with(prefix)) {
			r_error = "refused to delete " + logical + ": it is outside " + p_record.target;
			return false;
		}
		if (FileAccess::exists(logical)) {
			if (DirAccess::remove_absolute(logical) != OK) {
				r_error = "cannot delete " + logical;
				return false;
			}
			r_removed++;
		}
		String dir = logical.get_base_dir();
		while (dir.length() > p_record.target.length()) {
			if (!directories.has(dir)) {
				directories.push_back(dir);
			}
			dir = dir.get_base_dir();
		}
	}
	// Deepest first: a directory only disappears once everything under it is gone.
	for (int i = 0; i < directories.size(); i++) {
		for (int j = i + 1; j < directories.size(); j++) {
			if (directories[j].length() > directories[i].length()) {
				const String swap = directories[i];
				directories.write[i] = directories[j];
				directories.write[j] = swap;
			}
		}
	}
	for (int i = 0; i < directories.size(); i++) {
		// Fails when the directory still holds something we do not own; that is the
		// answer we want, so the error is ignored.
		DirAccess::remove_absolute(directories[i]);
	}
	DirAccess::remove_absolute(p_record.target);
	return true;
}

} // namespace agent
