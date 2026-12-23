/**************************************************************************/
/*  chat_presentation.cpp                                                 */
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

#include "llm/chat_presentation.h"

#include "core/io/json.h"
#include "core/string/translation_server.h"

namespace agent {

namespace {

Dictionary _card(const String &p_kind, const String &p_role, const String &p_title, const String &p_content, const String &p_status) {
	Dictionary card;
	card["kind"] = p_kind;
	card["role"] = p_role;
	card["title"] = p_title;
	card["content"] = p_content;
	card["status"] = p_status;
	card["tool"] = String();
	card["args"] = Dictionary();
	card["call_id"] = String();
	card["collapsed"] = false;
	return card;
}

// dsh ui-deliverables decides what counts as a produced file by render intent —
// a diff card, or a generic card whose kind is "edit" — never by tool name:
// a read looked, a delete removed, a terminal ran, and a failed call did nothing.
// This projection carries the same declaration on the tool card itself: the
// capability the tool registered says what the call does, so a new mutation tool
// joins the produced row by declaring a write capability instead of being
// name-matched in the UI.
String _tool_intent(const String &p_tool, const String &p_capability) {
	if (p_capability == "workspace.write" || p_capability == "scene.write" || p_capability == "resource.write") {
		// A git commit stages paths but writes no artifact of its own; it is the
		// local analog of the terminal calls dsh deliberately excludes.
		if (!p_tool.begins_with("git.")) {
			return "edit";
		}
	}
	if (p_capability.ends_with(".read")) {
		return "read";
	}
	return "run";
}

void _add_location(Array &r_out, Array &r_seen, const String &p_path) {
	String path = p_path.strip_edges();
	if (path.is_empty()) {
		return;
	}
	if (!path.begins_with("res://") && !path.begins_with("user://")) {
		path = String("res://") + path.trim_prefix("./");
	}
	if (r_seen.has(path)) {
		return;
	}
	r_seen.push_back(path);
	r_out.push_back(path);
}

// Paths a call reports having created or changed, first-seen order and deduped.
// The source is the call's own arguments and result, never the closing prose: a
// produced file must be listed whether or not the model remembered to name it.
// A call that reports no path contributes nothing to open.
Array _tool_locations(const String &p_tool, const Dictionary &p_args, const Dictionary &p_result) {
	Array out;
	Array seen;
	_add_location(out, seen, String(p_args.get("path", "")));
	_add_location(out, seen, String(p_args.get("scene_path", "")));
	_add_location(out, seen, String(p_result.get("path", "")));
	_add_location(out, seen, String(p_result.get("scene_path", "")));
	const String patch = String(p_args.get("patch", ""));
	if (!patch.is_empty()) {
		const PackedStringArray lines = patch.split("\n");
		for (int i = 0; i < lines.size(); i++) {
			const String line = lines[i].strip_edges();
			if (line.begins_with("*** Update File: ")) {
				_add_location(out, seen, line.trim_prefix("*** Update File: "));
			} else if (line.begins_with("*** Add File: ")) {
				_add_location(out, seen, line.trim_prefix("*** Add File: "));
			}
		}
	}
	if (p_tool == "workspace.batch") {
		// Batch operations keep their outputs in an array; each destination the
		// call names is a file the turn produced.
		for (const String &key : { String("operations"), String("ops"), String("items") }) {
			const Array operations = p_args.get(key, Array());
			for (int i = 0; i < operations.size(); i++) {
				if (operations[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary operation = operations[i];
				for (const String &field : { String("destination"), String("dest"), String("path"), String("target"), String("to") }) {
					_add_location(out, seen, String(operation.get(field, "")));
				}
			}
		}
	}
	return out;
}

String _trim_text(const String &p_text, int p_limit) {
	const String text = p_text.strip_edges();
	if (text.length() <= p_limit) {
		return text;
	}
	return text.substr(0, p_limit) + TTR("\n... (truncated, {v} characters total)").format(Dictionary({ { "v", text.length() } }));
}

// Tool messages and engine errors are English by contract. The card is the
// user-facing surface, so only Chinese payloads pass through unchanged; known
// error codes get a Chinese label and everything else falls back to a generic
// Chinese sentence. Raw JSON stays available in the card detail view.
bool _has_cjk(const String &p_text) {
	for (int i = 0; i < p_text.length(); i++) {
		const char32_t c = p_text[i];
		if ((c >= 0x3400 && c <= 0x4DBF) || (c >= 0x4E00 && c <= 0x9FFF) ||
				(c >= 0x3000 && c <= 0x303F) || (c >= 0xFF00 && c <= 0xFFEF)) {
			return true;
		}
	}
	return false;
}

String _error_code_label(const String &p_code) {
	if (p_code == "invalid_params") {
		return TTR("Invalid arguments");
	}
	if (p_code == "not_found") {
		return TTR("Target not found");
	}
	if (p_code == "precondition_failed") {
		return TTR("Preconditions not met");
	}
	if (p_code == "conflict") {
		return TTR("Operation conflict");
	}
	if (p_code == "permission_denied" || p_code == "policy_denied") {
		return TTR("Permission denied");
	}
	if (p_code == "not_visible") {
		return TTR("Not visible at current permission");
	}
	if (p_code == "unsupported") {
		return TTR("Not supported in current mode");
	}
	if (p_code == "timeout") {
		return TTR("Execution timed out");
	}
	if (p_code == "busy") {
		return TTR("Resource busy");
	}
	if (p_code == "confirmation_required") {
		return TTR("Confirmation required");
	}
	if (p_code == "cancelled") {
		return TTR("Canceled");
	}
	if (p_code == "path_denied") {
		return TTR("Path not allowed");
	}
	if (p_code == "stale_handle") {
		return TTR("Handle expired");
	}
	if (p_code == "no_session") {
		return TTR("No available chat");
	}
	if (p_code == "internal") {
		return TTR("Internal error");
	}
	return String();
}

String _error_card_text(const String &p_text) {
	const String text = p_text.strip_edges();
	if (text.is_empty() || _has_cjk(text)) {
		return text;
	}
	if (text.begins_with("LLM is not configured")) {
		return TTR("Model is not configured. Set the endpoint, model, and key in Settings first.");
	}
	if (text.begins_with("LLM budget exhausted")) {
		return TTR("Model budget exhausted; raise the budget or start a new chat and retry.");
	}
	if (text.begins_with("LLM request rate limit reached")) {
		return TTR("Model requests are too frequent and have been rate limited; retry later.");
	}
	if (text.findn("http") >= 0 || text.findn("request") >= 0 ||
			text.findn("connect") >= 0 || text.findn("timeout") >= 0 ||
			text.findn("stream") >= 0) {
		return TTR("Model request failed; check the endpoint, key, and network, then retry.");
	}
	return TTR("Request failed; check the run log and retry.");
}

String _terminal_status_message(const Dictionary &p_state) {
	const String status = String(p_state.get("status", ""));
	if (status == "repair_budget_exhausted") {
		return TTR("Repair-round budget is exhausted and the task still fails acceptance. Check the failures and retry.");
	}
	if (status == "budget_exceeded") {
		return TTR("Model budget exhausted; the next model request is blocked. Raise the chat budget, reduce image/step usage, or start a new chat and retry.");
	}
	if (status == "max_steps") {
		const int max_steps = int(p_state.get("max_steps", 0));
		return TTR("Reached the maximum step count ({max_steps}); the chat stopped. Check the current result, or narrow the request and retry unfinished parts.").format(Dictionary({ { "max_steps", max_steps } }));
	}
	return String();
}

bool _has_retryable_user(const Array &p_history) {
	for (int i = p_history.size() - 1; i >= 0; i--) {
		if (p_history[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary message = p_history[i];
		if (String(message.get("role", "")) != "user") {
			continue;
		}
		const Variant content = message.get("content", Variant());
		if (content.get_type() == Variant::STRING && !String(content).strip_edges().is_empty()) {
			return true;
		}
	}
	return false;
}

Dictionary _parse_object(const String &p_text) {
	const Variant parsed = JSON::parse_string(p_text);
	return parsed.get_type() == Variant::DICTIONARY ? Dictionary(parsed) : Dictionary();
}

Dictionary _parse_call_args(const Dictionary &p_function) {
	const Variant raw = p_function.get("arguments", Variant());
	if (raw.get_type() == Variant::DICTIONARY) {
		return raw;
	}
	if (raw.get_type() == Variant::STRING) {
		return _parse_object(raw);
	}
	return Dictionary();
}

bool _is_image_path(const String &p_path) {
	const String extension = p_path.get_extension().to_lower();
	return extension == "png" || extension == "jpg" || extension == "jpeg" || extension == "webp";
}

String _result_image_path(const Dictionary &p_result) {
	if (!bool(p_result.get("ok", false))) {
		return String();
	}
	if (p_result.get("data", Variant()).get_type() != Variant::DICTIONARY) {
		return String();
	}
	const Dictionary data = p_result["data"];
	String path = String(data.get("absolute_path", ""));
	if (path.is_empty()) {
		path = String(data.get("path", ""));
	}
	if (path.is_empty() && data.get("preview", Variant()).get_type() == Variant::DICTIONARY) {
		path = String(Dictionary(data["preview"]).get("path", ""));
	}
	if (path.is_empty() && data.get("screenshot", Variant()).get_type() == Variant::DICTIONARY) {
		const Dictionary shot = data["screenshot"];
		path = String(shot.get("absolute_path", ""));
		if (path.is_empty()) {
			path = String(shot.get("path", ""));
		}
	}
	return _is_image_path(path) ? path : String();
}

String _result_status(const Dictionary &p_result) {
	if (p_result.is_empty()) {
		return "pending";
	}
	const String code = String(p_result.get("code", ""));
	if (code == "rejected_by_user") {
		return "rejected";
	}
	if (code == "approval_expired") {
		return "expired";
	}
	if (code == "cancelled") {
		return "failed";
	}
	return bool(p_result.get("ok", false)) ? "ok" : "failed";
}

String _result_summary(const Dictionary &p_result) {
	if (p_result.is_empty()) {
		return TTR("Waiting for tool result...");
	}
	const String message = String(p_result.get("message", ""));
	const String code = String(p_result.get("code", ""));
	if (!message.is_empty() && _has_cjk(message)) {
		return message;
	}
	if (code == "rejected_by_user") {
		return TTR("Execution denied");
	}
	if (code == "approval_expired") {
		return TTR("Approval expired; the tool did not run");
	}
	if (code == "cancelled") {
		return TTR("Canceled");
	}
	if (bool(p_result.get("ok", false))) {
		return TTR("Completed");
	}
	const String label = _error_code_label(code);
	return label.is_empty() ? TTR("Execution failed") : label;
}

// dsh gives each tool family its own reading: a terminal shows the command and
// its exit code, a read shows the file and its size, a diff shows the churn. A
// generic "Completed" cannot answer "what did this step actually touch", which
// is the question the transcript is for.
static String _compact_result_value(const Variant &p_value) {
	switch (p_value.get_type()) {
		case Variant::NIL:
			return String();
		case Variant::BOOL:
			return bool(p_value) ? "true" : "false";
		case Variant::INT:
			return String::num_int64(int64_t(p_value));
		case Variant::FLOAT:
			return String::num(double(p_value), 2);
		case Variant::STRING:
			return String(p_value);
		case Variant::ARRAY:
			return vformat("%d items", Array(p_value).size());
		case Variant::DICTIONARY:
			return vformat("%d fields", Dictionary(p_value).size());
		default:
			return String(p_value);
	}
}

static String _summarize_tool_data(const Dictionary &p_data) {
	PackedStringArray lines;
	const String scene = String(p_data.get("scene", p_data.get("scene_path", "")));
	if (!scene.is_empty()) {
		lines.push_back("scene: " + scene);
	}
	const String status = String(p_data.get("status", ""));
	if (!status.is_empty()) {
		lines.push_back("status: " + status);
	}
	if (p_data.has("completed_steps") || p_data.has("step_count")) {
		const int completed = int(p_data.get("completed_steps", 0));
		const int total = int(p_data.get("step_count", completed));
		lines.push_back(total > 0 ? vformat("steps: %d/%d", completed, total) : vformat("steps: %d", completed));
	}
	if (p_data.has("elapsed_ms")) {
		lines.push_back(vformat("elapsed: %d ms", int64_t(p_data.get("elapsed_ms", 0))));
	}
	const int failed_step = p_data.has("failed_step") ? int(p_data["failed_step"]) : -1;
	if (failed_step >= 0) {
		lines.push_back(vformat("failed step: %d", failed_step));
	}
	const Variant errors_value = p_data.get("errors", Variant());
	if (errors_value.get_type() == Variant::ARRAY && !Array(errors_value).is_empty()) {
		const Array errors = errors_value;
		PackedStringArray parts;
		for (int i = 0; i < errors.size() && i < 3; i++) {
			parts.push_back(_compact_result_value(errors[i]));
		}
		String error_text = String(", ").join(parts);
		if (errors.size() > 3) {
			error_text += String::utf8(" …");
		}
		lines.push_back("errors: " + error_text);
	}
	const String log_path = String(p_data.get("log_path", ""));
	if (!log_path.is_empty()) {
		lines.push_back("log: " + log_path);
	}
	const String run_id = String(p_data.get("run_id", ""));
	if (!run_id.is_empty()) {
		lines.push_back("run: " + run_id);
	}
	const Array keys = p_data.keys();
	int extras = 0;
	for (int i = 0; i < keys.size() && extras < 6; i++) {
		const String key = String(keys[i]);
		if (key == "scene" || key == "scene_path" || key == "status" || key == "completed_steps" ||
				key == "step_count" || key == "elapsed_ms" || key == "failed_step" || key == "errors" ||
				key == "log_path" || key == "run_id" || key == "steps" || key == "screenshot" ||
				key == "logs_tail" || key == "logs_source" || key == "logs_truncated" || key == "ok") {
			continue;
		}
		const Variant::Type type = p_data[keys[i]].get_type();
		if (type == Variant::ARRAY || type == Variant::DICTIONARY) {
			continue;
		}
		const String value = _compact_result_value(p_data[keys[i]]);
		if (value.is_empty()) {
			continue;
		}
		lines.push_back(key + ": " + value);
		extras++;
	}
	return String("\n").join(lines);
}

// The one-line summary says a call finished; the reader still needs the payload
// to know what it found. Keep a bounded, human-readable head of the result on
// the card so an expanded group can show the file body, the tree listing or the
// error text instead of another "Completed".
String _tool_result_text(const Dictionary &p_result) {
	const Dictionary data = p_result.get("data", Dictionary());
	String text;
	if (!data.is_empty()) {
		text = String(data.get("text", ""));
		if (text.is_empty() && data.has("entries")) {
			const Array entries = data.get("entries", Array());
			for (int i = 0; i < entries.size() && i < 200; i++) {
				if (entries[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary entry = entries[i];
				if (!text.is_empty()) {
					text += "\n";
				}
				text += String(entry.get("path", entry.get("name", "")));
			}
			if (bool(data.get("truncated", false))) {
				text += String::utf8("\n…");
			}
		}
		if (text.is_empty() && data.has("nodes")) {
			const Array nodes = data.get("nodes", Array());
			const String scene_path = String(data.get("scene_path", ""));
			if (!scene_path.is_empty()) {
				text = scene_path;
			}
			for (int i = 0; i < nodes.size() && i < 200; i++) {
				if (nodes[i].get_type() != Variant::DICTIONARY) {
					continue;
				}
				const Dictionary node = nodes[i];
				const String path = String(node.get("path", node.get("name", "")));
				const String type = String(node.get("type", ""));
				if (!text.is_empty()) {
					text += "\n";
				}
				text += path;
				if (!type.is_empty()) {
					text += "  [" + type + "]";
				}
			}
			if (bool(data.get("truncated", false))) {
				text += String::utf8("\n…");
			}
		}
		if (text.is_empty() && !String(data.get("base64", "")).is_empty()) {
			text = vformat("base64 · %d bytes", int64_t(data.get("returned_bytes", data.get("bytes", 0))));
		}
		if (text.is_empty()) {
			text = _summarize_tool_data(data);
		}
	}
	if (text.is_empty()) {
		text = String(p_result.get("message", p_result.get("error", "")));
	}
	text = text.strip_edges();
	if (text.length() > 2400) {
		text = text.substr(0, 2400) + String::utf8("\n…");
	}
	return text;
}

String _tool_detail_line(const String &p_tool, const Dictionary &p_args, const Dictionary &p_result) {
	if (p_result.is_empty()) {
		return String();
	}
	const Dictionary data = p_result.get("data", Dictionary());
	const String path = String(data.get("path", data.get("file", String(data.get("script_path", "")))));
	const int line_count = int(data.get("line_count", data.get("lines", 0)));
	const int exit_code = int(data.get("exit_code", -1));
	const int additions = int(data.get("additions", 0));
	const int deletions = int(data.get("deletions", 0));
	// Any array under `data` is the payload of a query-style tool; its length is
	// the closest thing to "how much came back" without a per-tool contract.
	int item_count = 0;
	const Array data_keys = data.keys();
	for (int k = 0; k < data_keys.size(); k++) {
		const Variant value = data[data_keys[k]];
		if (value.get_type() == Variant::ARRAY) {
			item_count = MAX(item_count, Array(value).size());
		}
	}
	String detail;
	if (!path.is_empty()) {
		detail = path;
		if (line_count > 0) {
			detail += vformat(" · %d lines", line_count);
		}
	} else if (exit_code >= 0) {
		detail = vformat("exit %d", exit_code);
	} else if (additions > 0 || deletions > 0) {
		detail = vformat("+%d -%d", additions, deletions);
	}
	// Tool-call rows read better with what the model actually asked for
	// (delegated task, queried path, command) than a bare result item count.
	if (detail.is_empty()) {
		const String task = String(p_args.get("task", p_args.get("goal", p_args.get("query", p_args.get("title", "")))));
		String role_text;
		const Variant roles_value = p_args.get("roles", p_args.get("role", Variant()));
		if (roles_value.get_type() == Variant::ARRAY) {
			const Array role_list = roles_value;
			PackedStringArray parts;
			for (int r = 0; r < role_list.size() && r < 4; r++) {
				parts.push_back(String(role_list[r]));
			}
			role_text = String(", ").join(parts);
		} else if (roles_value.get_type() == Variant::STRING) {
			role_text = String(roles_value);
		}
		if (!task.is_empty()) {
			detail = _trim_text(task, 52);
			if (!role_text.is_empty()) {
				detail += String::utf8("  ·  ") + role_text;
			}
		} else if (!role_text.is_empty()) {
			detail = role_text;
		} else if (item_count > 0 && !p_tool.begins_with("agent.")) {
			detail = item_count == 1 ? "1 item" : vformat("%d items", item_count);
		} else if (p_tool.begins_with("agent.wait")) {
			detail = TTR(String::utf8("等待子代理回报"));
		} else if (item_count > 0) {
			detail = item_count == 1 ? "1 item" : vformat("%d items", item_count);
		}
	}
	const String command = String(p_args.get("command", p_args.get("cmd", "")));
	if (!command.is_empty() && exit_code >= 0) {
		detail = _trim_text(command, 64) + String::utf8("  ·  ") + detail;
	}
	const int duration_ms = int(data.get("ms", data.get("duration_ms", 0)));
	if (duration_ms > 0 && !detail.is_empty()) {
		detail += String::utf8("  ·  ") + (duration_ms >= 1000 ? vformat("%.1fs", duration_ms / 1000.0) : vformat("%dms", duration_ms));
	}
	return detail;
}

String _step_state_icon(const String &p_state) {
	if (p_state == "done") {
		return String::utf8("✓");
	}
	if (p_state == "failed" || p_state == "skipped") {
		return String::utf8("✗");
	}
	if (p_state == "running") {
		return String::utf8("…");
	}
	return String::utf8("·");
}

String _task_state_label(const String &p_state) {
	if (p_state == "planning") {
		return TTR("Planning");
	}
	if (p_state == "queued") {
		return TTR("Queued");
	}
	if (p_state == "executing" || p_state == "running") {
		return TTR("Executing");
	}
	if (p_state == "verifying") {
		return TTR("Verifying");
	}
	if (p_state == "repairing") {
		return TTR("Repairing");
	}
	if (p_state == "done") {
		return TTR("Done");
	}
	if (p_state == "failed" || p_state == "error") {
		return TTR("Failed");
	}
	if (p_state == "skipped") {
		return TTR("Skipped");
	}
	if (p_state == "pending") {
		return TTR("Pending");
	}
	if (p_state == "paused") {
		return TTR("Paused");
	}
	if (p_state == "stopped") {
		return TTR("Stopped");
	}
	return TTR("Unknown status");
}

Array _plan_steps_text(const Dictionary &p_task) {
	Array lines;
	const Array steps = p_task.get("steps", Array());
	for (int i = 0; i < steps.size(); i++) {
		if (steps[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary step = steps[i];
		const String state = String(step.get("state", "pending"));
		const String intent = String(step.get("intent", ""));
		const String tool = String(step.get("tool", ""));
		String line = vformat(String::utf8("  %s %d. [%s] %s"),
				_step_state_icon(state), i + 1, _task_state_label(state), intent);
		if (!tool.is_empty()) {
			line += String::utf8(" · ") + tool;
		}
		if (!String(step.get("error_code", "")).is_empty()) {
			line += String::utf8(" · ") + String(step.get("error_code", ""));
		}
		lines.push_back(line);
	}
	const Array acceptance = p_task.get("acceptance", Array());
	for (int i = 0; i < acceptance.size(); i++) {
		if (acceptance[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary item = acceptance[i];
		const bool passed = bool(item.get("passed", false));
		lines.push_back(TTR("  {v} verification: {v1}").format(Dictionary({ { "v", passed ? String::utf8("✓") : String::utf8("·") }, { "v1", String(item.get("text", item.get("id", ""))) } })));
	}
	return lines;
}

} // namespace

Array ChatPresentation::build(const Array &p_history, const Dictionary &p_state, const Dictionary &p_task, const Array &p_approvals, const Dictionary &p_tool_aliases, const Dictionary &p_tool_capabilities) {
	Array cards;

	// Tool results are separate messages in the provider transcript. Merge them
	// back into the assistant tool call that produced them.
	Dictionary tool_results;
	for (int i = 0; i < p_history.size(); i++) {
		if (p_history[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary message = p_history[i];
		if (String(message.get("role", "")) != "tool") {
			continue;
		}
		const String call_id = String(message.get("tool_call_id", ""));
		if (!call_id.is_empty()) {
			tool_results[call_id] = message;
		}
	}

	const Dictionary pending_approval = p_state.get("pending_approval", Dictionary());
	const String pending_call = String(pending_approval.get("call_id", ""));
	const String phase = String(p_state.get("phase", "idle"));
	// A turn is the span between two user messages. Cards carry its id so the
	// panel can fold settled turns without re-deriving the grouping itself.
	int turn_index = 0;

	for (int i = 0; i < p_history.size(); i++) {
		if (p_history[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary message = p_history[i];
		const String role = String(message.get("role", ""));
		if (role == "system") {
			if (i == 0) {
				continue;
			}
			const String content = String(message.get("content", ""));
			if (!content.is_empty()) {
				Dictionary card = _card("note", "system", TTR("Run Note"), _trim_text(content, 1600), "info");
				card["collapsed"] = true;
				cards.push_back(card);
			}
			continue;
		}
		if (role == "tool") {
			continue;
		}
		if (role == "user") {
			if (bool(message.get("runtime_context", false))) {
				// Runtime snapshots are request metadata, not a user turn. The
				// Context tab explains them without splitting the transcript.
				continue;
			}
			turn_index++;
			Dictionary card = _card("message", "user", "You", _trim_text(String(message.get("content", "")), 6000), "info");
			card["message_index"] = i;
			card["unix_time"] = message.get("unix_time", 0.0);
			// The prompt belongs to the turn it opens; without this the request
			// stayed visible above the folded turn row.
			card["turn_id"] = turn_index;
			cards.push_back(card);
			continue;
		}
		if (role != "assistant") {
			continue;
		}

		const String reasoning = String(message.get("reasoning", ""));
		if (!reasoning.strip_edges().is_empty()) {
			// dsh keeps the deliberation as its own disclosure above the answer;
			// folding it into the reply text would bury both.
			Dictionary think = _card("reasoning", "assistant", String::utf8("Think"), _trim_text(reasoning, 8000), "info");
			think["status"] = "info";
			think["collapsed"] = true;
			think["turn_id"] = turn_index;
			cards.push_back(think);
		}

		const String content = String(message.get("content", ""));
		if (!content.is_empty()) {
			Dictionary card = _card("message", "assistant", "Agent", _trim_text(content, 6000), "info");
			// A stopped run keeps its half-written answer. The flag travels with
			// the card so the bubble can say it was cut short.
			card["interrupted"] = message.get("interrupted", false);
			if (bool(message.get("interrupted", false))) {
				card["status"] = "interrupted";
			}
			// The turn-usage pill and the clock live on the message chrome, so the
			// card carries the step's own numbers instead of the session totals.
			card["usage"] = message.get("usage", Dictionary());
			card["unix_time"] = message.get("unix_time", 0.0);
			card["turn_id"] = turn_index;
			cards.push_back(card);
		}

		if (message.get("tool_calls", Variant()).get_type() != Variant::ARRAY) {
			continue;
		}
		const Array calls = message["tool_calls"];
		for (int c = 0; c < calls.size(); c++) {
			if (calls[c].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary call = calls[c];
			const Dictionary function = call.get("function", Dictionary());
			const String function_name = String(function.get("name", "?"));
			const String call_id = String(call.get("id", ""));
			const String tool_name = String(p_tool_aliases.get(function_name, function_name));
			const Dictionary args = _parse_call_args(function);
			Dictionary result;
			if (!call_id.is_empty() && tool_results.has(call_id)) {
				const Dictionary tool_message = tool_results[call_id];
				result = _parse_object(String(tool_message.get("content", "")));
			}
			String status = _result_status(result);
			if (result.is_empty() && call_id == pending_call && phase == "waiting_approval") {
				status = "pending";
			}

			Dictionary card = _card("tool", "assistant", tool_name, _result_summary(result), status);
			card["tool"] = tool_name;
			card["args"] = args.duplicate(true);
			card["call_id"] = call_id;
			card["turn_id"] = turn_index;
			card["collapsed"] = true;
			card["function"] = function_name;
			// The call declares what it does; the produced row reads that
			// declaration instead of matching tool names. Only a successful edit
			// reports locations — a failed call produced nothing to open, and a
			// read or a delete has no artifact to keep.
			const String capability = String(p_tool_capabilities.get(tool_name, ""));
			const String intent = _tool_intent(tool_name, capability);
			card["capability"] = capability;
			card["intent"] = intent;
			if (intent == "edit" && status == "ok") {
				const Array locations = _tool_locations(tool_name, args, result);
				if (!locations.is_empty()) {
					card["locations"] = locations;
				}
			}
			// Consecutive calls from the same assistant message form one tool
			// run. The UI groups them, but the API still exposes one card per
			// call so existing retry/detail callers stay compatible.
			card["group_id"] = vformat("assistant:%d", i);
			const int result_ms = int(result.get("ms", result.get("duration_ms", 0)));
			if (result_ms > 0) {
				card["ms"] = result_ms;
			}
			const String result_code = String(result.get("code", ""));
			card["retryable"] = status == "failed" && !call_id.is_empty() &&
					result_code != "rejected_by_user" && result_code != "cancelled" &&
					result_code != "confirmation_required";
			const String detail_line = _tool_detail_line(tool_name, args, result);
			if (!detail_line.is_empty()) {
				card["detail"] = detail_line;
			}
			const String result_text = _tool_result_text(result);
			if (!result_text.is_empty()) {
				card["result_text"] = result_text;
			}
			const String image_path = _result_image_path(result);
			if (!image_path.is_empty()) {
				card["image_path"] = image_path;
			}
			cards.push_back(card);
		}
	}

	// Approval history: decisions are not provider messages, so LlmAgent records
	// them separately and the Workbench renders them next to tool cards.
	for (int i = 0; i < p_approvals.size(); i++) {
		if (p_approvals[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary approval = p_approvals[i];
		const bool approved = bool(approval.get("approved", false));
		const bool expired = bool(approval.get("expired", false));
		Dictionary card = _card("approval", "approval",
				String(approval.get("tool", "?")),
				expired ? TTR("Approval expired; the tool did not run")
						: (approved ? TTR("Execution allowed")
									: String(approval.get("reason", TTR("Execution denied")))),
				expired ? "expired" : (approved ? "approved" : "rejected"));
		card["tool"] = String(approval.get("tool", ""));
		card["args"] = approval.get("args", Dictionary()).duplicate(true);
		card["call_id"] = String(approval.get("call_id", ""));
		card["at_ms"] = approval.get("at_ms", 0);
		card["at_unix_ms"] = approval.get("at_unix_ms", 0);
		cards.push_back(card);
	}

	const Dictionary plan = p_state.get("plan", Dictionary());
	if (!p_task.is_empty()) {
		const String state = String(p_task.get("state", "planning"));
		const String title = String(p_task.get("title", TTR("Task Plan")));
		const Array plan_steps = p_task.get("steps", Array());
		String content = TTR("Status {v} | {v1}/{v2} steps | verification {v3}/{v4}").format(Dictionary({ { "v", _task_state_label(state) }, { "v1", int(p_task.get("step_count", 0)) }, { "v2", plan_steps.size() }, { "v3", int(p_task.get("acceptance_passed", 0)) }, { "v4", int(p_task.get("acceptance_count", 0)) } }));
		const Array lines = _plan_steps_text(p_task);
		if (!lines.is_empty()) {
			content += "\n";
			for (int i = 0; i < lines.size(); i++) {
				content += String(lines[i]) + "\n";
			}
		}
		Dictionary card = _card("plan", "plan", title, content, state);
		card["task_id"] = String(p_task.get("task_id", ""));
		card["steps"] = p_task.get("steps", Array()).duplicate(true);
		card["acceptance"] = p_task.get("acceptance", Array()).duplicate(true);
		card["plan_state"] = plan.duplicate(true);
		// Point the card's locate button at the step the UI should reveal:
		// the running step first, then the first unfinished/failed one.
		String focus_step;
		for (int i = 0; i < plan_steps.size(); i++) {
			if (plan_steps[i].get_type() != Variant::DICTIONARY) {
				continue;
			}
			const Dictionary step = plan_steps[i];
			if (String(step.get("state", "")) == "running") {
				focus_step = String(step.get("id", ""));
				break;
			}
			if (focus_step.is_empty() && String(step.get("state", "")) != "done") {
				focus_step = String(step.get("id", ""));
			}
		}
		card["call_id"] = focus_step;
		card["focus_step"] = focus_step;
		cards.push_back(card);
	}

	const bool can_retry = _has_retryable_user(p_history) && bool(p_state.get("configured", false));
	const String last_error = String(p_state.get("last_error", ""));
	if (!last_error.is_empty()) {
		Dictionary card = _card("error", "system", TTR("Error"), _trim_text(_error_card_text(last_error), 3000), "failed");
		card["retryable"] = can_retry;
		cards.push_back(card);
	}
	const String terminal_message = _terminal_status_message(p_state);
	if (!terminal_message.is_empty()) {
		Dictionary card = _card("error", "system", TTR("Task Stopped"), terminal_message, "failed");
		card["code"] = String(p_state.get("status", ""));
		card["retryable"] = can_retry;
		cards.push_back(card);
	}

	const int max_cards = 160;
	while (cards.size() > max_cards) {
		cards.remove_at(0);
	}
	return cards;
}

} // namespace agent
