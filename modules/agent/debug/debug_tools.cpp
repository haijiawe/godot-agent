/**************************************************************************/
/*  debug_tools.cpp                                                       */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#include "debug/debug_tools.h"

#include "script/script_tools.h"
#include "workspace/workspace_util.h"

#include "core/io/dir_access.h"
#include "core/io/file_access.h"

#ifdef TOOLS_ENABLED
#include "editor/debugger/editor_debugger_inspector.h"
#include "editor/debugger/editor_debugger_node.h"
#include "editor/debugger/script_editor_debugger.h"
#endif

namespace agent {

#ifdef TOOLS_ENABLED
static void _append_debugger_variables(Node *p_node, Array &r_result, Dictionary &r_seen) {
	if (p_node == nullptr || r_result.size() >= 512) {
		return;
	}
	EditorDebuggerInspector *inspector = Object::cast_to<EditorDebuggerInspector>(p_node);
	if (inspector != nullptr) {
		EditorDebuggerRemoteObjects *variables = Object::cast_to<EditorDebuggerRemoteObjects>(inspector->get_edited_object());
		if (variables != nullptr) {
			for (List<PropertyInfo>::Element *E = variables->prop_list.front(); E != nullptr; E = E->next()) {
				const PropertyInfo &pinfo = E->get();
				const String encoded = String(pinfo.name);
				const int slash = encoded.find_char('/');
				const String scope = slash >= 0 ? encoded.substr(0, slash) : String("unknown");
				String name = slash >= 0 ? encoded.substr(slash + 1) : encoded;
				name = name.uri_decode().replace("%2E", ".");
				const String key = scope.to_lower() + "/" + name;
				if (r_seen.has(key)) {
					continue;
				}
				r_seen[key] = true;
				const Variant value = variables->get_variant(pinfo.name);
				String preview = String(value);
				if (preview.length() > 512) {
					preview = preview.substr(0, 512) + "...";
				}
				Dictionary item;
				item["name"] = name;
				item["scope"] = scope.to_lower();
				item["type"] = Variant::get_type_name(value.get_type());
				item["declared_type"] = Variant::get_type_name(pinfo.type);
				item["value"] = preview;
				item["hint"] = pinfo.hint_string;
				r_result.push_back(item);
				if (r_result.size() >= 512) {
					return;
				}
			}
		}
	}
	for (int i = 0; i < p_node->get_child_count(); i++) {
		_append_debugger_variables(p_node->get_child(i), r_result, r_seen);
	}
}

static Array _debugger_variables(ScriptEditorDebugger *p_debugger) {
	Array result;
	if (p_debugger == nullptr) {
		return result;
	}
	Dictionary seen;
	_append_debugger_variables(p_debugger, result, seen);
	return result;
}
#endif

// G414: a real project runs GUT or GdUnit4, not a hand-written `run()`. The tool
// used to assume one script one method and say nothing about the framework, so
// an agent could not even find out how this project tests itself.
void collect_test_scripts(const String &p_dir, Vector<String> &r_out, int p_limit) {
	Vector<String> candidates;
	Vector<String> extensions;
	extensions.push_back("gd");
	workspace_util::collect_files_by_extension(p_dir, extensions, candidates, p_limit);
	for (const String &full : candidates) {
		if (int(r_out.size()) >= p_limit) {
			break;
		}
		Ref<FileAccess> file = FileAccess::open(full, FileAccess::READ);
		if (file.is_valid()) {
			const String text = file->get_as_utf8_string();
			if (text.contains("func test_") || text.contains("func run(")) {
				r_out.push_back(full);
			}
		}
	}
}

Dictionary detect_test_setup() {
	Array frameworks;
	String runner;
	if (FileAccess::exists("res://addons/gut/plugin.cfg")) {
		frameworks.push_back("gut");
		runner = "gut";
	}
	if (FileAccess::exists("res://addons/gdUnit4/plugin.cfg")) {
		frameworks.push_back("gdunit4");
		if (runner.is_empty()) {
			runner = "gdunit4";
		}
	}
	Vector<String> scripts;
	collect_test_scripts("res://test", scripts, 200);
	collect_test_scripts("res://tests", scripts, 200);
	Array discovered;
	Array runnable;
	for (int i = 0; i < scripts.size(); i++) {
		discovered.push_back(scripts[i]);
		Ref<FileAccess> file = FileAccess::open(scripts[i], FileAccess::READ);
		if (file.is_valid() && file->get_as_utf8_string().contains("func run(")) {
			runnable.push_back(scripts[i]);
		}
	}
	Dictionary data;
	data["frameworks"] = frameworks;
	data["runner"] = runner.is_empty() ? String("script") : runner;
	data["scripts"] = discovered;
	data["script_count"] = discovered.size();
	data["runnable"] = runnable;
	data["runnable_count"] = runnable.size();
	if (runner == "gut") {
		data["command"] = "godot --headless -s addons/gut/gut_cmdln.gd -gdir=res://test -gexit";
		data["note"] = "GUT runs its own CLI; launch it with exec.run and read the summary from stdout.";
	} else if (runner == "gdunit4") {
		data["command"] = "godot --headless -s addons/gdUnit4/bin/GdUnitCmdTool.gd -a res://test";
		data["note"] = "GdUnit4 runs its own CLI; launch it with exec.run and read the summary from stdout.";
	} else {
		data["note"] = "No test framework addon found: test.run runs a `func run()` on a res:// script and reads its report.";
	}
	return data;
}

ToolResult tool_test_run(ToolContext &p_ctx) {
	const String action = String(p_ctx.args.get("action", "run")).strip_edges().to_lower();
	if (action == "detect") {
		return ToolResult::success(detect_test_setup());
	}
	if (p_ctx.args.has("all") && bool(p_ctx.args["all"])) {
		const Dictionary setup = detect_test_setup();
		const Array runnable = setup.get("runnable", Array());
		if (runnable.is_empty()) {
			Dictionary data;
			data["discovered"] = setup.get("scripts", Array());
			data["hint"] = String(setup.get("note", ""));
			return ToolResult::failure("not_found", "no res:// script under test/ or tests/ exposes func run()", data);
		}
		Array results;
		int passed = 0;
		int failed = 0;
		for (int i = 0; i < runnable.size(); i++) {
			ToolContext ctx = p_ctx;
			Dictionary args;
			args["path"] = runnable[i];
			args["method"] = "run";
			ctx.args = args;
			const ToolResult single = tool_script_run(ctx);
			Dictionary item;
			item["path"] = runnable[i];
			item["ok"] = single.ok;
			if (single.ok) {
				const Variant raw = single.data.get("result", Variant());
				bool file_passed = raw.get_type() == Variant::BOOL ? bool(raw) : true;
				if (raw.get_type() == Variant::DICTIONARY) {
					const Dictionary report = raw;
					if (report.has("failed")) {
						file_passed = int(report["failed"]) == 0;
					} else if (report.has("passed")) {
						file_passed = report["passed"].get_type() == Variant::BOOL ? bool(report["passed"]) : int(report["passed"]) > 0;
					}
				}
				item["passed"] = file_passed;
				item["result"] = raw;
				if (file_passed) {
					passed++;
				} else {
					failed++;
				}
			} else {
				item["passed"] = false;
				item["code"] = single.code;
				item["message"] = single.message;
				failed++;
			}
			results.push_back(item);
		}
		Dictionary data;
		data["files"] = results;
		data["file_count"] = results.size();
		data["passed_files"] = passed;
		data["failed_files"] = failed;
		data["passed"] = failed == 0;
		data["framework"] = setup.get("runner", "script");
		return ToolResult::success(data);
	}
	ToolContext ctx = p_ctx;
	ctx.args = p_ctx.args;
	if (!ctx.args.has("method")) {
		ctx.args["method"] = "run";
	}
	ToolResult result = tool_script_run(ctx);
	if (!result.ok) {
		return result;
	}
	const Variant raw = result.data.get("result", Variant());
	bool passed = false;
	int failed = 0;
	int total = 0;
	Array failures;
	if (raw.get_type() == Variant::BOOL) {
		passed = bool(raw);
		failed = passed ? 0 : 1;
		total = 1;
	} else if (raw.get_type() == Variant::DICTIONARY) {
		const Dictionary report = raw;
		if (report.has("passed")) {
			const Variant value = report["passed"];
			passed = value.get_type() == Variant::BOOL ? bool(value) : int(value) > 0;
		}
		if (report.has("failed")) {
			failed = int(report["failed"]);
		}
		if (report.has("total")) {
			total = int(report["total"]);
		}
		if (report.has("failures") && report["failures"].get_type() == Variant::ARRAY) {
			failures = report["failures"];
		}
		if (!report.has("passed")) {
			passed = failed == 0;
		}
	} else if (raw.get_type() == Variant::INT) {
		failed = int(raw);
		total = failed;
		passed = failed == 0;
	}
	Dictionary data;
	data["path"] = result.data.get("path", "");
	data["method"] = result.data.get("method", "");
	data["passed"] = passed;
	data["failed"] = failed;
	data["total"] = total;
	data["failures"] = failures;
	data["result"] = raw;
	data["logs"] = result.data.get("logs", Array());
	data["ms"] = result.data.get("ms", 0);
	return ToolResult::success(data);
}

ToolResult tool_debug_state(ToolContext &p_ctx) {
	Dictionary data;
	data["available"] = false;
	data["active"] = false;
	data["breaked"] = false;
	data["debuggable"] = false;
	data["stack_ready"] = false;
	data["server_uri"] = "";
	data["remote_pid"] = 0;
	data["file"] = "";
	data["line"] = 0;
	data["stack_frame"] = -1;
	data["errors"] = 0;
	data["warnings"] = 0;
	data["variables"] = Array();
	data["variables_count"] = 0;
	data["variables_capped"] = false;
	const bool include_variables = p_ctx.args.has("include_variables") && bool(p_ctx.args["include_variables"]);
#ifdef TOOLS_ENABLED
	EditorDebuggerNode *node = EditorDebuggerNode::get_singleton();
	if (node != nullptr) {
		data["available"] = true;
		data["server_uri"] = node->get_server_uri();
		ScriptEditorDebugger *debugger = node->get_current_debugger();
		if (debugger != nullptr) {
			data["active"] = debugger->is_session_active();
			data["breaked"] = debugger->is_breaked();
			data["debuggable"] = debugger->is_debuggable();
			data["remote_pid"] = debugger->get_remote_pid();
			const String stack_file = debugger->get_stack_script_file();
			const int stack_line = debugger->get_stack_script_line();
			data["file"] = stack_file;
			data["line"] = stack_line;
			data["stack_ready"] = debugger->is_breaked() && !stack_file.is_empty() && stack_line > 0;
			data["stack_frame"] = debugger->get_stack_script_frame();
			data["errors"] = debugger->get_error_count();
			data["warnings"] = debugger->get_warning_count();
			if (include_variables) {
				const Array variables = _debugger_variables(debugger);
				data["variables"] = variables;
				data["variables_count"] = variables.size();
				data["variables_capped"] = variables.size() >= 512;
			}
		}
	}
#else
	(void)p_ctx;
#endif
	return ToolResult::success(data);
}

ToolResult tool_debug_control(ToolContext &p_ctx) {
	const String action = p_ctx.args.has("action") ? String(p_ctx.args["action"]).strip_edges().to_lower() : String();
	if (action.is_empty()) {
		return ToolResult::failure("precondition_failed", "debug.control needs action");
	}
#ifdef TOOLS_ENABLED
	EditorDebuggerNode *node = EditorDebuggerNode::get_singleton();
	if (node == nullptr) {
		return ToolResult::failure("debugger_unavailable", "the editor debugger is not initialized");
	}
	Dictionary data;
	data["action"] = action;
	data["applied"] = false;
	data["requested"] = false;
	data["pending"] = false;
	if (action == "start") {
		const String uri = p_ctx.args.has("uri") && !String(p_ctx.args["uri"]).strip_edges().is_empty()
				? String(p_ctx.args["uri"]).strip_edges()
				: String("tcp://127.0.0.1:6010");
		data["uri"] = uri;
		if (p_ctx.dry_run) {
			data["server_uri"] = node->get_server_uri();
			return ToolResult::success(data);
		}
		const Error error = node->start(uri);
		if (error != OK) {
			return ToolResult::failure("debugger_unavailable", "cannot start the debugger server (error " + String::num_int64(int(error)) + ")");
		}
		data["applied"] = true;
		data["server_uri"] = node->get_server_uri();
		return ToolResult::success(data);
	}
	if (action == "stop") {
		if (!p_ctx.dry_run) {
			node->stop(true);
			data["applied"] = true;
		}
		data["server_uri"] = node->get_server_uri();
		return ToolResult::success(data);
	}
	if (action == "breakpoints_set" || action == "breakpoints_clear") {
		const String path = p_ctx.args.has("path") ? String(p_ctx.args["path"]).strip_edges() : String();
		if (!path.begins_with("res://")) {
			return ToolResult::failure("invalid_params", "debug.control needs a res:// script path");
		}
		Array lines;
		if (action == "breakpoints_set") {
			if (!p_ctx.args.has("lines") || p_ctx.args["lines"].get_type() != Variant::ARRAY) {
				return ToolResult::failure("invalid_params", "breakpoints_set needs a lines array");
			}
			const Array requested = p_ctx.args["lines"];
			for (int i = 0; i < requested.size(); i++) {
				if (requested[i].get_type() != Variant::INT && requested[i].get_type() != Variant::FLOAT) {
					return ToolResult::failure("invalid_params", "breakpoint lines must be integers");
				}
				const int line = int(requested[i]);
				if (line < 1 || line > 1000000) {
					return ToolResult::failure("invalid_params", "breakpoint line is out of range");
				}
				lines.push_back(line);
			}
		}
		data["path"] = path;
		data["lines"] = lines;
		if (!p_ctx.dry_run) {
			node->set_breakpoints(path, lines);
			data["applied"] = true;
		}
		return ToolResult::success(data);
	}
	if (action == "variables" || action == "evaluate" || action == "watch") {
		ScriptEditorDebugger *debugger = node->get_current_debugger();
		if (debugger == nullptr || !debugger->is_session_active()) {
			return ToolResult::failure("no_session", "no active debugger session");
		}
		if (!debugger->is_breaked()) {
			return ToolResult::failure("precondition_failed", "the debugger is not paused at a breakpoint");
		}
		int frame = p_ctx.args.has("frame") ? int(p_ctx.args["frame"]) : -1;
		if (frame < -1 || frame > 255) {
			return ToolResult::failure("invalid_params", "frame is out of range");
		}
		if (frame < 0) {
			frame = debugger->get_stack_script_frame();
		}
		if (frame < 0) {
			frame = 0;
		}
		data["frame"] = frame;
		if (p_ctx.dry_run) {
			data["would_request"] = true;
			return ToolResult::success(data);
		}
		if (action == "variables") {
			const bool requested = debugger->request_stack_dump(frame);
			data["requested"] = requested;
			data["pending"] = requested;
			if (!requested) {
				return ToolResult::failure("request_failed", "the debugger did not accept the stack dump request");
			}
			return ToolResult::success(data);
		}
		Array expressions;
		if (p_ctx.args.has("expression")) {
			const String expression = String(p_ctx.args["expression"]).strip_edges();
			if (!expression.is_empty()) {
				expressions.push_back(expression);
			}
		}
		if (p_ctx.args.has("expressions") && p_ctx.args["expressions"].get_type() == Variant::ARRAY) {
			const Array requested = p_ctx.args["expressions"];
			for (int i = 0; i < requested.size(); i++) {
				const String expression = String(requested[i]).strip_edges();
				if (!expression.is_empty()) {
					expressions.push_back(expression);
				}
			}
		}
		if (expressions.is_empty()) {
			return ToolResult::failure("invalid_params", "evaluate needs a non-empty expression or expressions array");
		}
		if (expressions.size() > 16) {
			return ToolResult::failure("invalid_params", "at most 16 expressions can be evaluated at once");
		}
		for (int i = 0; i < expressions.size(); i++) {
			if (String(expressions[i]).length() > 512) {
				return ToolResult::failure("invalid_params", "an expression is longer than 512 characters");
			}
		}
		for (int i = 0; i < expressions.size(); i++) {
			debugger->request_remote_evaluate(String(expressions[i]), frame);
		}
		data["expressions"] = expressions;
		data["requested"] = true;
		data["pending"] = true;
		return ToolResult::success(data);
	}
	static const char *const controls[] = { "continue", "next", "step", "out", "break" };
	bool known = false;
	for (int i = 0; i < int(sizeof(controls) / sizeof(controls[0])); i++) {
		if (action == controls[i]) {
			known = true;
			break;
		}
	}
	if (!known) {
		return ToolResult::failure("invalid_params", "unknown debug.control action: " + action);
	}
	ScriptEditorDebugger *debugger = node->get_current_debugger();
	if (debugger == nullptr || !debugger->is_session_active()) {
		return ToolResult::failure("no_session", "no active debugger session");
	}
	if (p_ctx.dry_run) {
		return ToolResult::success(data);
	}
	if (action == "continue") {
		debugger->debug_continue();
	} else if (action == "next") {
		debugger->debug_next();
	} else if (action == "step") {
		debugger->debug_step();
	} else if (action == "out") {
		debugger->debug_out();
	} else if (action == "break") {
		debugger->debug_break();
	}
	data["applied"] = true;
	return ToolResult::success(data);
#else
	(void)p_ctx;
	return ToolResult::failure("debugger_unavailable", "the debugger is only available in the editor");
#endif
}

} // namespace agent
