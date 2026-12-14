#pragma once

#include "core/string/ustring.h"
#include "core/templates/vector.h"

namespace agent {

// One file inside a shipped capability pack. The archive is a flat byte stream
// framed by `\x1ePACK <name>` / `\x1eFILE <relative path>` header lines, so a
// multi-file pack (SKILL.md + reference/*.md) can live in the binary without a
// zip dependency and without one C string per file.
struct BundledSkillFile {
	String pack;
	String path;
	String text;
};

// Parse the generated archive. Malformed input is a build-time bug, not a user
// error, so problems are reported and the file is skipped rather than thrown.
Vector<BundledSkillFile> parse_bundled_archive(const String &p_blob, Vector<String> &r_problems);

struct BundledSkillReport {
	int packs = 0;
	int written = 0;
	int kept = 0;
	Vector<String> packs_written;
	Vector<String> problems;
};

// Write every pack under `p_user_root` (normally `user://agent_skills`) unless
// that pack's SKILL.md already exists.
//
// "Already exists" is a hard stop on purpose: `user://` is the user's space, and
// an edited copy must survive an engine upgrade. Deleting the directory is the
// documented way to get the shipped version back, so nobody's work is silently
// replaced by a build.
BundledSkillReport materialize_bundled_skills(const Vector<BundledSkillFile> &p_files, const String &p_user_root);

// One line per shipped pack, for the startup log and `skills_status`.
String bundled_pack_summary(const Vector<BundledSkillFile> &p_files);

} // namespace agent