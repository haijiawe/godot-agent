#include "playbook/playbook_scan.h"

#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/templates/hash_map.h"
#include "core/templates/hash_set.h"
#include "skill/skill_scan.h"

namespace agent {

namespace {

constexpr int MAX_PLAYBOOK_BYTES = 64 * 1024;
constexpr int MAX_TITLE_CHARS = 120;
constexpr int MAX_SUMMARY_CHARS = 240;
constexpr int MAX_WHEN_CHARS = 260;
constexpr int MAX_SLUG_CHARS = 48;

const char *const kAllowedKeys[] = { "name", "title", "summary", "when", "roles", "tools", "see" };

bool _allowed_key(const String &p_key) {
	for (const char *candidate : kAllowedKeys) {
		if (p_key == candidate) {
			return true;
		}
	}
	return false;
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

bool _valid_slug(const String &p_slug, String &r_reason) {
	if (p_slug.is_empty()) {
		r_reason = "name is empty";
		return false;
	}
	if (p_slug.length() > MAX_SLUG_CHARS) {
		r_reason = vformat("name is longer than %d characters", MAX_SLUG_CHARS);
		return false;
	}
	for (int i = 0; i < p_slug.length(); i++) {
		const char32_t c = p_slug[i];
		const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
		if (!ok) {
			// The slug is an identifier the model types, a file name a project may
			// create, and a key in an override report: one alphabet for all three.
			r_reason = vformat("name \"%s\" must use only a-z, 0-9 and '-'", p_slug);
			return false;
		}
	}
	return true;
}

// `[a, b]`, `a, b` and `a` all name the same list. An empty value names no list;
// `[]` names an explicitly empty one, kept as such so "no restriction declared"
// and "declared empty" stay distinguishable where that matters.
Vector<String> _split_list(const String &p_value, bool &r_declared) {
	Vector<String> out;
	String value = p_value.strip_edges();
	r_declared = false;
	if (value.is_empty()) {
		return out;
	}
	r_declared = true;
	if (value.begins_with("[") && value.ends_with("]")) {
		value = value.substr(1, value.length() - 2);
	}
	const Vector<String> parts = value.split(",", false);
	for (int i = 0; i < parts.size(); i++) {
		const String item = parts[i].strip_edges();
		if (!item.is_empty()) {
			out.push_back(item);
		}
	}
	return out;
}

bool _read_capped(const String &p_path, String &r_text, String &r_error) {
	Ref<FileAccess> file = FileAccess::open(p_path, FileAccess::READ);
	if (file.is_null()) {
		r_error = "cannot open " + p_path;
		return false;
	}
	const int64_t length = file->get_length();
	if (length > MAX_PLAYBOOK_BYTES) {
		// A truncated procedure is a procedure nobody reviewed; refuse instead of
		// handing the model half of it.
		r_error = vformat("file is %d bytes; the limit is %d", int(length), MAX_PLAYBOOK_BYTES);
		return false;
	}
	const PackedByteArray bytes = file->get_buffer(length);
	r_text = String::utf8(reinterpret_cast<const char *>(bytes.ptr()), bytes.size());
	return true;
}

String _join(const Vector<String> &p_list) {
	String out;
	for (int i = 0; i < p_list.size(); i++) {
		if (!out.is_empty()) {
			out += ", ";
		}
		out += p_list[i];
	}
	return out;
}

} // namespace

bool parse_playbook_text(const String &p_text, const String &p_source, const String &p_path, Playbook &r_book, String &r_error, int &r_body_bytes) {
	r_error = String();
	r_body_bytes = 0;
	Dictionary fields;
	String body;
	Vector<String> warnings;
	if (!parse_skill_frontmatter(p_text, fields, body, warnings, r_error)) {
		return false;
	}
	// The shared parser drops what it cannot read and says so in warnings. For a
	// playbook every one of those is fatal: a dropped `tools:` line would turn a
	// read-only advisor into a personality with write tools.
	if (!warnings.is_empty()) {
		r_error = warnings[0];
		return false;
	}
	if (fields.is_empty()) {
		r_error = "no frontmatter: a playbook needs name/title/summary/when";
		return false;
	}
	const Array keys = fields.keys();
	for (int i = 0; i < keys.size(); i++) {
		const String name = String(keys[i]);
		if (!_allowed_key(name)) {
			r_error = vformat("unknown frontmatter key \"%s\" (allowed: name, title, summary, when, roles, tools, see)", name);
			return false;
		}
	}

	Playbook book;
	book.source = p_source;
	book.path = p_path;
	book.slug = String(fields.get("name", "")).strip_edges();
	book.title = String(fields.get("title", "")).strip_edges();
	book.summary = String(fields.get("summary", "")).strip_edges();
	book.when = String(fields.get("when", "")).strip_edges();

	String reason;
	if (!_valid_slug(book.slug, reason)) {
		r_error = reason;
		return false;
	}
	if (book.title.is_empty()) {
		r_error = "title is required";
		return false;
	}
	if (book.title.length() > MAX_TITLE_CHARS) {
		r_error = vformat("title is longer than %d characters", MAX_TITLE_CHARS);
		return false;
	}
	if (book.summary.is_empty()) {
		r_error = "summary is required: it is the one line that decides whether the model loads this playbook";
		return false;
	}
	if (book.summary.length() > MAX_SUMMARY_CHARS) {
		r_error = vformat("summary is longer than %d characters", MAX_SUMMARY_CHARS);
		return false;
	}
	if (book.when.is_empty()) {
		r_error = "when is required: it is the trigger sentence shown in the index";
		return false;
	}
	if (book.when.length() > MAX_WHEN_CHARS) {
		r_error = vformat("when is longer than %d characters", MAX_WHEN_CHARS);
		return false;
	}
	bool declared = false;
	book.roles = _split_list(String(fields.get("roles", "")), declared);
	book.tools = _split_list(String(fields.get("tools", "")), declared);
	book.see = _split_list(String(fields.get("see", "")), declared);

	const String trimmed_body = body.strip_edges();
	if (trimmed_body.is_empty()) {
		r_error = "body is empty: the procedure itself belongs in the Markdown body, not in frontmatter";
		return false;
	}
	if (body.contains("TODO") || body.contains("FIXME")) {
		r_error = "body still contains TODO/FIXME; an unfinished procedure must not reach the model";
		return false;
	}
	book.body_bytes = body.length();
	r_body_bytes = book.body_bytes;
	r_book = book;
	return true;
}

String load_playbook_body(const Playbook &p_book, String &r_error) {
	r_error = String();
	if (p_book.source == "builtin") {
		int count = 0;
		const BuiltinPlaybook *table = playbook_builtins(count);
		for (int i = 0; i < count; i++) {
			if (p_book.slug == String::utf8(table[i].slug)) {
				String text = String::utf8(table[i].text);
				Dictionary fields;
				String body;
				Vector<String> warnings;
				String error;
				if (!parse_skill_frontmatter(text, fields, body, warnings, error)) {
					r_error = "builtin playbook " + p_book.slug + " is malformed: " + error;
					return String();
				}
				return body.strip_edges();
			}
		}
		r_error = "builtin playbook " + p_book.slug + " is missing from the compiled table";
		return String();
	}
	if (p_book.path.strip_edges().is_empty()) {
		r_error = "playbook has no path";
		return String();
	}
	String text;
	if (!_read_capped(p_book.path, text, r_error)) {
		return String();
	}
	Dictionary fields;
	String body;
	Vector<String> warnings;
	if (!parse_skill_frontmatter(text, fields, body, warnings, r_error)) {
		return String();
	}
	return body.strip_edges();
}

namespace {

void _insert_playbook(const Playbook &p_book, HashMap<String, int> &r_slot, PlaybookScan &r_scan) {
	const int *existing = r_slot.getptr(p_book.slug);
	if (existing != nullptr) {
		const int index = *existing;
		const Playbook &previous = r_scan.books[index];
		r_scan.overrides.push_back(vformat("%s: %s (%s) overrides %s (%s)", p_book.slug, p_book.path, p_book.source, previous.path, previous.source));
		r_scan.books.write[index] = p_book;
		return;
	}
	r_slot.insert(p_book.slug, r_scan.books.size());
	r_scan.books.push_back(p_book);
}

void _scan_layer(const String &p_source, const Vector<String> &p_paths, PlaybookScan &r_scan, HashMap<String, int> &r_slot) {
	for (int i = 0; i < p_paths.size(); i++) {
		const String &path = p_paths[i];
		String text;
		String error;
		if (!_read_capped(path, text, error)) {
			r_scan.problems.push_back(path + ": " + error);
			continue;
		}
		Playbook book;
		int body_bytes = 0;
		if (!parse_playbook_text(text, p_source, path, book, error, body_bytes)) {
			r_scan.problems.push_back(path + ": " + error);
			continue;
		}
		_insert_playbook(book, r_slot, r_scan);
	}
}

} // namespace

PlaybookScan scan_playbooks(const Vector<String> &p_roots) {
	PlaybookScan scan;
	HashMap<String, int> slot;

	// Builtin first, so every later layer can replace it. `path` is stable and
	// says where the text actually came from: the compiled table, not a file.
	int builtin_count = 0;
	const BuiltinPlaybook *builtins = playbook_builtins(builtin_count);
	for (int i = 0; i < builtin_count; i++) {
		Playbook book;
		int body_bytes = 0;
		String error;
		const String path = "builtin:" + String::utf8(builtins[i].slug) + ".md";
		if (!parse_playbook_text(String::utf8(builtins[i].text), "builtin", path, book, error, body_bytes)) {
			// A shipped playbook that does not parse is an engine bug, not user
			// input; naming it in problems is what makes the acceptance test able
			// to catch it instead of shipping silence.
			scan.problems.push_back(path + ": " + error);
			continue;
		}
		_insert_playbook(book, slot, scan);
	}

	for (int i = 0; i < p_roots.size(); i++) {
		const String &root = p_roots[i];
		if (root.strip_edges().is_empty()) {
			continue;
		}
		const String absolute = _absolute(root);
		if (absolute.is_empty() || !DirAccess::dir_exists_absolute(absolute)) {
			// A project that never configured playbooks is a normal project.
			continue;
		}
		Ref<DirAccess> dir = DirAccess::open(absolute);
		if (dir.is_null()) {
			continue;
		}
		Vector<String> files;
		dir->list_dir_begin();
		String name = dir->get_next();
		while (!name.is_empty()) {
			if (!dir->current_is_dir() && name.get_extension().to_lower() == "md") {
				files.push_back(absolute.path_join(name));
			}
			name = dir->get_next();
		}
		dir->list_dir_end();
		files.sort();
		_scan_layer(i == 0 ? "user" : "project", files, scan, slot);
	}

	// `see` is an advisory cross-reference, but a dangling one is a dead link the
	// reader follows for nothing, so it is refused like everything else.
	HashMap<String, int> final_slugs;
	for (int i = 0; i < scan.books.size(); i++) {
		final_slugs.insert(scan.books[i].slug, i);
	}
	Vector<Playbook> kept;
	Vector<String> problems;
	for (int i = 0; i < scan.books.size(); i++) {
		const Playbook &book = scan.books[i];
		bool bad = false;
		for (int j = 0; j < book.see.size(); j++) {
			if (!final_slugs.has(book.see[j])) {
				problems.push_back(vformat("%s: see names unknown playbook \"%s\"", book.path, book.see[j]));
				bad = true;
			}
			if (book.see[j] == book.slug) {
				problems.push_back(vformat("%s: see names the playbook itself", book.path));
				bad = true;
			}
		}
		if (!bad) {
			kept.push_back(book);
		}
	}
	scan.books = kept;
	for (int i = 0; i < problems.size(); i++) {
		scan.problems.push_back(problems[i]);
	}

	struct Less {
		bool operator()(const Playbook &a, const Playbook &b) const { return a.slug < b.slug; }
	} less;
	scan.books.sort_custom<Less>();
	scan.problems.sort();
	return scan;
}

Vector<String> default_playbook_roots(const String &p_project_root) {
	Vector<String> roots;
	roots.push_back("user://agent_playbooks");
	if (!p_project_root.strip_edges().is_empty()) {
		roots.push_back(p_project_root.path_join(".agent").path_join("playbooks"));
	}
	return roots;
}

const Playbook *find_playbook(const PlaybookScan &p_scan, const String &p_slug) {
	for (int i = 0; i < p_scan.books.size(); i++) {
		if (p_scan.books[i].slug == p_slug) {
			return &p_scan.books[i];
		}
	}
	return nullptr;
}

} // namespace agent