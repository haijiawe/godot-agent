#pragma once

#include "core/string/ustring.h"
#include "core/templates/vector.h"
#include "core/variant/array.h"

namespace agent {

struct PatchLine {
	char kind = ' ';
	String text;
};

struct PatchHunk {
	int old_start = 0;
	int old_count = 0;
	int new_start = 0;
	int new_count = 0;
	// True when the header carried no line numbers ("@@" or "@@ func foo()").
	// The apply step then locates the hunk by searching its context block.
	bool fuzzy = false;
	Vector<PatchLine> lines;
};

struct PatchFile {
	String old_path;
	String new_path;
	String target_path;
	Vector<PatchHunk> hunks;
	int added = 0;
	int removed = 0;
	bool create = false;
	bool remove = false;
	// "*** Delete File:" names the file without quoting its content, so the
	// apply step removes it wholesale instead of matching hunks.
	bool delete_all = false;
	// A pure-addition file can be materialized straight from the patch text
	// without building one PatchLine per added line.
	String created_text;
	bool has_created_text = false;
};

struct PatchParseResult {
	bool ok = false;
	String code;
	String message;
	String data_param;
	// Human-readable list of tolerances applied while parsing (miscounted
	// hunks, missing line numbers, OpenAI markers). Empty for strict diffs.
	Array notes;
	Vector<PatchFile> files;
};

bool parse_unified_diff(const String &p_patch, PatchParseResult &r_result);
String join_lines(const Vector<String> &p_lines, bool p_final_newline);
bool split_text_lines(const String &p_text, Vector<String> &r_lines, bool &r_final_newline);

} // namespace agent
