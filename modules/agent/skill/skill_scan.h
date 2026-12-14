#pragma once

#include "core/string/ustring.h"
#include "core/templates/vector.h"
#include "core/variant/dictionary.h"

namespace agent {

// One discovered skill. `body` is empty until load_skill_body() is called: the
// scanner never reads a body, so a large skill set costs no extra I/O at startup
// and an edited SKILL.md is picked up by the next call.
struct SkillEntry {
	String name;
	String description;
	// Roles this pack is written for. Empty means "every role": a pack has to opt
	// into being narrow, otherwise a stale role list would silently hide a skill
	// that used to work.
	Vector<String> roles;
	String dir;
	String path;
	// Files inside `dir`, recursively, as `/`-separated relative paths and capped
	// by the scanner (see `files_truncated`). A pack may ship `reference/*.md`.
	Vector<String> files;
	bool files_truncated = false;
};

// True when the skill declares no roles or lists this one. Advisory only: the
// caller filters or warns, it never refuses a load on role grounds.
bool skill_matches_role(const SkillEntry &p_skill, const String &p_role);

struct SkillScan {
	Vector<SkillEntry> skills;
	// Fatal per-entry diagnostics (no SKILL.md, bad name, duplicate, ...).
	Vector<String> skipped;
	// Non-fatal diagnostics (truncated body, unsupported frontmatter keys, ...).
	Vector<String> warnings;
};

// Scan every root one level deep for `root/<name>/SKILL.md`.
//
// Mirrors the upstream kernel contract: a directory holding only
// `SKILL.md.disabled` is a deliberately switched-off skill and is silently
// ignored, not reported as broken. Names come from frontmatter and fall back to
// the directory name; duplicates keep the first root's entry.
SkillScan scan_skills(const Vector<String> &p_roots);

// Read the body of one skill (text after the closing frontmatter fence). Returns
// an empty string and fills r_error when the file cannot be read or parsed.
// Frontmatter warnings (a dropped nested key, an unsupported block scalar) are
// appended to r_warnings when it is not null, so a body load never hides them.
String load_skill_body(const SkillEntry &p_skill, String &r_error, Vector<String> *r_warnings = nullptr);

// Default roots for a project: `<project>/.agent/skills`, `<project>/skills` and
// `user://agent_skills`. Missing roots are reported as warnings by the scanner.
Vector<String> default_skill_roots(const String &p_project_root);

// Frontmatter diagnostics for one file, without touching the filesystem's
// neighbours. Exposed for tests that assert the parser contract directly.
bool parse_skill_frontmatter(const String &p_text, Dictionary &r_fields, String &r_body, Vector<String> &r_warnings, String &r_error);

} // namespace agent