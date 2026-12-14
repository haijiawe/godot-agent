#include "skill/skill_scan.h"

#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/templates/hash_set.h"
#include "core/variant/variant.h"

#include <algorithm>

namespace agent {

namespace {

constexpr int MAX_SKILL_BYTES = 1 << 20;

String _normalise_newlines(const String &p_text) {
	String out;
	out.reserve(p_text.length());
	for (int i = 0; i < p_text.length(); i++) {
		const char32_t c = p_text[i];
		if (c == '\r') {
			out += U'\n';
			if (i + 1 < p_text.length() && p_text[i + 1] == '\n') {
				i++;
			}
		} else {
			out += c;
		}
	}
	return out;
}

bool _is_fence(const String &p_line) {
	return p_line.strip_edges() == "---";
}

bool _valid_key(const String &p_key) {
	if (p_key.is_empty()) {
		return false;
	}
	for (int i = 0; i < p_key.length(); i++) {
		const char32_t c = p_key[i];
		const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
		if (!ok) {
			return false;
		}
	}
	return true;
}

String _unquote(const String &p_value) {
	if (p_value.length() >= 2) {
		const char32_t first = p_value[0];
		const char32_t last = p_value[p_value.length() - 1];
		if ((first == '"' && last == '"') || (first == '\'' && last == '\'')) {
			return p_value.substr(1, p_value.length() - 2);
		}
	}
	return p_value;
}

// `user://…`/`res://…` reach the filesystem only after globalization; plain
// absolute paths are returned untouched.
String _absolute(const String &p_path) {
	if (!p_path.contains("://")) {
		return p_path;
	}
	ProjectSettings *settings = ProjectSettings::get_singleton();
	if (settings == nullptr) {
		return String();
	}
	return settings->globalize_path(p_path);
}

// Canonical form used to spot two roots resolving to the same directory. Godot
// has no portable realpath here, so a symlinked directory is caught by
// comparing the resolved absolute path only.
String _real_path(const String &p_path) {
	return _absolute(p_path).replace("\\", "/").to_lower();
}

struct SkillNameLess {
	bool operator()(const SkillEntry &a, const SkillEntry &b) const {
		if (a.name != b.name) {
			return a.name < b.name;
		}
		return a.path < b.path;
	}
};

bool _read_capped(const String &p_path, String &r_text, bool &r_truncated, String &r_error) {
	r_truncated = false;
	Ref<FileAccess> file = FileAccess::open(p_path, FileAccess::READ);
	if (file.is_null()) {
		r_error = "cannot open " + p_path;
		return false;
	}
	const int64_t length = file->get_length();
	const int64_t take = MIN<int64_t>(length, MAX_SKILL_BYTES);
	const PackedByteArray bytes = file->get_buffer(take);
	r_truncated = length > take;
	r_text = String::utf8(reinterpret_cast<const char *>(bytes.ptr()), bytes.size());
	return true;
}

void _append(Vector<String> &r_list, const String &p_value) {
	r_list.push_back(p_value);
}

void _sort_unique(Vector<String> &r_list) {
	Vector<String> sorted = r_list;
	sorted.sort();
	r_list.clear();
	String previous;
	for (int i = 0; i < sorted.size(); i++) {
		if (i > 0 && sorted[i] == previous) {
			continue;
		}
		previous = sorted[i];
		r_list.push_back(sorted[i]);
	}
}

String _dir_name(const String &p_dir) {
	const String trimmed = p_dir.trim_suffix("/");
	const int slash = trimmed.rfind("/");
	if (slash < 0) {
		return trimmed;
	}
	return trimmed.substr(slash + 1);
}

Vector<String> _list_siblings(const String &p_dir) {
	Vector<String> files;
	Ref<DirAccess> dir = DirAccess::open(p_dir);
	if (dir.is_null()) {
		return files;
	}
	dir->list_dir_begin();
	String name = dir->get_next();
	while (!name.is_empty()) {
		if (name != "." && name != ".." && name != "SKILL.md" && !dir->current_is_dir()) {
			files.push_back(name);
		}
		name = dir->get_next();
	}
	dir->list_dir_end();
	files.sort();
	return files;
}

bool _validate_name(const String &p_name, String &r_reason) {
	if (p_name.is_empty() || p_name == "." || p_name == "..") {
		r_reason = vformat("skill name \"%s\" cannot be used", p_name);
		return false;
	}
	for (int i = 0; i < p_name.length(); i++) {
		const char32_t c = p_name[i];
		if (c == '/' || c == '\\' || c < 0x20 || c == 0x7f) {
			r_reason = vformat("invalid skill name \"%s\" (no path separators or control characters)", p_name);
			return false;
		}
	}
	return true;
}

void _scan_dir(const String &p_dir, SkillScan &r_scan, Vector<String> &r_used_names) {
	const String path = p_dir.path_join("SKILL.md");
	if (DirAccess::dir_exists_absolute(path)) {
		_append(r_scan.skipped, p_dir + ": SKILL.md is a directory");
		return;
	}
	if (!FileAccess::exists(path)) {
		// Only `SKILL.md.disabled` means the operator switched this skill off on
		// purpose; it is neither accepted nor reported as broken.
		if (FileAccess::exists(p_dir.path_join("SKILL.md.disabled"))) {
			return;
		}
		_append(r_scan.skipped, p_dir + ": no SKILL.md");
		return;
	}

	String text;
	bool truncated = false;
	String error;
	if (!_read_capped(path, text, truncated, error)) {
		_append(r_scan.warnings, path + ": SKILL.md is unreadable: " + error);
		return;
	}
	Dictionary fields;
	String body;
	Vector<String> warnings;
	if (!parse_skill_frontmatter(text, fields, body, warnings, error)) {
		_append(r_scan.skipped, p_dir + ": " + error);
		return;
	}
	for (int i = 0; i < warnings.size(); i++) {
		_append(r_scan.warnings, path + ": " + warnings[i]);
	}
	if (truncated) {
		_append(r_scan.warnings, vformat("%s: larger than %d bytes; body truncated", path, MAX_SKILL_BYTES));
	}

	String name = String(fields.get("name", "")).strip_edges();
	if (name.is_empty()) {
		name = _dir_name(p_dir);
	}
	String reason;
	if (!_validate_name(name, reason)) {
		_append(r_scan.skipped, p_dir + ": " + reason);
		return;
	}

	// A frontmatter block that parsed but carries no description cannot be
	// advertised to the model: the roster line would be empty and the skill would
	// be undiscoverable, so it is rejected instead of half-registered.
	const bool has_frontmatter = _normalise_newlines(text).begins_with("---");
	if (has_frontmatter && !fields.has("description")) {
		_append(r_scan.skipped, p_dir + ": frontmatter has no description field");
		return;
	}
	const String description = String(fields.get("description", "")).strip_edges();
	if (has_frontmatter && description.is_empty()) {
		_append(r_scan.skipped, p_dir + ": frontmatter has an empty description field");
		return;
	}

	if (r_used_names.has(name)) {
		_append(r_scan.skipped, vformat("%s: duplicate skill name \"%s\"", p_dir, name));
		return;
	}
	r_used_names.push_back(name);

	SkillEntry entry;
	entry.name = name;
	entry.description = description;
	entry.dir = p_dir;
	entry.path = path;
	entry.files = _list_siblings(p_dir);
	r_scan.skills.push_back(entry);
}

void _scan_root(const String &p_root, SkillScan &r_scan, Vector<String> &r_used_names, HashSet<String> &r_visited) {
	if (p_root.strip_edges().is_empty()) {
		_append(r_scan.warnings, "\"\": root path is empty; skipped");
		return;
	}
	// `user://agent_skills` and `res://...` reach the OS only after globalizing.
	const String root = _absolute(p_root);
	if (root.is_empty()) {
		_append(r_scan.warnings, p_root + ": root cannot be resolved to a path; skipped");
		return;
	}
	if (!DirAccess::dir_exists_absolute(root)) {
		// Absent is the normal state for an optional root (`skills/`,
		// `user://agent_skills`): staying silent keeps the roster warning-free so a
		// real problem is not buried in noise.
		return;
	}
	Ref<DirAccess> dir = DirAccess::open(root);
	if (dir.is_null()) {
		_append(r_scan.warnings, p_root + ": cannot list root; skipped");
		return;
	}
	Vector<String> children;
	dir->list_dir_begin();
	String name = dir->get_next();
	while (!name.is_empty()) {
		if (name != "." && name != ".." && dir->current_is_dir()) {
			children.push_back(root.path_join(name));
		}
		name = dir->get_next();
	}
	dir->list_dir_end();
	children.sort();

	for (int i = 0; i < children.size(); i++) {
		const String child = children[i];
		const String key = _real_path(child);
		if (r_visited.has(key)) {
			_append(r_scan.warnings, child + ": same directory as another root entry (symlink loop or repeated root); skipped");
			continue;
		}
		r_visited.insert(key);
		_scan_dir(child, r_scan, r_used_names);
	}
}

} // namespace

bool parse_skill_frontmatter(const String &p_text, Dictionary &r_fields, String &r_body, Vector<String> &r_warnings, String &r_error) {
	r_fields = Dictionary();
	r_warnings.clear();
	r_error = String();
	const String text = _normalise_newlines(p_text);
	const Vector<String> lines = text.split("\n");
	if (lines.is_empty()) {
		r_body = String();
		return true;
	}
	if (!_is_fence(lines[0])) {
		r_body = text;
		_append(r_warnings, "no frontmatter; name falls back to the directory name");
		return true;
	}

	int close = -1;
	for (int i = 1; i < lines.size(); i++) {
		if (_is_fence(lines[i])) {
			close = i;
			break;
		}
	}
	if (close < 0) {
		r_error = "frontmatter is not closed by a second --- line";
		return false;
	}

	HashSet<String> dropped;
	String last_key;
	for (int i = 1; i < close; i++) {
		const String &raw = lines[i];
		const int line_no = i + 1;
		const String trimmed = raw.strip_edges();
		if (trimmed.is_empty() || trimmed.begins_with("#")) {
			continue;
		}
		// The upstream parser accepts a scalar subset only. A nested list or an
		// indented continuation is reported and the whole key is dropped rather
		// than guessed at.
		if (raw != trimmed || trimmed.begins_with("-")) {
			if (!last_key.is_empty() && !dropped.has(last_key)) {
				dropped.insert(last_key);
				r_fields.erase(last_key);
				_append(r_warnings, vformat("line %d: \"%s\" has a nested or multi-line value, which is not supported; key dropped", line_no, last_key));
			} else if (last_key.is_empty()) {
				_append(r_warnings, vformat("line %d: unexpected indented text in frontmatter; ignored", line_no));
			}
			continue;
		}

		const int colon = trimmed.find(":");
		if (colon < 0) {
			_append(r_warnings, vformat("line %d: not a key: value pair; ignored", line_no));
			last_key = String();
			continue;
		}
		const String key = trimmed.substr(0, colon).strip_edges();
		if (!_valid_key(key)) {
			_append(r_warnings, vformat("line %d: \"%s\" is not a valid frontmatter key; ignored", line_no, key));
			last_key = String();
			continue;
		}
		last_key = key;

		const String value = trimmed.substr(colon + 1).strip_edges();
		if (!value.is_empty() && (value[0] == '|' || value[0] == '>')) {
			dropped.insert(key);
			_append(r_warnings, vformat("line %d: \"%s\" uses a block scalar (multi-line value), which is not supported; key dropped", line_no, key));
			continue;
		}
		if (r_fields.has(key)) {
			_append(r_warnings, vformat("line %d: duplicate key \"%s\"; the first value is kept", line_no, key));
			continue;
		}
		r_fields[key] = _unquote(value);
	}

	String body;
	for (int i = close + 1; i < lines.size(); i++) {
		if (i > close + 1) {
			body += "\n";
		}
		body += lines[i];
	}
	r_body = body.trim_prefix("\n");
	return true;
}

SkillScan scan_skills(const Vector<String> &p_roots) {
	SkillScan scan;
	Vector<String> used_names;
	HashSet<String> visited;
	for (int i = 0; i < p_roots.size(); i++) {
		_scan_root(p_roots[i], scan, used_names, visited);
	}
	scan.skills.sort_custom<SkillNameLess>();
	_sort_unique(scan.skipped);
	_sort_unique(scan.warnings);
	return scan;
}

String load_skill_body(const SkillEntry &p_skill, String &r_error, Vector<String> *r_warnings) {
	r_error = String();
	if (p_skill.path.strip_edges().is_empty()) {
		r_error = "skill has no path";
		return String();
	}
	String text;
	bool truncated = false;
	if (!_read_capped(p_skill.path, text, truncated, r_error)) {
		return String();
	}
	Dictionary fields;
	String body;
	Vector<String> warnings;
	if (!parse_skill_frontmatter(text, fields, body, warnings, r_error)) {
		return String();
	}
	if (r_warnings != nullptr) {
		for (int i = 0; i < warnings.size(); i++) {
			r_warnings->push_back(warnings[i]);
		}
		if (truncated) {
			r_warnings->push_back(vformat("body read capped at %d bytes; the rest is not shown", MAX_SKILL_BYTES));
		}
	}
	return body.strip_edges();
}

Vector<String> default_skill_roots(const String &p_project_root) {
	Vector<String> roots;
	if (!p_project_root.strip_edges().is_empty()) {
		roots.push_back(p_project_root.path_join(".agent").path_join("skills"));
		roots.push_back(p_project_root.path_join("skills"));
	}
	roots.push_back("user://agent_skills");
	return roots;
}

} // namespace agent