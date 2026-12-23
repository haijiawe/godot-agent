/**************************************************************************/
/*  patch_tools.cpp                                                       */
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

#include "workspace/patch_tools.h"

#include "agent_host.h"
#include "sandbox/sandbox.h"
#include "workspace/editor_file_sync.h"
#include "workspace/patch.h"
#include "workspace/text.h"
#include "workspace/workspace_util.h"

#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/string/print_string.h"
#include "core/tool_args.h"

#include <cstring>

namespace agent {

struct PlannedFile {
	PatchFile patch;
	PathResolution resolved;
	bool exists = false;
	bool bom = false;
	String current;
	String current_sha;
	String new_text;
	bool already = false;
	bool changed = false;
	String action;
};

// How far a numbered hunk may slide from its recorded line, and how tolerant
// its context lines are (fuzz). A model counts lines by eye, so a hunk is
// routinely a few lines off even though every line it quotes is real; the old
// rule (exact match at the recorded line, or conflict) rejected those patches
// and cost a whole retry. Like `patch` / `git apply`, the hunk is located by
// its own old-side lines: first at the recorded position, then at increasing
// offsets. Fuzz forgives only whitespace in context lines (0 exact, 1 trimmed,
// 2 whitespace-collapsed). Added and removed lines must always match verbatim,
// so a hunk that quotes the wrong context is still a conflict.
constexpr int HUNK_MAX_OFFSET = 500;
constexpr int HUNK_MAX_FUZZ = 2;

static String collapse_whitespace(const String &p_text) {
	String out;
	bool pending_space = false;
	for (int i = 0; i < p_text.length(); i++) {
		const char32_t c = p_text[i];
		if (c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v') {
			if (!out.is_empty()) {
				pending_space = true;
			}
			continue;
		}
		if (pending_space) {
			out += " ";
			pending_space = false;
		}
		out += String::chr(c);
	}
	return out;
}

static bool patch_line_matches(const String &p_file_line, const PatchLine &p_patch_line, int p_fuzz) {
	if (p_file_line == p_patch_line.text) {
		return true;
	}
	// A removed/expected line is a hard contract even at the highest fuzz.
	if (p_patch_line.kind != ' ' || p_fuzz <= 0) {
		return false;
	}
	const String file_trimmed = p_file_line.strip_edges();
	const String patch_trimmed = p_patch_line.text.strip_edges();
	if (file_trimmed == patch_trimmed) {
		return true;
	}
	if (p_fuzz <= 1) {
		return false;
	}
	return collapse_whitespace(file_trimmed) == collapse_whitespace(patch_trimmed);
}

static bool apply_hunks_internal(const PatchFile &p_file, const Vector<String> &p_old_lines, bool p_old_final_newline, Vector<String> &r_out, bool &r_final_newline, String &r_conflict, int &r_conflict_line, bool p_reverse, Array *r_fuzz = nullptr) {
	int cursor = 0;
	for (int h = 0; h < p_file.hunks.size(); h++) {
		const PatchHunk &hunk = p_file.hunks[h];
		int hunk_old_start = p_reverse ? hunk.new_start : hunk.old_start;
		int hunk_old_count = p_reverse ? hunk.new_count : hunk.old_count;
		int start = 0;
		int used_fuzz = 0;
		int old_side_size = 0;
		if (hunk.fuzzy) {
			// No line numbers: the old-side lines are the anchor. Find the first
			// exact run at or after the previous hunk.
			Vector<String> anchor;
			for (int i = 0; i < hunk.lines.size(); i++) {
				char kind = hunk.lines[i].kind;
				if (p_reverse) {
					if (kind == '+') {
						kind = '-';
					} else if (kind == '-') {
						kind = '+';
					}
				}
				if (kind == ' ' || kind == '-') {
					anchor.push_back(hunk.lines[i].text);
				}
			}
			if (anchor.is_empty()) {
				// Pure insertion with no context: keep it where the file stands.
				start = cursor;
				hunk_old_count = 0;
			} else {
				int found = -1;
				for (int at = cursor; at + anchor.size() <= p_old_lines.size(); at++) {
					bool match = true;
					for (int j = 0; j < anchor.size(); j++) {
						if (p_old_lines[at + j] != anchor[j]) {
							match = false;
							break;
						}
					}
					if (match) {
						found = at;
						break;
					}
				}
				if (found < 0) {
					r_conflict = "hunk context block does not appear in the file";
					r_conflict_line = cursor + 1;
					return false;
				}
				start = found;
				hunk_old_count = anchor.size();
			}
			old_side_size = hunk_old_count;
		} else {
			// Old-side lines (context + deletions) this hunk expects to find.
			Vector<PatchLine> old_side;
			for (int i = 0; i < hunk.lines.size(); i++) {
				char kind = hunk.lines[i].kind;
				if (p_reverse) {
					if (kind == '+') {
						kind = '-';
					} else if (kind == '-') {
						kind = '+';
					}
				}
				if (kind == ' ' || kind == '-') {
					PatchLine entry;
					entry.kind = kind;
					entry.text = hunk.lines[i].text;
					old_side.push_back(entry);
				}
			}
			old_side_size = old_side.size();
			hunk_old_count = old_side_size;
			// Unified-diff line numbers are 1-based; a zero old count inserts
			// *after* old_start instead of replacing a line.
			const int nominal = hunk_old_count == 0 ? hunk_old_start : hunk_old_start - 1;
			const int old_total = p_old_lines.size();
			bool located = false;
			// Exact matches at any offset win over a fuzzed match at the nominal
			// line, so whitespace tolerance never pulls a hunk to the wrong spot.
			for (int fuzz = 0; fuzz <= HUNK_MAX_FUZZ && !located; fuzz++) {
				for (int off = 0; off <= HUNK_MAX_OFFSET && !located; off++) {
					for (int step = 0; step < (off == 0 ? 1 : 2); step++) {
						const int at = nominal + (step == 0 ? off : -off);
						if (at < cursor || at + old_side_size > old_total) {
							continue;
						}
						bool match = true;
						for (int j = 0; j < old_side_size; j++) {
							if (!patch_line_matches(p_old_lines[at + j], old_side[j], fuzz)) {
								match = false;
								break;
							}
						}
						if (match) {
							start = at;
							used_fuzz = fuzz;
							located = true;
							break;
						}
					}
				}
			}
			if (!located) {
				r_conflict = vformat("hunk %d: its old lines were not found near line %d (searched %d lines each way, fuzz %d)",
						h + 1, nominal + 1, HUNK_MAX_OFFSET, HUNK_MAX_FUZZ);
				r_conflict_line = nominal + 1;
				return false;
			}
			if (r_fuzz != nullptr && (start != nominal || used_fuzz > 0)) {
				Dictionary note;
				note["hunk"] = h + 1;
				note["offset"] = start - nominal;
				note["fuzz"] = used_fuzz;
				note["line"] = start + 1;
				r_fuzz->push_back(note);
			}
		}
		if (start < cursor || start + hunk_old_count > p_old_lines.size()) {
			r_conflict = "hunk range is outside the current file";
			r_conflict_line = start + 1;
			return false;
		}
		for (int i = cursor; i < start; i++) {
			r_out.push_back(p_old_lines[i]);
		}
		int old_index = start;
		for (int i = 0; i < hunk.lines.size(); i++) {
			const PatchLine &line = hunk.lines[i];
			char kind = line.kind;
			if (p_reverse) {
				if (kind == '+') {
					kind = '-';
				} else if (kind == '-') {
					kind = '+';
				}
			}
			if (kind == ' ' || kind == '-') {
				PatchLine expected;
				expected.kind = kind;
				expected.text = line.text;
				if (old_index >= p_old_lines.size() ||
						!patch_line_matches(p_old_lines[old_index], expected, used_fuzz)) {
					r_conflict = kind == ' ' ? "context line does not match the current file" : "deleted line does not match the current file";
					r_conflict_line = old_index + 1;
					return false;
				}
				if (kind == ' ') {
					// Keep the file's own whitespace for a fuzzed context line.
					r_out.push_back(p_old_lines[old_index]);
				}
				old_index++;
			} else if (kind == '+') {
				r_out.push_back(line.text);
			}
		}
		if (old_index != start + hunk_old_count) {
			r_conflict = "hunk consumed the wrong number of old lines";
			r_conflict_line = old_index + 1;
			return false;
		}
		cursor = old_index;
	}
	for (int i = cursor; i < p_old_lines.size(); i++) {
		r_out.push_back(p_old_lines[i]);
	}
	r_final_newline = p_old_final_newline;
	if (p_file.create) {
		r_final_newline = !p_reverse;
	} else if (p_file.remove) {
		r_final_newline = p_reverse;
	}
	return true;
}

static bool apply_hunks(const PatchFile &p_file, const Vector<String> &p_old_lines, bool p_old_final_newline, Vector<String> &r_out, bool &r_final_newline, String &r_conflict, int &r_conflict_line, Array *r_fuzz = nullptr) {
	return apply_hunks_internal(p_file, p_old_lines, p_old_final_newline, r_out, r_final_newline, r_conflict, r_conflict_line, false, r_fuzz);
}

static bool apply_hunks_reverse(const PatchFile &p_file, const Vector<String> &p_new_lines, bool p_new_final_newline, Vector<String> &r_out, bool &r_final_newline, String &r_conflict, int &r_conflict_line) {
	return apply_hunks_internal(p_file, p_new_lines, p_new_final_newline, r_out, r_final_newline, r_conflict, r_conflict_line, true, nullptr);
}

static bool dictionary_hash(const Dictionary &p_hashes, const String &p_key, String &r_value) {
	if (p_key.is_empty() || !p_hashes.has(p_key)) {
		return false;
	}
	const Variant v = p_hashes[p_key];
	if (v.get_type() != Variant::STRING) {
		return false;
	}
	r_value = String(v);
	return true;
}

static bool find_base_hash(const Dictionary &p_hashes, const PatchFile &p_file, const String &p_logical, String &r_hash, bool &r_found) {
	r_found = false;
	const String keys[] = { p_file.target_path, p_logical, "res://" + p_file.target_path };
	for (int i = 0; i < 3; i++) {
		if (dictionary_hash(p_hashes, keys[i], r_hash)) {
			r_found = true;
			return true;
		}
	}
	return false;
}

static String preview_of(const String &p_patch) {
	String preview;
	int line_start = 0;
	int count = 0;
	const int length = p_patch.length();
	for (int i = 0; i <= length; i++) {
		if (i != length && p_patch[i] != '\n') {
			continue;
		}
		if (i == length && line_start == length) {
			break;
		}
		if (count >= 200) {
			preview += "\n...";
			return preview;
		}
		if (count > 0) {
			preview += "\n";
		}
		int line_end = i;
		if (line_end > line_start && p_patch[line_end - 1] == '\r') {
			line_end--;
		}
		preview += p_patch.substr(line_start, line_end - line_start);
		count++;
		line_start = i + 1;
	}
	return preview;
}

static Dictionary file_info(const PlannedFile &p_file) {
	Dictionary d;
	d["path"] = p_file.resolved.logical;
	d["action"] = p_file.action;
	d["added"] = p_file.patch.added;
	d["removed"] = p_file.patch.removed;
	d["hunks"] = p_file.patch.hunks.size();
	d["already_applied"] = p_file.already;
	return d;
}

static ToolResult conflict_result(const Array &p_conflicts, const Array &p_files) {
	Dictionary data;
	data["conflicts"] = p_conflicts;
	data["files"] = p_files;
	data["applied"] = false;
	data["already_applied"] = false;
	return ToolResult::failure("conflict", "patch does not match the current file content", data);
}

ToolResult tool_workspace_apply_patch(ToolContext &p_ctx) {
	if (p_ctx.is_cancelled()) {
		Dictionary data;
		data["reason"] = p_ctx.cancel != nullptr ? p_ctx.cancel->get_reason() : String("cancelled");
		return ToolResult::failure("cancelled", "patch was cancelled before it started", data);
	}
	const String patch_text = p_ctx.args["patch"];
	if (patch_text.length() > 8 * 1024 * 1024) {
		return ToolResult::failure("too_large", "patch exceeds the 8 MiB limit");
	}
	// The envelope option decides unless the caller wrote dry_run into the
	// arguments; passing true there can only make the call a preview, never a
	// write (an explicit false falls back to the tools.call option).
	const bool dry_run = p_ctx.dry_run || ArgsView(p_ctx.args).boolean("dry_run");
	Dictionary base_hashes;
	if (p_ctx.args.has("base_hashes")) {
		base_hashes = p_ctx.args["base_hashes"];
	}

	PatchParseResult parsed;
	if (!parse_unified_diff(patch_text, parsed)) {
		Dictionary data;
		if (!parsed.data_param.is_empty()) {
			data["path"] = parsed.data_param;
		}
		data["fix"] = "send a standard unified diff with exact context";
		return ToolResult::failure(parsed.code, parsed.message, data);
	}
	const Array parse_notes = parsed.notes;
	// Hunks that needed an offset or fuzz to land are reported so the caller can
	// tell an exact apply from a forgiving one.
	Array fuzzy_hunks;
	auto with_notes = [&](Dictionary p_data) -> ToolResult {
		Array warnings;
		for (int i = 0; i < parse_notes.size(); i++) {
			warnings.push_back(vformat("patch_normalized: %s", String(parse_notes[i])));
		}
		if (!parse_notes.is_empty()) {
			p_data["normalized"] = parse_notes;
		}
		for (int i = 0; i < fuzzy_hunks.size(); i++) {
			const Dictionary note = fuzzy_hunks[i];
			warnings.push_back(vformat("hunk %d applied at line %d (offset %d, fuzz %d)",
					int(note.get("hunk", 0)), int(note.get("line", 0)), int(note.get("offset", 0)), int(note.get("fuzz", 0))));
		}
		if (!fuzzy_hunks.is_empty()) {
			p_data["fuzz"] = fuzzy_hunks;
		}
		if (warnings.is_empty()) {
			return ToolResult::success(p_data);
		}
		return ToolResult::success(p_data, warnings);
	};

	Vector<PlannedFile> planned;
	HashSet<String> seen_targets;
	Array conflicts;
	Array files_result;
	auto add_base_hash_conflict = [&](const PlannedFile &p_file) -> bool {
		String expected;
		bool has_base = false;
		find_base_hash(base_hashes, p_file.patch, p_file.resolved.logical, expected, has_base);
		if (!has_base || expected.to_lower() == p_file.current_sha.to_lower()) {
			return false;
		}
		Dictionary conflict;
		conflict["path"] = p_file.resolved.logical;
		conflict["reason"] = "base hash does not match the current content";
		conflict["expected"] = expected;
		conflict["actual"] = p_file.current_sha;
		conflicts.push_back(conflict);
		return true;
	};

	for (int i = 0; i < parsed.files.size(); i++) {
		PlannedFile pf;
		pf.patch = parsed.files[i];
		pf.resolved = p_ctx.host->get_path_sandbox().resolve(pf.patch.target_path);
		if (!pf.resolved.ok) {
			Dictionary conflict;
			conflict["path"] = pf.patch.target_path;
			conflict["reason"] = pf.resolved.error_message;
			conflicts.push_back(conflict);
			continue;
		}
		// Each target crosses the same mode fence as workspace.write; one
		// denied file rejects that file rather than the whole patch.
		{
			const SandboxPolicy fence = sandbox_policy_from_settings();
			const String denial = sandbox_path_denial(fence, pf.resolved.absolute, true);
			if (!denial.is_empty()) {
				Dictionary conflict;
				conflict["path"] = pf.resolved.logical;
				conflict["reason"] = denial;
				conflicts.push_back(conflict);
				continue;
			}
		}
		if (seen_targets.has(pf.resolved.logical)) {
			Dictionary data;
			data["path"] = pf.resolved.logical;
			data["fix"] = "combine multiple hunks for the same file into one file section";
			return ToolResult::failure("invalid_patch", "the same target appears in more than one file section", data);
		}
		seen_targets.insert(pf.resolved.logical);

		pf.exists = FileAccess::exists(pf.resolved.absolute);
		TextFile current_file;
		String staged_text;
		bool staged_exists = false;
		bool staged_bom = false;
		const bool has_staged = p_ctx.host->get_staged_text(p_ctx.session_id, pf.resolved.logical, staged_text, staged_exists, &staged_bom);
		if (has_staged) {
			// The model must see its own prior staged edit, not the stale disk
			// copy that the user has not applied yet.
			pf.exists = staged_exists;
			pf.current = staged_exists ? staged_text : String();
			pf.bom = staged_bom;
			pf.current_sha = workspace_util::sha256_hex(workspace_util::text_to_bytes(pf.current, pf.bom));
		} else {
			String editor_text;
			bool editor_unsaved = false;
			if (read_open_script_text(pf.resolved.logical, editor_text, editor_unsaved)) {
				// Open script editor is the live document: patch its buffer text,
				// including user edits that are not on disk yet.
				pf.exists = true;
				pf.current = editor_text;
				pf.bom = false;
				pf.current_sha = workspace_util::sha256_hex(workspace_util::text_to_bytes(pf.current, pf.bom));
			} else if (pf.exists) {
				String code;
				String message;
				if (!read_text_file(pf.resolved.absolute, 4 * 1024 * 1024, current_file, code, message)) {
					Dictionary conflict;
					conflict["path"] = pf.resolved.logical;
					conflict["reason"] = message;
					conflicts.push_back(conflict);
					continue;
				}
				pf.current = current_file.text;
				pf.bom = current_file.bom;
				pf.current_sha = workspace_util::sha256_hex(current_file.bytes);
			}
		}

		if (pf.patch.delete_all) {
			// "*** Delete File:" names the target without quoting its content.
			pf.action = "delete";
			if (!pf.exists || pf.current.is_empty()) {
				pf.already = true;
				planned.push_back(pf);
				continue;
			}
			pf.new_text = String();
			if (add_base_hash_conflict(pf)) {
				continue;
			}
			pf.changed = true;
			planned.push_back(pf);
			continue;
		}

		if (pf.patch.create && pf.exists) {
			// A create against an existing file can only be a no-op if the exact
			// generated content is already on disk. Creation is pure addition, so
			// the parser already materialized the target text in one pass.
			if (pf.patch.has_created_text) {
				pf.new_text = pf.patch.created_text;
			} else {
				Vector<String> old_lines;
				bool old_newline = false;
				split_text_lines(String(), old_lines, old_newline);
				Vector<String> new_lines;
				bool new_newline = false;
				String conflict;
				int line = 0;
				if (!apply_hunks(pf.patch, old_lines, old_newline, new_lines, new_newline, conflict, line)) {
					Dictionary c;
					c["path"] = pf.resolved.logical;
					c["reason"] = conflict;
					c["line"] = line;
					conflicts.push_back(c);
					continue;
				}
				pf.new_text = join_lines(new_lines, new_newline);
			}
			if (pf.current == pf.new_text) {
				pf.already = true;
				pf.action = "create";
				planned.push_back(pf);
				continue;
			}
			Dictionary c;
			c["path"] = pf.resolved.logical;
			c["reason"] = "file already exists with different content";
			conflicts.push_back(c);
			continue;
		}
		if (!pf.patch.create && !pf.exists) {
			if (pf.patch.remove) {
				pf.already = true;
				pf.action = "delete";
				planned.push_back(pf);
				continue;
			}
			Dictionary c;
			c["path"] = pf.resolved.logical;
			c["reason"] = "file does not exist";
			conflicts.push_back(c);
			continue;
		}

		if (pf.patch.create && pf.patch.has_created_text) {
			// Pure-addition file: the parser already built the exact target text.
			pf.new_text = pf.patch.created_text;
		} else {
			Vector<String> old_lines;
			bool old_newline = false;
			split_text_lines(pf.current, old_lines, old_newline);
			Vector<String> new_lines;
			bool new_newline = false;
			String conflict;
			int conflict_line = 0;
			if (!apply_hunks(pf.patch, old_lines, old_newline, new_lines, new_newline, conflict, conflict_line, &fuzzy_hunks)) {
				// The forward hunk failed. The patch may already have been applied:
				// reverse it against the current content to recover the old baseline,
				// then verify that applying it forward reproduces the current bytes.
				Vector<String> reverse_old_lines;
				bool reverse_old_newline = false;
				String reverse_conflict;
				int reverse_line = 0;
				Vector<String> verify_lines;
				bool verify_newline = false;
				if (apply_hunks_reverse(pf.patch, old_lines, old_newline, reverse_old_lines, reverse_old_newline, reverse_conflict, reverse_line) &&
						apply_hunks(pf.patch, reverse_old_lines, reverse_old_newline, verify_lines, verify_newline, reverse_conflict, reverse_line) &&
						join_lines(verify_lines, verify_newline) == pf.current) {
					pf.new_text = pf.current;
					pf.already = true;
					pf.action = pf.patch.remove ? "delete" : "update";
					planned.push_back(pf);
					continue;
				}
				Dictionary c;
				c["path"] = pf.resolved.logical;
				c["reason"] = conflict;
				c["line"] = conflict_line;
				conflicts.push_back(c);
				continue;
			}
			pf.new_text = join_lines(new_lines, new_newline);
		}

		if (pf.current == pf.new_text) {
			pf.already = true;
			pf.action = pf.patch.remove ? "delete" : (pf.patch.create ? "create" : "update");
			planned.push_back(pf);
			continue;
		}
		if (pf.patch.remove) {
			if (pf.current.is_empty()) {
				pf.already = true;
				pf.action = "delete";
				planned.push_back(pf);
				continue;
			}
			pf.changed = true;
			pf.action = "delete";
		} else if (pf.patch.create) {
			pf.changed = true;
			pf.action = "create";
		} else {
			pf.changed = true;
			pf.action = "update";
		}

		if (add_base_hash_conflict(pf)) {
			continue;
		}
		planned.push_back(pf);
	}

	if (p_ctx.is_cancelled()) {
		Dictionary data;
		data["reason"] = p_ctx.cancel != nullptr ? p_ctx.cancel->get_reason() : String("cancelled");
		data["applied"] = false;
		return ToolResult::failure("cancelled", "patch was cancelled before commit", data);
	}
	if (!conflicts.is_empty()) {
		for (int i = 0; i < planned.size(); i++) {
			files_result.push_back(file_info(planned[i]));
		}
		return conflict_result(conflicts, files_result);
	}

	bool any_changed = false;
	bool all_already = true;
	for (int i = 0; i < planned.size(); i++) {
		files_result.push_back(file_info(planned[i]));
		if (planned[i].changed) {
			any_changed = true;
			all_already = false;
		}
	}

	Dictionary data;
	data["files"] = files_result;
	data["conflicts"] = Array();
	data["preview"] = preview_of(patch_text);
	data["applied"] = false;
	data["already_applied"] = all_already && !any_changed;
	data["checkpoint_id"] = "";
	// Structural resources are all-or-nothing: a patch that leaves a scene
	// unparsable is rejected here, before any file is touched.
	for (int i = 0; i < planned.size(); i++) {
		if (!planned[i].changed || planned[i].action == "delete") {
			continue;
		}
		String validation_error;
		if (!workspace_util::validate_structured_resource(planned[i].resolved.logical, planned[i].new_text, validation_error)) {
			data["path"] = planned[i].resolved.logical;
			data["reason"] = validation_error;
			data["fix"] = "fix the resource syntax in the patch and retry; nothing was written";
			return ToolResult::failure("invalid_resource", validation_error, data);
		}
	}
	if (dry_run || !any_changed) {
		return with_notes(data);
	}

	// Revalidate every baseline immediately before writing. The planning read is
	// not a lock; a user or another tool may have touched the file in between.
	for (int i = 0; i < planned.size(); i++) {
		if (!planned[i].changed) {
			continue;
		}
		if (p_ctx.host->has_staged_file(p_ctx.session_id, planned[i].resolved.logical)) {
			// The overlay is authoritative while the change is still pending;
			// the disk file is expected to differ from the planned baseline.
			continue;
		}
		if (planned[i].exists) {
			String editor_now;
			bool editor_unsaved = false;
			if (read_open_script_text(planned[i].resolved.logical, editor_now, editor_unsaved)) {
				if (workspace_util::sha256_hex(workspace_util::text_to_bytes(editor_now, false)).to_lower() != planned[i].current_sha.to_lower()) {
					Dictionary c;
					c["path"] = planned[i].resolved.logical;
					c["reason"] = "file changed while the patch was being planned";
					conflicts.push_back(c);
				}
				continue;
			}
			TextFile now;
			String code;
			String message;
			if (!read_text_file(planned[i].resolved.absolute, 4 * 1024 * 1024, now, code, message)) {
				Dictionary c;
				c["path"] = planned[i].resolved.logical;
				c["reason"] = message;
				conflicts.push_back(c);
				continue;
			}
			if (workspace_util::sha256_hex(now.bytes).to_lower() != planned[i].current_sha.to_lower()) {
				Dictionary c;
				c["path"] = planned[i].resolved.logical;
				c["reason"] = "file changed while the patch was being planned";
				conflicts.push_back(c);
			}
		} else if (FileAccess::exists(planned[i].resolved.absolute)) {
			Dictionary c;
			c["path"] = planned[i].resolved.logical;
			c["reason"] = "a file appeared at the target path";
			conflicts.push_back(c);
		}
	}
	if (!conflicts.is_empty()) {
		data["files"] = files_result;
		data["conflicts"] = conflicts;
		return conflict_result(conflicts, files_result);
	}

	if (p_ctx.is_cancelled()) {
		Dictionary data;
		data["reason"] = p_ctx.cancel != nullptr ? p_ctx.cancel->get_reason() : String("cancelled");
		data["applied"] = false;
		return ToolResult::failure("cancelled", "patch was cancelled before atomic replace", data);
	}

	bool all_changed_scripts = !p_ctx.chat_id.is_empty();
	if (all_changed_scripts) {
		for (int i = 0; i < planned.size(); i++) {
			if (planned[i].changed && (planned[i].action == "delete" || !is_script_text_path(planned[i].resolved.logical))) {
				all_changed_scripts = false;
				break;
			}
		}
	}
	if (p_ctx.stage_writes && !dry_run && !all_changed_scripts) {
		// Mixed chat patch: scripts go straight through the ScriptEditor while
		// other files stay in the review overlay.
		if (!p_ctx.chat_id.is_empty()) {
			Array staged_files;
			Array direct_files;
			Vector<String> direct_script_targets;
			for (int i = 0; i < planned.size(); i++) {
				PlannedFile &pf = planned.write[i];
				if (!pf.changed || (pf.action != "delete" && is_script_text_path(pf.resolved.logical))) {
					continue;
				}
				String error;
				const bool after_exists = pf.action != "delete";
				if (!p_ctx.host->stage_text_file(p_ctx.session_id, pf.resolved.logical, pf.resolved.absolute, pf.current, pf.exists, pf.bom, pf.new_text, after_exists, pf.bom, error)) {
					return ToolResult::failure("stage_failed", error);
				}
				staged_files.push_back(pf.resolved.logical);
			}
			for (int i = 0; i < planned.size(); i++) {
				PlannedFile &pf = planned.write[i];
				if (!pf.changed || pf.action == "delete" || !is_script_text_path(pf.resolved.logical)) {
					continue;
				}
				bool via_editor = false;
				String write_code;
				String write_message;
				if (!write_script_text_file(pf.resolved.logical, pf.resolved.absolute, pf.new_text,
							pf.bom, via_editor, write_code, write_message)) {
					Dictionary fail;
					fail["path"] = pf.resolved.logical;
					fail["reason"] = write_message;
					return ToolResult::failure(write_code.is_empty() ? "write_failed" : write_code, write_message, fail);
				}
				if (!via_editor) {
					direct_script_targets.push_back(pf.resolved.logical);
				}
				direct_files.push_back(pf.resolved.logical);
				p_ctx.host->get_git_service().record_change(pf.resolved.logical);
			}
			if (!direct_files.is_empty()) {
				Vector<String> direct_paths;
				for (int i = 0; i < direct_files.size(); i++) {
					direct_paths.push_back(String(direct_files[i]));
				}
				workspace_util::refresh_engine_files(direct_paths);
			}
			for (int i = 0; i < direct_script_targets.size(); i++) {
				if (ensure_open_script_text(direct_script_targets[i])) {
					flash_open_script_text(direct_script_targets[i]);
				}
			}
			data["applied"] = false;
			data["staged"] = !staged_files.is_empty();
			data["staged_files"] = staged_files;
			data["direct_files"] = direct_files;
			data["txn"] = "";
			return with_notes(data);
		}
		// G222: an LLM patch is a proposal. Keep it in the session overlay and
		// leave the project files untouched until the user applies the review.
		Array staged_files;
		for (int i = 0; i < planned.size(); i++) {
			PlannedFile &pf = planned.write[i];
			if (!pf.changed) {
				continue;
			}
			String error;
			const bool after_exists = pf.action != "delete";
			if (!p_ctx.host->stage_text_file(p_ctx.session_id, pf.resolved.logical, pf.resolved.absolute, pf.current, pf.exists, pf.bom, pf.new_text, after_exists, pf.bom, error)) {
				return ToolResult::failure("stage_failed", error);
			}
			staged_files.push_back(pf.resolved.logical);
		}
		data["applied"] = false;
		data["staged"] = true;
		data["staged_files"] = staged_files;
		data["txn"] = "";
		return with_notes(data);
	}

	const String txn = workspace_util::txn_id();
	const String backup_dir = workspace_util::backup_dir_for(txn);
	Vector<String> temps;
	Vector<String> backups;
	Vector<String> applied_paths;
	Vector<String> applied_logicals;
	Vector<bool> applied_was_existing;
	Vector<bool> applied_boms;
	Vector<bool> applied_in_editor;
	bool failed = false;
	String code;
	String failure_message;

	for (int i = 0; i < planned.size() && !failed; i++) {
		PlannedFile &pf = planned.write[i];
		if (!pf.changed) {
			continue;
		}
		if (pf.exists) {
			const String logical = pf.resolved.logical;
			String relative = logical.begins_with("res://") ? logical.substr(6) : logical.replace("://", "/");
			const String backup_file = backup_dir.path_join(relative);
			if (!workspace_util::make_dir_recursive(backup_file.get_base_dir(), code, failure_message) ||
					!workspace_util::write_file_bytes(backup_file, workspace_util::text_to_bytes(pf.current, pf.bom), code, failure_message)) {
				failed = true;
				failure_message = "cannot create transaction backup: " + failure_message;
				break;
			}
			backups.push_back(backup_file);
		} else {
			backups.push_back(String());
		}

		if (pf.action == "delete") {
			temps.push_back(String());
			continue;
		}
		const String temp = pf.resolved.absolute + ".agent-" + txn + ".tmp";
		if (!workspace_util::write_file_bytes(temp, workspace_util::text_to_bytes(pf.new_text, pf.bom), code, failure_message)) {
			failed = true;
			failure_message = "cannot write temporary file: " + failure_message;
			break;
		}
		temps.push_back(temp);
	}

	if (failed) {
		for (int i = 0; i < temps.size(); i++) {
			if (!temps[i].is_empty()) {
				String ignored_code;
				String ignored_message;
				workspace_util::remove_file(temps[i], ignored_code, ignored_message);
			}
		}
		return ToolResult::failure("write_failed", failure_message);
	}

	int changed_index = 0;
	for (int i = 0; i < planned.size() && !failed; i++) {
		PlannedFile &pf = planned.write[i];
		if (!pf.changed) {
			continue;
		}
		const String target = pf.resolved.absolute;
		const String logical = pf.resolved.logical;
		const int temp_index = changed_index++;
		Error err = OK;
		bool handled_without_rename = false;
		bool target_in_editor = false;
		if (pf.action != "delete" && pf.exists && is_script_text_path(logical)) {
			// Existing scripts go through the ScriptEditor so the agent's change is
			// visible and no external-modification modal fires.
			bool via_editor = false;
			String write_code;
			String write_message;
			if (!write_script_text_file(logical, target, pf.new_text, pf.bom, via_editor, write_code, write_message)) {
				err = FAILED;
				failure_message = write_message;
			} else {
				handled_without_rename = true;
				target_in_editor = via_editor;
				if (!temps[temp_index].is_empty()) {
					String ignored_code;
					String ignored_message;
					workspace_util::remove_file(temps[temp_index], ignored_code, ignored_message);
					temps.write[temp_index] = String();
				}
			}
		}
		if (err == OK && !handled_without_rename) {
			if (pf.action == "delete") {
				Ref<DirAccess> da = DirAccess::create(DirAccess::ACCESS_FILESYSTEM);
				err = da.is_valid() ? da->remove(target) : FAILED;
			} else {
				String replace_code;
				String replace_message;
				if (!workspace_util::replace_file_atomic(temps[temp_index], target, replace_code, replace_message)) {
					err = FAILED;
					failure_message = replace_message;
				} else {
					temps.write[temp_index] = String();
				}
			}
		}
		if (err != OK) {
			failed = true;
			failure_message = failure_message.is_empty()
					? vformat("replace failed for %s (error %d)", logical, int(err))
					: failure_message;
			break;
		}
		applied_paths.push_back(target);
		applied_logicals.push_back(logical);
		applied_was_existing.push_back(pf.exists);
		applied_boms.push_back(pf.bom);
		applied_in_editor.push_back(target_in_editor);
	}

	if (failed) {
		// Roll back in reverse order. Existing files have a backup; newly created
		// files are deleted. Never report a partial batch as applied.
		for (int i = applied_paths.size() - 1; i >= 0; i--) {
			String ignored_code;
			String ignored_message;
			bool restored = false;
			if (applied_was_existing[i]) {
				if (i < applied_logicals.size() && i < backups.size() && !backups[i].is_empty() &&
						is_script_text_path(applied_logicals[i])) {
					const String backup_text = FileAccess::get_file_as_string(backups[i]);
					String restore_code;
					String restore_message;
					bool via_editor = false;
					restored = write_script_text_file(applied_logicals[i], applied_paths[i],
							backup_text, i < applied_boms.size() && applied_boms[i], via_editor,
							restore_code, restore_message);
				}
				if (!restored) {
					workspace_util::restore_backup(backups[i], applied_paths[i], ignored_code, ignored_message);
				}
			} else {
				workspace_util::remove_file(applied_paths[i], ignored_code, ignored_message);
			}
		}
		for (int i = 0; i < temps.size(); i++) {
			if (!temps[i].is_empty()) {
				String ignored_code;
				String ignored_message;
				workspace_util::remove_file(temps[i], ignored_code, ignored_message);
			}
		}
		Dictionary rd;
		rd["txn"] = txn;
		rd["rolled_back"] = !applied_paths.is_empty();
		return ToolResult::failure("write_failed", failure_message, rd);
	}

	data["applied"] = true;
	data["already_applied"] = false;
	data["txn"] = txn;
	int editor_index = 0;
	for (int i = 0; i < planned.size(); i++) {
		if (!planned[i].changed) {
			continue;
		}
		p_ctx.host->get_git_service().record_change(planned[i].resolved.logical);
		const bool opened_in_editor = editor_index < applied_in_editor.size() && applied_in_editor[editor_index];
		editor_index++;
		if (!opened_in_editor && planned[i].action != "delete" &&
				is_script_text_path(planned[i].resolved.logical)) {
			// Newly created scripts only exist after the disk write; open them now
			// so the user sees the agent's code in the ScriptEditor.
			if (ensure_open_script_text(planned[i].resolved.logical)) {
				flash_open_script_text(planned[i].resolved.logical);
			}
		}
	}
	return with_notes(data);
}

} // namespace agent
