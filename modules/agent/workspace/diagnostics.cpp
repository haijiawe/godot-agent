#include "workspace/diagnostics.h"

#include "agent_host.h"
#include "core/object/script_language.h"
#include "modules/gdscript/gdscript_analyzer.h"
#include "modules/gdscript/gdscript_parser.h"
#include "scene/main/node.h"
#include "workspace/text.h"

#ifdef TOOLS_ENABLED
#include "editor/editor_interface.h"
#endif

namespace agent {

static void collect_scripts(Node *p_node, HashSet<String> &r_paths) {
	if (p_node == nullptr) {
		return;
	}
	const Ref<Script> script = p_node->get_script();
	if (script.is_valid()) {
		const String path = script->get_path();
		if (!path.is_empty() && path.begins_with("res://")) {
			r_paths.insert(path);
		}
	}
	for (int i = 0; i < p_node->get_child_count(); i++) {
		collect_scripts(p_node->get_child(i), r_paths);
	}
}

ToolResult tool_workspace_diagnostics(ToolContext &p_ctx) {
	Array paths = p_ctx.args.has("paths") ? Array(p_ctx.args["paths"]) : Array();
	String reason;
	if (paths.is_empty()) {
#ifdef TOOLS_ENABLED
		EditorInterface *ei = EditorInterface::get_singleton();
		Node *root = ei != nullptr ? ei->get_edited_scene_root() : nullptr;
		if (root == nullptr) {
			reason = "no_active_scene";
		} else {
			HashSet<String> found;
			collect_scripts(root, found);
			for (const String &path : found) {
				paths.push_back(path);
			}
			if (paths.is_empty()) {
				reason = "no_scripts";
			}
		}
#else
		reason = "no_active_scene";
#endif
	}

	Array diagnostics;
	Array staged_paths;
	int error_count = 0;
	int warning_count = 0;
	for (int i = 0; i < paths.size(); i++) {
		if (paths[i].get_type() != Variant::STRING) {
			Dictionary data;
			data["param"] = "paths";
			data["index"] = i;
			return ToolResult::failure("invalid_params", "paths must contain strings only", data);
		}
		const String path = paths[i];
		const PathResolution resolved = p_ctx.host->get_path_sandbox().resolve(path);
		if (!resolved.ok) {
			return ToolResult::failure(resolved.error_code, resolved.error_message);
		}
		TextFile file;
		bool staged_hit = false;
		if (p_ctx.host != nullptr && !p_ctx.session_id.is_empty()) {
			bool staged_exists = false;
			bool staged_bom = false;
			String staged_text;
			if (p_ctx.host->get_staged_text(p_ctx.session_id, resolved.logical, staged_text, staged_exists, &staged_bom)) {
				if (!staged_exists) {
					Dictionary data;
					data["path"] = resolved.logical;
					data["staged"] = true;
					return ToolResult::failure("not_found", "file is staged for deletion and has not been applied", data);
				}
				file.text = staged_text;
				file.bom = staged_bom;
				staged_hit = true;
				staged_paths.push_back(resolved.logical);
			}
		}
		if (!staged_hit) {
			String code;
			String message;
			if (!read_text_file(resolved.absolute, 4 * 1024 * 1024, file, code, message)) {
				if (code == "parse_failed") {
					code = "decode_failed";
				}
				return ToolResult::failure(code, message);
			}
		}

		GDScriptParser parser;
		Error analysis_error = parser.parse(file.text, resolved.logical, false);
		if (analysis_error == OK) {
			// Parsing alone defers all warnings to the analyzer pass, so run it
			// for valid scripts to report semantic warnings (e.g. unused locals).
			GDScriptAnalyzer analyzer(&parser);
			analysis_error = analyzer.analyze();
		}
		const List<GDScriptParser::ParserError> &errors = parser.get_errors();
		for (const GDScriptParser::ParserError &e : errors) {
			Dictionary item;
			item["path"] = resolved.logical;
			item["line"] = MAX(1, e.start_line);
			item["column"] = MAX(1, e.start_column);
			item["severity"] = "error";
			item["code"] = "parse_error";
			item["message"] = e.message;
			if (staged_hit) {
				item["staged"] = true;
			}
			diagnostics.push_back(item);
			error_count++;
		}
		if (analysis_error != OK && errors.is_empty()) {
			Dictionary data;
			data["path"] = resolved.logical;
			return ToolResult::failure("parse_failed", "the GDScript parser failed without a diagnostic", data);
		}
#ifdef DEBUG_ENABLED
		const List<GDScriptWarning> &warnings = parser.get_warnings();
		for (const GDScriptWarning &w : warnings) {
			Dictionary item;
			item["path"] = resolved.logical;
			item["line"] = MAX(1, w.start_line);
			item["column"] = MAX(1, w.start_column);
			item["severity"] = "warning";
			item["code"] = w.get_name();
			item["message"] = w.get_message();
			if (staged_hit) {
				item["staged"] = true;
			}
			diagnostics.push_back(item);
			warning_count++;
		}
#endif
	}

	Dictionary data;
	data["diagnostics"] = diagnostics;
	data["error_count"] = error_count;
	data["warning_count"] = warning_count;
	data["truncated"] = false;
	if (!staged_paths.is_empty()) {
		data["staged_paths"] = staged_paths;
	}
	if (!reason.is_empty()) {
		data["reason"] = reason;
	}
	return ToolResult::success(data);
}

} // namespace agent
