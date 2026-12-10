#pragma once

#include "core/string/ustring.h"
#include "core/templates/hash_map.h"
#include "core/templates/hash_set.h"
#include "core/tool.h"

namespace agent {

// Read-only code index. The first slice covers GDScript declarations:
// scripts, class_name classes, nested classes, functions, variables, signals,
// constants, enums and enum values. Files are parsed with GDScriptParser and
// cached by (mtime, size); editing a file invalidates only that entry.
struct CodeSymbol {
	String path;
	String name;
	String kind;
	String container;
	int line = 1;
	int column = 1;
	int end_line = 1;
	String preview;
};

class CodeService {
public:
	void initialize(const String &p_project_root);

	ToolResult query(const ToolContext &p_ctx, const Vector<String> &p_paths,
			const Vector<String> &p_include, const Vector<String> &p_exclude,
			const String &p_query, const Vector<String> &p_kinds,
			int p_max_results, int p_cursor);

	// Position-based semantic navigation over the same declaration index:
	// hover, definition, references and completion. Text is scanned with
	// comments and string literals masked, so references do not match prose.
	ToolResult intel(const ToolContext &p_ctx, const String &p_action, const String &p_path,
			int p_line, int p_column, int p_max_results, const String &p_scope);

private:
	struct FileEntry {
		uint64_t mtime = 0;
		int64_t size = -1;
		bool attempted = false;
		bool parse_ok = false;
		String skip_code;
		Vector<CodeSymbol> symbols;
	};

	String root;
	HashMap<String, FileEntry> cache;

	void _collect_files(const String &p_relative_dir, const Vector<String> &p_include,
			const Vector<String> &p_exclude, Vector<String> &r_files,
			HashSet<String> &r_seen, int &r_dirs, bool &r_truncated);
};

ToolResult tool_workspace_symbols(ToolContext &p_ctx);

} // namespace agent
