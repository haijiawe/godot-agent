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

bool parse_unified_diff(const String &p_patch, PatchParseResult &r_result) {
	r_result = PatchParseResult();
	Vector<String> lines;
	bool final_newline = false;
	split_text_lines(p_patch, lines, final_newline);
	if (lines.is_empty()) {
		r_result.code = "invalid_patch";
		r_result.message = "patch is empty";
		return false;
	}

	int i = 0;
	while (i < lines.size()) {
		const String line = lines[i];
		if (line.is_empty() || line.begins_with("diff --git ") || line.begins_with("index ") ||
				line.begins_with("new file mode ") || line.begins_with("deleted file mode ") ||
				line.begins_with("similarity index ") || line.begins_with("rename from ") ||
				line.begins_with("rename to ") || line.begins_with("GIT binary patch")) {
			i++;
			continue;
		}
		if (!line.begins_with("--- ")) {
			r_result.code = "invalid_patch";
			r_result.message = vformat("expected a file header at line %d", i + 1);
			return false;
		}
		if (i + 1 >= lines.size() || !lines[i + 1].begins_with("+++ ")) {
			r_result.code = "invalid_patch";
			r_result.message = vformat("missing +++ header at line %d", i + 2);
			return false;
		}

		PatchFile file;
		file.old_path = strip_diff_path(line.substr(4));
		file.new_path = strip_diff_path(lines[i + 1].substr(4));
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

		i += 2;
		while (i < lines.size()) {
			const String hline = lines[i];
			if (hline.begins_with("--- ") || hline.begins_with("diff --git ")) {
				break;
			}
			if (!hline.begins_with("@@ -")) {
				if (hline.is_empty() || hline.begins_with("index ") || hline.begins_with("new file mode ") ||
						hline.begins_with("deleted file mode ") || hline.begins_with("similarity index ") ||
						hline.begins_with("rename from ") || hline.begins_with("rename to ")) {
					i++;
					continue;
				}
				r_result.code = "invalid_patch";
				r_result.message = vformat("expected hunk header at patch line %d", i + 1);
				r_result.data_param = file.target_path;
				return false;
			}
			PatchHunk hunk;
			if (!parse_hunk_header(hline, hunk)) {
				r_result.code = "invalid_patch";
				r_result.message = vformat("malformed hunk header at patch line %d", i + 1);
				r_result.data_param = file.target_path;
				return false;
			}
			i++;
			int old_seen = 0;
			int new_seen = 0;
			while (i < lines.size() && (old_seen < hunk.old_count || new_seen < hunk.new_count)) {
				if (i >= lines.size()) {
					break;
				}
				const String body = lines[i];
				if (body.begins_with("\\ No newline at end of file")) {
					i++;
					continue;
				}
				PatchLine pl;
				if (body.is_empty()) {
					pl.kind = ' ';
					pl.text = "";
				} else {
					pl.kind = body[0];
					pl.text = body.substr(1);
				}
				if (pl.kind == ' ') {
					old_seen++;
					new_seen++;
				} else if (pl.kind == '-') {
					old_seen++;
					file.removed++;
				} else if (pl.kind == '+') {
					new_seen++;
					file.added++;
				} else if (pl.kind == '\\') {
					i++;
					continue;
				} else {
					r_result.code = "invalid_patch";
					r_result.message = vformat("invalid hunk line at patch line %d", i + 1);
					r_result.data_param = file.target_path;
					return false;
				}
				if (old_seen > hunk.old_count || new_seen > hunk.new_count) {
					r_result.code = "invalid_patch";
					r_result.message = vformat("hunk overruns its declared range at patch line %d", i + 1);
					r_result.data_param = file.target_path;
					return false;
				}
				hunk.lines.push_back(pl);
				i++;
				if (old_seen == hunk.old_count && new_seen == hunk.new_count) {
					break;
				}
			}
			if (old_seen != hunk.old_count || new_seen != hunk.new_count) {
				r_result.code = "invalid_patch";
				r_result.message = vformat("hunk ended before its declared range at patch line %d", i + 1);
				r_result.data_param = file.target_path;
				return false;
			}
			file.hunks.push_back(hunk);
			while (i < lines.size() && lines[i].begins_with("\\ No newline at end of file")) {
				i++;
			}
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
