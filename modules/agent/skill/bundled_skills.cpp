#include "skill/bundled_skills.h"

#include "core/io/dir_access.h"
#include "core/io/file_access.h"

namespace agent {

namespace {

constexpr char32_t RECORD_MARK = 0x1e;

bool _valid_relative(const String &p_path) {
	if (p_path.is_empty() || p_path.is_absolute_path() || p_path.contains(":") || p_path.contains("\\")) {
		return false;
	}
	const Vector<String> parts = p_path.split("/", false);
	if (parts.is_empty()) {
		return false;
	}
	for (int i = 0; i < parts.size(); i++) {
		if (parts[i] == "." || parts[i] == "..") {
			return false;
		}
	}
	return true;
}

// `\x1ePACK <name>` or `\x1eFILE <path>`; anything else after the mark is a
// corrupt record and reported instead of guessed at.
bool _parse_header(const String &p_header, String &r_kind, String &r_value) {
	const int space = p_header.find(" ");
	if (space <= 0) {
		return false;
	}
	r_kind = p_header.substr(0, space);
	r_value = p_header.substr(space + 1).strip_edges();
	return true;
}

} // namespace

Vector<BundledSkillFile> parse_bundled_archive(const String &p_blob, Vector<String> &r_problems) {
	Vector<BundledSkillFile> files;
	if (p_blob.is_empty()) {
		return files;
	}

	Vector<int> header_positions;
	Vector<String> headers;
	Vector<int> line_starts;
	line_starts.push_back(0);
	for (int i = 0; i < p_blob.length(); i++) {
		if (p_blob[i] == '\n' && i + 1 < p_blob.length()) {
			line_starts.push_back(i + 1);
		}
	}
	for (int i = 0; i < line_starts.size(); i++) {
		const int start = line_starts[i];
		if (start >= p_blob.length() || p_blob[start] != RECORD_MARK) {
			continue;
		}
		const int line_end = p_blob.find("\n", start);
		const int stop = line_end < 0 ? p_blob.length() : line_end;
		headers.push_back(p_blob.substr(start + 1, stop - start - 1));
		header_positions.push_back(start);
	}

	String pack;
	for (int i = 0; i < headers.size(); i++) {
		String kind;
		String value;
		if (!_parse_header(headers[i], kind, value)) {
			r_problems.push_back(vformat("record %d: header \"%s\" has no value", i + 1, headers[i]));
			continue;
		}
		// The body of record i runs up to the header line of record i+1.
		const int body_from = header_positions[i] + headers[i].length() + 2;
		const int body_to = (i + 1 < header_positions.size()) ? header_positions[i + 1] : p_blob.length();
		if (body_from > p_blob.length()) {
			continue;
		}
		const int body_len = MAX(0, body_to - body_from);

		if (kind == "PACK") {
			pack = value;
			continue;
		}
		if (kind != "FILE") {
			r_problems.push_back(vformat("record %d: unknown kind \"%s\"", i + 1, kind));
			continue;
		}
		if (pack.is_empty()) {
			r_problems.push_back(vformat("file \"%s\" appears before any PACK record", value));
			continue;
		}
		if (!_valid_relative(value)) {
			r_problems.push_back(vformat("file \"%s\" is not a plain relative path", value));
			continue;
		}
		BundledSkillFile entry;
		entry.pack = pack;
		entry.path = value;
		entry.text = p_blob.substr(body_from, body_len);
		files.push_back(entry);
	}
	return files;
}

BundledSkillReport materialize_bundled_skills(const Vector<BundledSkillFile> &p_files, const String &p_user_root) {
	BundledSkillReport report;
	if (p_user_root.strip_edges().is_empty()) {
		report.problems.push_back("user root is empty; bundled skill packs were not written");
		return report;
	}

	// Pack order is file order, so a pack counts once when its SKILL.md is met.
	HashMap<String, bool> seen;
	HashMap<String, bool> keep;
	for (int i = 0; i < p_files.size(); i++) {
		const BundledSkillFile &file = p_files[i];
		if (!seen.has(file.pack)) {
			seen.insert(file.pack, true);
			report.packs++;
		}
		if (keep.has(file.pack)) {
			continue; // already decided for this pack
		}
		const String dir = p_user_root.path_join(file.pack);
		if (FileAccess::exists(dir.path_join("SKILL.md"))) {
			keep.insert(file.pack, true);
			report.kept++;
			continue;
		}
		keep.insert(file.pack, false);
	}

	HashSet<String> written_packs;
	for (int i = 0; i < p_files.size(); i++) {
		const BundledSkillFile &file = p_files[i];
		const bool kept = keep.has(file.pack) && keep[file.pack];
		if (kept) {
			continue;
		}
		const String dir = p_user_root.path_join(file.pack);
		const String absolute = dir.path_join(file.path);
		const String parent = absolute.get_base_dir();
		if (!DirAccess::dir_exists_absolute(parent)) {
			const Error err = DirAccess::make_dir_recursive_absolute(parent);
			if (err != OK) {
				report.problems.push_back(vformat("%s: cannot create %s (%d)", file.pack, parent, (int)err));
				continue;
			}
		}
		Ref<FileAccess> handle = FileAccess::open(absolute, FileAccess::WRITE);
		if (handle.is_null()) {
			report.problems.push_back(vformat("%s: cannot write %s", file.pack, absolute));
			continue;
		}
		handle->store_string(file.text);
		handle->close();
		report.written++;
		if (!written_packs.has(file.pack)) {
			written_packs.insert(file.pack);
			report.packs_written.push_back(file.pack);
		}
	}
	return report;
}

String bundled_pack_summary(const Vector<BundledSkillFile> &p_files) {
	HashMap<String, int> counts;
	Vector<String> order;
	for (int i = 0; i < p_files.size(); i++) {
		const String &pack = p_files[i].pack;
		if (!counts.has(pack)) {
			counts.insert(pack, 0);
			order.push_back(pack);
		}
		counts[pack]++;
	}
	String out;
	for (int i = 0; i < order.size(); i++) {
		if (!out.is_empty()) {
			out += ", ";
		}
		out += vformat("%s(%d files)", order[i], counts[order[i]]);
	}
	return out;
}

} // namespace agent