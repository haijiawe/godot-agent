#include "workspace/patch.h"

#include "core/string/print_string.h"
#include "core/variant/variant.h"

namespace agent {

static bool parse_number(const String &p_text, int &r_pos, int &r_value) {
	int pos = r_pos;
	while (pos < p_text.length() && p_text[pos] == ' ') {
		pos++;
	}
	const int start = pos;
	int64_t value = 0;
	while (pos < p_text.length() && p_text[pos] >= '0' && p_text[pos] <= '9') {
		value = value * 10 + (p_text[pos] - '0');
		if (value > 2147483647) {
			return false;
		}
		pos++;
	}
	if (pos == start) {
		return false;
	}
	r_value = int(value);
	r_pos = pos;
	return true;
}

static String strip_diff_path(String p_path) {
	p_path = p_path.strip_edges();
	const int tab = p_path.find("\t");
	if (tab >= 0) {
		p_path = p_path.substr(0, tab);
	}
	if (p_path == "/dev/null") {
		return String();
	}
	if (p_path.begins_with("a/") || p_path.begins_with("b/")) {
		p_path = p_path.substr(2);
	}
	while (p_path.begins_with("./")) {
		p_path = p_path.substr(2);
	}
	return p_path;
}

static bool parse_hunk_header(const String &p_line, PatchHunk &r_hunk) {
	if (!p_line.begins_with("@@ -")) {
		return false;
	}
	int pos = 4;
	if (!parse_number(p_line, pos, r_hunk.old_start)) {
		return false;
	}
	r_hunk.old_count = 1;
	if (pos < p_line.length() && p_line[pos] == ',') {
		pos++;
		if (!parse_number(p_line, pos, r_hunk.old_count)) {
			return false;
		}
	}
	if (pos >= p_line.length() || p_line[pos] != ' ') {
		return false;
	}
	pos++;
	if (pos >= p_line.length() || p_line[pos] != '+') {
		return false;
	}
	pos++;
	if (!parse_number(p_line, pos, r_hunk.new_start)) {
		return false;
	}
	r_hunk.new_count = 1;
	if (pos < p_line.length() && p_line[pos] == ',') {
		pos++;
		if (!parse_number(p_line, pos, r_hunk.new_count)) {
			return false;
		}
	}
	return pos <= p_line.length();
}

struct LineSpan {
	int start = 0;
	int end = 0;
};

struct CreateSpanLine {
	char kind = ' ';
	LineSpan span;
};

// Split without allocating one String per line. The patch body can be 20k
// lines; headers are materialized on demand and pure additions are copied
// straight out of the original text.
static void build_line_spans(const String &p_text, Vector<LineSpan> &r_spans) {
	r_spans.clear();
	int start = 0;
	for (int i = 0; i < p_text.length(); i++) {
		if (p_text[i] == '\n') {
			int end = i;
			if (end > start && p_text[end - 1] == '\r') {
				end--;
			}
			LineSpan span;
			span.start = start;
			span.end = end;
			r_spans.push_back(span);
			start = i + 1;
		}
	}
	if (start < p_text.length()) {
		int end = p_text.length();
		if (end > start && p_text[end - 1] == '\r') {
			end--;
		}
		LineSpan span;
		span.start = start;
		span.end = end;
		r_spans.push_back(span);
	}
}

static bool span_is_empty(const LineSpan &p_span) {
	return p_span.start == p_span.end;
}

static bool span_starts_with(const String &p_text, const LineSpan &p_span, const char *p_prefix) {
	int len = 0;
	while (p_prefix[len] != 0) {
		len++;
	}
	if (p_span.end - p_span.start < len) {
		return false;
	}
	for (int i = 0; i < len; i++) {
		if (p_text[p_span.start + i] != (char32_t)p_prefix[i]) {
			return false;
		}
	}
	return true;
}

static String span_substr(const String &p_text, const LineSpan &p_span, int p_from) {
	const int len = p_span.end - p_span.start;
	if (p_from >= len) {
		return String();
	}
	return p_text.substr(p_span.start + p_from, len - p_from);
}

// A create patch has old_count 0 in every hunk, so all body lines must be
// additions. Build the final text in one allocation instead of one PatchLine
// (and one String) per added line.
static String build_created_text(const String &p_patch, const Vector<LineSpan> &p_spans) {
	int64_t total = 0;
	for (int i = 0; i < p_spans.size(); i++) {
		const int len = p_spans[i].end - p_spans[i].start;
		total += len > 0 ? len - 1 : 0; // drop the '+' marker
	}
	if (!p_spans.is_empty()) {
		total += p_spans.size(); // n-1 separators plus the trailing newline
	}
	if (total == 0) {
		return String();
	}
	String out;
	out.resize_uninitialized(total + 1);
	char32_t *dst = out.ptrw();
	int64_t pos = 0;
	for (int i = 0; i < p_spans.size(); i++) {
		const int from = span_is_empty(p_spans[i]) ? p_spans[i].start : p_spans[i].start + 1;
		for (int c = from; c < p_spans[i].end; c++) {
			dst[pos++] = p_patch[c];
		}
		dst[pos++] = '\n';
	}
	dst[pos] = 0;
	return out;
}

// OpenAI-style "*** Begin Patch" blocks: file sections are named by markers and
// hunks routinely omit line numbers. G291's real model wrote exactly this and
// every one of its five patches died as invalid_patch. Convert into the same
// PatchFile model; hunks without numbers become fuzzy and are anchored at apply
// time.
static bool parse_apply_patch_format(const String &p_patch, const Vector<LineSpan> &p_lines, PatchParseResult &r_result) {
	int i = 0;
	while (i < p_lines.size()) {
		const LineSpan line = p_lines[i];
		const String text = span_is_empty(line) ? String() : span_substr(p_patch, line, 0);
		if (text.strip_edges().is_empty() || text.begins_with("*** Begin Patch")) {
			i++;
			continue;
		}
		if (text.begins_with("*** Move to:")) {
			r_result.code = "invalid_patch";
			r_result.message = "renames are not supported";
			r_result.data_param = text.substr(13).strip_edges();
			return false;
		}
		const bool is_update = text.begins_with("*** Update File:");
		const bool is_add = text.begins_with("*** Add File:");
		const bool is_delete = text.begins_with("*** Delete File:");
		if (!is_update && !is_add && !is_delete) {
			if (text == "*** End Patch") {
				i++;
				continue;
			}
			r_result.code = "invalid_patch";
			r_result.message = vformat("unexpected line in apply-patch format at line %d", i + 1);
			return false;
		}

		PatchFile file;
		const String path = text.substr(text.find(":") + 1).strip_edges();
		if (path.is_empty()) {
			r_result.code = "invalid_patch";
			r_result.message = vformat("file marker at line %d has no path", i + 1);
			return false;
		}
		file.target_path = path;
		file.create = is_add;
		file.remove = is_delete;
		file.old_path = is_delete ? path : (is_add ? String() : path);
		file.new_path = is_add ? path : (is_delete ? String() : path);
		i++;

		if (is_delete) {
			file.delete_all = true;
			r_result.notes.push_back(vformat("delete_all %s", file.target_path));
			r_result.files.push_back(file);
			continue;
		}

		if (is_add) {
			Vector<String> added;
			while (i < p_lines.size()) {
				const String body = span_is_empty(p_lines[i]) ? String() : span_substr(p_patch, p_lines[i], 0);
				if (body.begins_with("*** ")) {
					break;
				}
				added.push_back(body.begins_with("+") ? body.substr(1) : body);
				i++;
			}
			file.created_text = join_lines(added, true);
			file.has_created_text = true;
			PatchHunk hunk;
			hunk.old_start = 0;
			hunk.old_count = 0;
			hunk.new_start = 1;
			hunk.new_count = added.size();
			for (int l = 0; l < added.size(); l++) {
				PatchLine pl;
				pl.kind = '+';
				pl.text = added[l];
				hunk.lines.push_back(pl);
			}
			file.added = added.size();
			file.hunks.push_back(hunk);
			r_result.notes.push_back(vformat("add_file %s", file.target_path));
			r_result.files.push_back(file);
			continue;
		}

		while (i < p_lines.size()) {
			const String header = span_is_empty(p_lines[i]) ? String() : span_substr(p_patch, p_lines[i], 0);
			if (header.begins_with("*** ")) {
				break;
			}
			if (!header.begins_with("@@")) {
				if (header.strip_edges().is_empty()) {
					i++;
					continue;
				}
				r_result.code = "invalid_patch";
				r_result.message = vformat("expected a hunk header (@@) at line %d", i + 1);
				r_result.data_param = file.target_path;
				return false;
			}
			PatchHunk hunk;
			if (header.begins_with("@@ -")) {
				if (!parse_hunk_header(header, hunk)) {
					r_result.code = "invalid_patch";
					r_result.message = vformat("malformed hunk header at line %d", i + 1);
					r_result.data_param = file.target_path;
					return false;
				}
			} else {
				hunk.fuzzy = true;
				r_result.notes.push_back("hunk without line numbers anchored by context");
			}
			i++;
			int old_seen = 0;
			int new_seen = 0;
			while (i < p_lines.size()) {
				const LineSpan bl = p_lines[i];
				const String body = span_is_empty(bl) ? String() : span_substr(p_patch, bl, 0);
				if (body.begins_with("@@") || body.begins_with("*** ")) {
					break;
				}
				if (body.begins_with("\\ No newline at end of file")) {
					i++;
					continue;
				}
				const char kind = body.is_empty() ? ' ' : body[0];
				if (kind == ' ') {
					old_seen++;
					new_seen++;
				} else if (kind == '-') {
					old_seen++;
					file.removed++;
				} else if (kind == '+') {
					new_seen++;
					file.added++;
				} else {
					r_result.code = "invalid_patch";
					r_result.message = vformat("invalid hunk line at line %d: prefix must be ' ', '+' or '-'", i + 1);
					r_result.data_param = file.target_path;
					return false;
				}
				PatchLine pl;
				pl.kind = kind;
				pl.text = body.is_empty() ? String() : body.substr(1);
				hunk.lines.push_back(pl);
				i++;
			}
			if (hunk.lines.is_empty()) {
				r_result.code = "invalid_patch";
				r_result.message = vformat("empty hunk at line %d", i + 1);
				r_result.data_param = file.target_path;
				return false;
			}
			if (hunk.fuzzy) {
				hunk.old_count = old_seen;
				hunk.new_count = new_seen;
			} else if (hunk.old_count != old_seen || hunk.new_count != new_seen) {
				r_result.notes.push_back(vformat("hunk counts corrected (%d,%d -> %d,%d)",
						hunk.old_count, hunk.new_count, old_seen, new_seen));
				hunk.old_count = old_seen;
				hunk.new_count = new_seen;
			}
			file.hunks.push_back(hunk);
		}
		if (file.hunks.is_empty()) {
			r_result.code = "invalid_patch";
			r_result.message = "file patch contains no hunks";
			r_result.data_param = file.target_path;
			return false;
		}
		r_result.files.push_back(file);
	}
	if (r_result.files.is_empty()) {
		r_result.code = "invalid_patch";
		r_result.message = "patch contains no file changes";
		return false;
	}
	r_result.ok = true;
	r_result.code = "ok";
	return true;
}

bool parse_unified_diff(const String &p_patch, PatchParseResult &r_result) {
	r_result = PatchParseResult();
	Vector<LineSpan> lines;
	build_line_spans(p_patch, lines);
	if (lines.is_empty()) {
		r_result.code = "invalid_patch";
		r_result.message = "patch is empty";
		return false;
	}

	int i = 0;
	// A model that has been trained on apply_patch tooling writes "*** Update
	// File:" sections instead of unified headers. Route those to the tolerant
	// parser before demanding a "--- " header.
	for (int probe = 0; probe < lines.size(); probe++) {
		if (span_starts_with(p_patch, lines[probe], "*** Update File:") ||
				span_starts_with(p_patch, lines[probe], "*** Add File:") ||
				span_starts_with(p_patch, lines[probe], "*** Delete File:")) {
			return parse_apply_patch_format(p_patch, lines, r_result);
		}
	}
	while (i < lines.size()) {
		const LineSpan line = lines[i];
		if (span_is_empty(line) || span_starts_with(p_patch, line, "diff --git ") ||
				span_starts_with(p_patch, line, "index ") ||
				span_starts_with(p_patch, line, "new file mode ") ||
				span_starts_with(p_patch, line, "deleted file mode ") ||
				span_starts_with(p_patch, line, "similarity index ") ||
				span_starts_with(p_patch, line, "rename from ") ||
				span_starts_with(p_patch, line, "rename to ") ||
				span_starts_with(p_patch, line, "GIT binary patch")) {
			i++;
			continue;
		}
		if (!span_starts_with(p_patch, line, "--- ")) {
			r_result.code = "invalid_patch";
			r_result.message = vformat("expected a file header at line %d", i + 1);
			return false;
		}
		if (i + 1 >= lines.size() || !span_starts_with(p_patch, lines[i + 1], "+++ ")) {
			r_result.code = "invalid_patch";
			r_result.message = vformat("missing +++ header at line %d", i + 2);
			return false;
		}

		PatchFile file;
		file.old_path = strip_diff_path(span_substr(p_patch, line, 4));
		file.new_path = strip_diff_path(span_substr(p_patch, lines[i + 1], 4));
		if (file.old_path.is_empty() && file.new_path.is_empty()) {
			r_result.code = "invalid_patch";
			r_result.message = "both sides of a file patch are /dev/null";
			return false;
		}
		file.create = file.old_path.is_empty();
		file.remove = file.new_path.is_empty();
		if (file.create && file.remove) {
			r_result.code = "invalid_patch";
			r_result.message = "file cannot be created and deleted in the same patch";
			return false;
		}
		file.target_path = file.remove ? file.old_path : file.new_path;
		if (!file.create && !file.remove && file.old_path != file.new_path) {
			r_result.code = "invalid_patch";
			r_result.message = "renames are not supported in G0";
			r_result.data_param = file.new_path;
			return false;
		}

		Vector<Vector<CreateSpanLine>> created_hunks;
		i += 2;
		while (i < lines.size()) {
			const LineSpan hline = lines[i];
			if (span_starts_with(p_patch, hline, "--- ") || span_starts_with(p_patch, hline, "diff --git ")) {
				break;
			}
			if (!span_starts_with(p_patch, hline, "@@")) {
				if (span_is_empty(hline) || span_starts_with(p_patch, hline, "index ") ||
						span_starts_with(p_patch, hline, "new file mode ") ||
						span_starts_with(p_patch, hline, "deleted file mode ") ||
						span_starts_with(p_patch, hline, "similarity index ") ||
						span_starts_with(p_patch, hline, "rename from ") ||
						span_starts_with(p_patch, hline, "rename to ") ||
						span_starts_with(p_patch, hline, "*** ")) {
					i++;
					continue;
				}
				r_result.code = "invalid_patch";
				r_result.message = vformat("expected hunk header at patch line %d", i + 1);
				r_result.data_param = file.target_path;
				return false;
			}
			PatchHunk hunk;
			const String hunk_header = span_substr(p_patch, hline, 0);
			if (hunk_header.begins_with("@@ -")) {
				if (!parse_hunk_header(hunk_header, hunk)) {
					r_result.code = "invalid_patch";
					r_result.message = vformat("malformed hunk header at patch line %d", i + 1);
					r_result.data_param = file.target_path;
					return false;
				}
			} else {
				// "@@" or "@@ func foo()": no numbers. Locate by context at apply.
				hunk.fuzzy = true;
				r_result.notes.push_back("hunk without line numbers anchored by context");
			}
			i++;
			int old_seen = 0;
			int new_seen = 0;
			Vector<CreateSpanLine> hunk_spans;
			while (i < lines.size()) {
				const LineSpan body = lines[i];
				// A deleted line whose text starts with "-- " renders as "--- ",
				// so only treat it as a file header when "+++ " follows.
				const bool file_header = span_starts_with(p_patch, body, "diff --git ") ||
						(span_starts_with(p_patch, body, "--- ") && i + 1 < lines.size() &&
								span_starts_with(p_patch, lines[i + 1], "+++ "));
				if (span_starts_with(p_patch, body, "@@") || span_starts_with(p_patch, body, "*** ") || file_header) {
					break;
				}
				if (span_starts_with(p_patch, body, "\\ No newline at end of file")) {
					i++;
					continue;
				}
				char kind = ' ';
				if (!span_is_empty(body)) {
					kind = p_patch[body.start];
				}
				if (kind == ' ') {
					old_seen++;
					new_seen++;
				} else if (kind == '-') {
					old_seen++;
					file.removed++;
				} else if (kind == '+') {
					new_seen++;
					file.added++;
				} else if (kind == '\\') {
					i++;
					continue;
				} else if (span_starts_with(p_patch, body, "index ")) {
					i++;
					continue;
				} else {
					r_result.code = "invalid_patch";
					r_result.message = vformat("invalid hunk line at patch line %d: prefix must be ' ', '+' or '-'", i + 1);
					r_result.data_param = file.target_path;
					return false;
				}
				if (file.create) {
					CreateSpanLine sl;
					sl.kind = kind;
					sl.span = body;
					hunk_spans.push_back(sl);
				} else {
					PatchLine pl;
					pl.kind = kind;
					pl.text = span_is_empty(body) ? String() : span_substr(p_patch, body, 1);
					hunk.lines.push_back(pl);
				}
				i++;
			}
			if (old_seen != hunk.old_count || new_seen != hunk.new_count) {
				if (hunk.fuzzy) {
					hunk.old_count = old_seen;
					hunk.new_count = new_seen;
				} else if (old_seen > 0 || new_seen > 0) {
					// The model miscounted its own hunk. The body is what it
					// actually meant; keep the declared start and trust lines.
					r_result.notes.push_back(vformat("hunk counts corrected (%d,%d -> %d,%d)",
							hunk.old_count, hunk.new_count, old_seen, new_seen));
					hunk.old_count = old_seen;
					hunk.new_count = new_seen;
				} else {
					r_result.code = "invalid_patch";
					r_result.message = vformat("hunk ended before its declared range at patch line %d", i + 1);
					r_result.data_param = file.target_path;
					return false;
				}
			}
			if (hunk.lines.is_empty() && !file.create) {
				r_result.code = "invalid_patch";
				r_result.message = vformat("empty hunk at patch line %d", i + 1);
				r_result.data_param = file.target_path;
				return false;
			}
			if (file.create) {
				created_hunks.push_back(hunk_spans);
			}
			file.hunks.push_back(hunk);
			while (i < lines.size() && span_starts_with(p_patch, lines[i], "\\ No newline at end of file")) {
				i++;
			}
		}
		if (file.hunks.is_empty()) {
			r_result.code = "invalid_patch";
			r_result.message = "file patch contains no hunks";
			r_result.data_param = file.target_path;
			return false;
		}
		if (file.create) {
			bool pure_add = true;
			for (int h = 0; h < file.hunks.size(); h++) {
				if (file.hunks[h].old_count != 0) {
					pure_add = false;
					break;
				}
			}
			if (pure_add) {
				Vector<LineSpan> spans;
				for (int h = 0; h < created_hunks.size(); h++) {
					const Vector<CreateSpanLine> &hunk_spans = created_hunks[h];
					for (int l = 0; l < hunk_spans.size(); l++) {
						spans.push_back(hunk_spans[l].span);
					}
				}
				file.created_text = build_created_text(p_patch, spans);
				file.has_created_text = true;
			} else {
				// Malformed create patches can declare old lines; keep the line
				// model so planning reports the same conflict as before.
				for (int h = 0; h < created_hunks.size(); h++) {
					const Vector<CreateSpanLine> &hunk_spans = created_hunks[h];
					for (int l = 0; l < hunk_spans.size(); l++) {
						const CreateSpanLine &sl = hunk_spans[l];
						PatchLine pl;
						pl.kind = sl.kind;
						pl.text = span_is_empty(sl.span) ? String() : span_substr(p_patch, sl.span, 1);
						file.hunks.write[h].lines.push_back(pl);
					}
				}
			}
		}
		r_result.files.push_back(file);
	}

	if (r_result.files.is_empty()) {
		r_result.code = "invalid_patch";
		r_result.message = "patch contains no file changes";
		return false;
	}
	r_result.ok = true;
	r_result.code = "ok";
	return true;
}

bool split_text_lines(const String &p_text, Vector<String> &r_lines, bool &r_final_newline) {
	r_lines.clear();
	r_final_newline = false;
	int start = 0;
	for (int i = 0; i < p_text.length(); i++) {
		if (p_text[i] == '\n') {
			String line = p_text.substr(start, i - start);
			if (line.ends_with("\r")) {
				line = line.substr(0, line.length() - 1);
			}
			r_lines.push_back(line);
			start = i + 1;
		}
	}
	if (start < p_text.length()) {
		String line = p_text.substr(start);
		if (line.ends_with("\r")) {
			line = line.substr(0, line.length() - 1);
		}
		r_lines.push_back(line);
	} else if (p_text.ends_with("\n")) {
		r_final_newline = true;
	}
	if (p_text.is_empty()) {
		r_final_newline = false;
	}
	return true;
}

String join_lines(const Vector<String> &p_lines, bool p_final_newline) {
	int64_t total = 0;
	for (int i = 0; i < p_lines.size(); i++) {
		total += p_lines[i].length();
	}
	if (p_lines.size() > 1) {
		total += p_lines.size() - 1;
	}
	if (p_final_newline && !p_lines.is_empty()) {
		total++;
	}
	String out;
	out.reserve(total);
	for (int i = 0; i < p_lines.size(); i++) {
		if (i > 0) {
			out += "\n";
		}
		out += p_lines[i];
	}
	if (p_final_newline && !p_lines.is_empty()) {
		out += "\n";
	}
	return out;
}

} // namespace agent
