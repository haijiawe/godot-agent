#include "skill/skill_tools.h"

#include "agent_host.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/tool.h"

namespace agent {

namespace {

constexpr int MAX_BODY_CHARS = 32000;
constexpr int MAX_FILE_BYTES = 512 * 1024;

String _relative_to(const String &p_root, const String &p_path) {
	if (p_root.is_empty()) {
		return p_path;
	}
	const String root = p_root.trim_suffix("/") + "/";
	if (p_path.begins_with(root)) {
		return p_path.substr(root.length());
	}
	return p_path;
}

Array _skills_array(const SkillScan &p_scan, const String &p_root) {
	Array out;
	for (int i = 0; i < p_scan.skills.size(); i++) {
		const SkillEntry &skill = p_scan.skills[i];
		Dictionary entry;
		entry["name"] = skill.name;
		entry["description"] = skill.description;
		Array roles;
		for (int r = 0; r < skill.roles.size(); r++) {
			roles.push_back(skill.roles[r]);
		}
		entry["roles"] = roles;
		entry["dir"] = _relative_to(p_root, skill.dir);
		entry["path"] = _relative_to(p_root, skill.path);
		Array files;
		for (int j = 0; j < skill.files.size(); j++) {
			files.push_back(skill.files[j]);
		}
		entry["files"] = files;
		entry["files_truncated"] = skill.files_truncated;
		out.push_back(entry);
	}
	return out;
}

// Roles are advisory, so the roster shows a short tail instead of the full list:
// a pack scoped to seven roles must not eat the tool description's budget.
String _roles_label(const SkillEntry &p_skill) {
	if (p_skill.roles.is_empty()) {
		return String();
	}
	String out = " — roles: ";
	const int show = MIN(3, p_skill.roles.size());
	for (int i = 0; i < show; i++) {
		if (i > 0) {
			out += ", ";
		}
		out += p_skill.roles[i];
	}
	if (p_skill.roles.size() > show) {
		out += vformat(" (+%d)", p_skill.roles.size() - show);
	}
	return out;
}

Array _to_array(const Vector<String> &p_list) {
	Array out;
	for (int i = 0; i < p_list.size(); i++) {
		out.push_back(p_list[i]);
	}
	return out;
}

String _names_line(const SkillScan &p_scan) {
	String out;
	for (int i = 0; i < p_scan.skills.size(); i++) {
		if (!out.is_empty()) {
			out += ", ";
		}
		out += p_scan.skills[i].name;
	}
	return out.is_empty() ? String("<none>") : out;
}

// A documentation pack can hold hundreds of files; an error message that repeats
// all of them costs more than it explains.
String _join_files(const Vector<String> &p_files, int p_max = 40) {
	String out;
	const int take = MIN(p_max, p_files.size());
	for (int i = 0; i < take; i++) {
		if (!out.is_empty()) {
			out += ", ";
		}
		out += p_files[i];
	}
	if (p_files.size() > take) {
		out += vformat(", …(+%d more)", p_files.size() - take);
	}
	return out.is_empty() ? String("<none>") : out;
}

String _truncate(String &r_text, int p_limit) {
	if (r_text.length() <= p_limit) {
		return String();
	}
	const int keep = MAX(1, p_limit);
	r_text = r_text.substr(0, keep) + "\n… [truncated]";
	return vformat("content truncated to %d characters", keep);
}

// A skill is third-party content, so an auxiliary-file read is confined to that
// skill's own directory: `..` segments and absolute paths are refused instead of
// being normalised into something outside.
bool _resolve_inside(const String &p_dir, const String &p_want, String &r_absolute, String &r_error) {
	String want = p_want.strip_edges().replace("\\", "/");
	if (want.is_empty()) {
		r_error = "file is empty";
		return false;
	}
	if (want.is_absolute_path() || want.contains(":")) {
		r_error = vformat("\"%s\" is an absolute path", p_want);
		return false;
	}
	Vector<String> stack;
	const Vector<String> parts = want.split("/", false);
	for (int i = 0; i < parts.size(); i++) {
		const String part = parts[i];
		if (part.is_empty() || part == ".") {
			continue;
		}
		if (part == "..") {
			if (stack.is_empty()) {
				r_error = vformat("\"%s\" escapes the skill directory", p_want);
				return false;
			}
			stack.remove_at(stack.size() - 1);
			continue;
		}
		stack.push_back(part);
	}
	if (stack.is_empty()) {
		r_error = vformat("\"%s\" does not name a file", p_want);
		return false;
	}
	String relative;
	for (int i = 0; i < stack.size(); i++) {
		if (!relative.is_empty()) {
			relative += "/";
		}
		relative += stack[i];
	}
	r_absolute = p_dir.path_join(relative);
	return true;
}

} // namespace

String skill_roster_summary(const SkillScan &p_scan, int p_max_skills) {
	if (p_scan.skills.is_empty()) {
		return String();
	}
	String text = "Available skills: ";
	int shown = 0;
	for (int i = 0; i < p_scan.skills.size() && shown < p_max_skills; i++) {
		const SkillEntry &skill = p_scan.skills[i];
		if (shown > 0) {
			text += "; ";
		}
		text += skill.name;
		if (!skill.description.is_empty()) {
			text += " (" + skill.description.replace("\n", " ") + ")";
		}
		text += _roles_label(skill);
		shown++;
	}
	if (p_scan.skills.size() > shown) {
		text += vformat("; …and %d more (call with list=true).", p_scan.skills.size() - shown);
	}
	return text + ".";
}

ToolResult tool_skill_load(ToolContext &p_ctx) {
	const bool want_list = bool(p_ctx.args.get("list", false));
	const String name = String(p_ctx.args.get("name", "")).strip_edges();
	const String file = String(p_ctx.args.get("file", "")).strip_edges();
	const String role = String(p_ctx.args.get("role", "")).strip_edges().to_lower();
	const String root = p_ctx.host != nullptr ? p_ctx.host->project_root_path() : String();

	// Scanning on every call keeps an edited SKILL.md honest: no stale cache can
	// answer with a body the user already changed on disk.
	const SkillScan scan = scan_skills(default_skill_roots(root));

	if (want_list || name.is_empty()) {
		// `role` narrows the roster only. A pack with no roles matches every role,
		// so the filter never invents a gap where a document used to be.
		SkillScan shown_scan = scan;
		int hidden = 0;
		if (!role.is_empty()) {
			shown_scan.skills.clear();
			for (int i = 0; i < scan.skills.size(); i++) {
				if (skill_matches_role(scan.skills[i], role)) {
					shown_scan.skills.push_back(scan.skills[i]);
				} else {
					hidden++;
				}
			}
		}
		Dictionary data;
		data["skills"] = _skills_array(shown_scan, root);
		data["count"] = shown_scan.skills.size();
		data["skipped"] = _to_array(scan.skipped);
		data["warnings"] = _to_array(scan.warnings);
		if (!role.is_empty()) {
			data["role"] = role;
			data["hidden_by_role"] = hidden;
		}
		if (!want_list) {
			String message = shown_scan.skills.is_empty()
					? "No skills are installed. Pass name to load one once skills exist."
					: "Pass name to load a skill, or list=true to see this roster. Installed: " + _names_line(shown_scan);
			return ToolResult::failure("bad_args", message, data);
		}
		String text = shown_scan.skills.is_empty() ? String("No skills are installed.") : ("Installed skills (" + itos(shown_scan.skills.size()) + "):\n" + _names_line(shown_scan));
		if (hidden > 0) {
			text += vformat("\n(%d pack(s) are scoped to other roles; drop role to see them.)", hidden);
		}
		data["text"] = text;
		return ToolResult::success(data, _to_array(scan.warnings));
	}

	const SkillEntry *found = nullptr;
	for (int i = 0; i < scan.skills.size(); i++) {
		if (scan.skills[i].name == name) {
			found = &scan.skills[i];
			break;
		}
	}
	if (found == nullptr) {
		Dictionary data;
		data["skills"] = _skills_array(scan, root);
		data["name"] = name;
		return ToolResult::failure("skill_not_found", vformat("No skill named \"%s\". Installed: %s", name, _names_line(scan)), data);
	}

	Array roles;
	for (int i = 0; i < found->roles.size(); i++) {
		roles.push_back(found->roles[i]);
	}
	Vector<String> role_notes;
	if (!role.is_empty() && !skill_matches_role(*found, role)) {
		role_notes.push_back(vformat("skill \"%s\" is scoped to roles [%s]; loaded anyway (roles are advisory)", found->name, String(", ").join(found->roles)));
	}

	Array files;
	Vector<String> file_names = found->files;
	for (int i = 0; i < file_names.size(); i++) {
		files.push_back(file_names[i]);
	}

	if (!file.is_empty()) {
		String absolute;
		String error;
		if (!_resolve_inside(found->dir, file, absolute, error)) {
			Dictionary data;
			data["skill"] = found->name;
			data["files"] = files;
			return ToolResult::failure("skill_outside_dir", error, data);
		}
		if (DirAccess::dir_exists_absolute(absolute)) {
			Dictionary data;
			data["skill"] = found->name;
			data["files"] = files;
			return ToolResult::failure("skill_io_error", vformat("\"%s\" is a directory. Files in this skill: %s", file, _join_files(file_names)), data);
		}
		if (!FileAccess::exists(absolute)) {
			Dictionary data;
			data["skill"] = found->name;
			data["files"] = files;
			return ToolResult::failure("skill_io_error", vformat("\"%s\" does not exist in skill \"%s\". Files: %s", file, found->name, _join_files(file_names)), data);
		}
		Ref<FileAccess> handle = FileAccess::open(absolute, FileAccess::READ);
		if (handle.is_null()) {
			Dictionary data;
			data["skill"] = found->name;
			return ToolResult::failure("skill_io_error", vformat("\"%s\" cannot be read", file), data);
		}
		const int64_t length = handle->get_length();
		const int64_t take = MIN<int64_t>(length, MAX_FILE_BYTES);
		const PackedByteArray bytes = handle->get_buffer(take);
		String text = String::utf8(reinterpret_cast<const char *>(bytes.ptr()), bytes.size());

		Array warnings;
		for (int i = 0; i < role_notes.size(); i++) {
			warnings.push_back(role_notes[i]);
		}
		if (length > take) {
			warnings.push_back(vformat("%s is larger than %d bytes; truncated", file, MAX_FILE_BYTES));
		}
		String truncation = _truncate(text, MAX_BODY_CHARS);
		if (!truncation.is_empty()) {
			warnings.push_back(truncation);
		}

		Dictionary data;
		data["skill"] = found->name;
		data["file"] = file;
		data["text"] = text;
		data["bytes"] = int64_t(bytes.size());
		data["files"] = files;
		data["roles"] = roles;
		data["dir"] = _relative_to(root, found->dir);
		return ToolResult::success(data, warnings);
	}

	String error;
	Vector<String> parse_warnings;
	String body = load_skill_body(*found, error, &parse_warnings);
	if (!error.is_empty()) {
		Dictionary data;
		data["skill"] = found->name;
		data["files"] = files;
		return ToolResult::failure("skill_io_error", vformat("skill \"%s\" cannot be read: %s", found->name, error), data);
	}
	if (body.is_empty() && file_names.is_empty()) {
		Dictionary data;
		data["skill"] = found->name;
		return ToolResult::failure("skill_empty_body", vformat("Skill \"%s\" has an empty body.", found->name), data);
	}

	Array warnings;
	for (int i = 0; i < role_notes.size(); i++) {
		warnings.push_back(role_notes[i]);
	}
	for (int i = 0; i < parse_warnings.size(); i++) {
		warnings.push_back(parse_warnings[i]);
	}
	const String truncation = _truncate(body, MAX_BODY_CHARS);
	if (!truncation.is_empty()) {
		warnings.push_back(truncation);
	}
	if (!file_names.is_empty()) {
		body += "\n\nFiles in this skill's directory: " + _join_files(file_names) + "\n(Pass file to read one.)";
	}

	Dictionary data;
	data["skill"] = found->name;
	data["description"] = found->description;
	data["roles"] = roles;
	data["dir"] = _relative_to(root, found->dir);
	data["text"] = body;
	data["bytes"] = body.length();
	data["files"] = files;
	return ToolResult::success(data, warnings);
}

} // namespace agent